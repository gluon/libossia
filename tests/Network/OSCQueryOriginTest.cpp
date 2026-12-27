// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
// Which web pages the two OSCQuery servers answer: those of this machine and
// of its local network, and no other. A browser lets the page of any site open
// a WebSocket to 127.0.0.1, and what comes on it is written.
#include "ReproCommon.hpp"
#include "include_catch.hpp"

#include <ossia/network/oscquery/detail/web_origin.hpp>
#include <ossia/network/value/value_conversion.hpp>

using namespace std::chrono_literals;

namespace
{
struct headers
{
  std::string origin, host, fetch_site;
  //! Whole lines, each with its CRLF
  std::string others;
};

// The status of a request with those headers. A WebSocket that opens is sent
// `value` for /p before it is left.
int request(
    uint16_t port, const headers& h, bool websocket, const std::string& target = "/",
    float value = 0.f)
{
  int fd = repro::connect_loopback(port, 3000);
  if(fd < 0)
    return -1;
  std::string r = "GET " + target + " HTTP/1.1\r\nHost: "
                  + (h.host.empty() ? "127.0.0.1:" + std::to_string(port) : h.host) + "\r\n";
  if(!h.origin.empty())
    r += "Origin: " + h.origin + "\r\n";
  if(!h.fetch_site.empty())
    r += "Sec-Fetch-Site: " + h.fetch_site + "\r\n";
  r += h.others;
  if(websocket)
    r += "Upgrade: websocket\r\nConnection: Upgrade\r\n"
         "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n";
  else
    r += "Connection: close\r\n";
  repro::send_all(fd, r + "\r\n");
  std::string raw;
  char buf[4096];
  while(raw.find("\r\n\r\n") == std::string::npos)
  {
    auto n = ::recv(fd, buf, sizeof(buf), 0);
    if(n <= 0)
      break;
    raw.append(buf, std::size_t(n));
  }
  const int status = raw.size() < 12 ? -2 : std::atoi(raw.c_str() + 9);
  if(websocket && status == 101)
  {
    const auto osc = repro::osc_float("/p", value);
    std::string f{char(0x82), char(0x80 | osc.size()), 0, 0, 0, 0};
    repro::send_all(fd, f + osc);
    std::this_thread::sleep_for(100ms);
  }
  repro::close_socket(fd);
  return status;
}

template <typename Protocol>
void web_pages(Protocol& proto, ossia::net::node_base& root, uint16_t port)
{
  auto p = ossia::net::find_node(root, "/p")->get_parameter();
  auto value = [&] { return ossia::convert<float>(p->value()); };
  auto http = [&](headers h, const std::string& target = "/") {
    return request(port, h, false, target);
  };
  auto ws = [&](headers h, float v) { return request(port, h, true, "/", v); };

  // Not a browser: as before
  CHECK(http({}) == 200);
  CHECK(ws({}, 1.f) == 101);
  CHECK(value() == 1.f);

  // The page of another site neither reads nor writes
  CHECK(http({"http://attacker.example"}) == 403);
  CHECK(http({"https://attacker.example"}, "/?HOST_INFO") == 403);
  CHECK(ws({"http://attacker.example"}, 2.f) == 403);
  CHECK(ws({"https://8.8.8.8"}, 2.f) == 403);
  CHECK(ws({"http://127.0.0.1.attacker.example"}, 2.f) == 403);
  CHECK(ws({"null"}, 2.f) == 403);
  CHECK(value() == 1.f);

  // Those of this machine, of its network, and of an application
  float v = 10.f;
  for(std::string origin :
      {"http://localhost:8080", "http://127.0.0.1:3000", "http://[::1]:3000",
       "http://192.168.1.20", "http://10.0.0.4:8000", "http://172.20.1.1",
       "http://tablet.local:8080", "http://console", "file://", "app://panel"})
  {
    INFO(origin);
    CHECK(http({origin}) == 200);
    CHECK(ws({origin}, ++v) == 101);
    CHECK(value() == v);
  }

  // A page opened from a file reads over HTTP (ossia.panel in a jweb)
  CHECK(http({"null"}) == 200);

  // The name of another site, made to lead to this machine
  CHECK(http({"", "attacker.example"}) == 403);
  CHECK(http({"", "attacker.example:" + std::to_string(port)}) == 403);
  CHECK(http({"", "localhost"}) == 200);
  CHECK(http({"", "[::1]:" + std::to_string(port)}) == 200);
  CHECK(http({"", boost::asio::ip::host_name() + ":" + std::to_string(port)}) == 200);
  CHECK(http({"", "192.168.1.20"}) == 200);
  // A program that reaches it by any name still opens a WebSocket
  CHECK(ws({"", "console.lab.example"}, ++v) == 101);

  // A GET is enough to ask the host for a node: not from the image of a page
  const std::string add = "/?ADD_NODE=added&TYPE=f";
  CHECK(http({"", "", "cross-site"}, add) == 403);
  CHECK(http({"", "", "cross-site"}, "/?%41DD_NODE=added&TYPE=f") == 403);
  CHECK(http({"null"}, add) == 403);
  CHECK(http({"http://127.0.0.1:3000", "", "same-site"}, add) == 200);
  CHECK(http({}, add) == 200);

  // What the host allows besides
  proto.set_allowed_origins({"https://Show.example:8443/", "null"});
  CHECK(ws({"https://show.example:8443"}, ++v) == 101);
  CHECK(ws({"https://show.example"}, 2.f) == 403);
  CHECK(ws({"null"}, ++v) == 101);
  CHECK(http({"", "show.example"}) == 200);
  CHECK(ws({"http://attacker.example"}, 2.f) == 403);
  CHECK(value() == v);

  // Every page, as in ossia
  proto.set_allowed_origins({"*"});
  CHECK(ws({"http://attacker.example"}, ++v) == 101);
  CHECK(value() == v);
  CHECK(http({"", "attacker.example"}) == 200);
}

// The name of another site whose first label is the short name of this machine,
// made to lead to it. The page is then of the same origin as the server: the
// browser sends no Origin, and over http no Sec-Fetch-Site.
struct add_node_counter
{
  std::atomic_int count{0};
  void on_add(std::string, const ossia::net::parameter_data&) { count++; }
};

std::string forged_name()
{
  const auto machine = boost::asio::ip::host_name();
  return machine.substr(0, machine.find('.')) + ".example.org";
}

const char* const chrome = "User-Agent: Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) "
                           "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/159.0.0.0 Safari/537.36\r\n"
                           "Accept: */*\r\nAccept-Encoding: gzip, deflate\r\n"
                           "Accept-Language: fr-FR,fr;q=0.9\r\n";
// A page of Firefox may set its User-Agent, and empty its Accept-Language
const char* const firefox_disguised
    = "User-Agent: curl/8\r\nAccept: */*\r\nAccept-Language: \r\nAccept-Encoding: gzip, deflate\r\n";

void forged_page(ossia::net::device_base& dev, uint16_t port)
{
  add_node_counter added;
  dev.on_add_node_requested.connect<&add_node_counter::on_add>(added);
  for(const char* browser : {chrome, firefox_disguised})
  {
    INFO(browser);
    const headers h{"", forged_name() + ":" + std::to_string(port), "", browser};
    CHECK(request(port, h, false) == 403);
    CHECK(request(port, h, false, "/?ADD_NODE=forged&TYPE=f") == 403);
    CHECK(added.count == 0);
  }
  dev.on_add_node_requested.disconnect<&add_node_counter::on_add>(added);
}

// The same name, of a program that reaches this machine by its full name
void full_name(uint16_t port)
{
  for(const char* program :
      {"", "User-Agent: ossia\r\nAccept: */*\r\n", "User-Agent: curl/8.7.1\r\nAccept: */*\r\n",
       "Accept-Encoding: identity\r\nUser-Agent: Python-urllib/3.15\r\n"})
  {
    INFO(program);
    const headers h{"", forged_name(), "", program};
    CHECK(request(port, h, false) == 200);
    CHECK(request(port, h, false, "/?ADD_NODE=full&TYPE=f") == 200);
    CHECK(request(port, h, true) == 101);
  }
}
}

TEST_CASE("test_oscquery_web_pages", "[oscquery]")
{
  repro::api_server s{"origin"};
  repro::add_float(s.root(), "/p", 0.f);
  web_pages(
      static_cast<ossia::oscquery::oscquery_server_protocol&>(s.dev->get_protocol()),
      s.root(), s.ws);
}

TEST_CASE("test_oscquery_web_pages_asio", "[oscquery]")
{
  repro::asio_server s{"origin_asio"};
  repro::add_float(s.root(), "/p", 0.f);
  s.start();
  web_pages(*s.server, s.root(), s.ws);
}

TEST_CASE("test_oscquery_web_origin_rule", "[oscquery]")
{
  using namespace ossia::oscquery::detail;
  CHECK(host_of("Example.ORG.:80") == "example.org");
  CHECK(host_of("[FE80::1]:80") == "fe80::1");
  CHECK(host_of("a:b") == "");
  CHECK(host_of("a/b") == "");
  CHECK(!parse_origin("null"));
  CHECK(!parse_origin("example.org"));

  // The page of the public address the request reached
  ossia::net::http_request_info r;
  r.origins = {"http://193.0.2.7:8000"};
  r.websocket = true;
  r.local = boost::asio::ip::make_address("193.0.2.7");
  CHECK(web_origin_rule{}(r));
  r.local = boost::asio::ip::make_address("::ffff:193.0.2.7");
  CHECK(web_origin_rule{}(r));
  r.local = boost::asio::ip::make_address("193.0.2.8");
  CHECK_FALSE(web_origin_rule{}(r));

  // Two origins: both must be allowed
  r.origins = {"http://127.0.0.1", "http://attacker.example"};
  CHECK_FALSE(web_origin_rule{}(r));

  for(const char* ip : {"172.15.0.1", "172.32.0.1", "11.0.0.1", "100.63.0.1", "100.128.0.1",
                        "192.169.0.1", "2001:4860::1"})
    CHECK_FALSE(is_local_address(boost::asio::ip::make_address(ip)));
  for(const char* ip : {"172.31.0.1", "100.64.0.1", "169.254.1.1", "fe80::1", "fd00::1"})
    CHECK(is_local_address(boost::asio::ip::make_address(ip)));
}

TEST_CASE("test_oscquery_web_forged_name", "[oscquery][forged-name]")
{
  repro::api_server s{"origin"};
  repro::add_float(s.root(), "/p", 0.f);
  forged_page(*s.dev, s.ws);
}

TEST_CASE("test_oscquery_web_forged_name_asio", "[oscquery][forged-name]")
{
  repro::asio_server s{"origin_asio"};
  repro::add_float(s.root(), "/p", 0.f);
  s.start();
  forged_page(*s.dev, s.ws);
}

TEST_CASE("test_oscquery_full_name_program", "[oscquery][full-name]")
{
  repro::api_server s{"origin"};
  repro::add_float(s.root(), "/p", 0.f);
  full_name(s.ws);
}

TEST_CASE("test_oscquery_full_name_program_asio", "[oscquery][full-name]")
{
  repro::asio_server s{"origin_asio"};
  repro::add_float(s.root(), "/p", 0.f);
  s.start();
  full_name(s.ws);
}
