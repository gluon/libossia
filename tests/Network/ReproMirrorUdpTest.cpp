// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The UDP side of an OSCQuery client (oscquery_mirror_protocol), seen from
// the server: one socket for both directions, the port the system gave for
// port 0, and the NAME of HOST_INFO. Both servers where it applies: the one
// of the C API and the one of an ossia.device in Max (asio, under a
// multiplex). Loopback.
#include "ReproCommon.hpp"

#include <ossia/detail/json.hpp>
#include <ossia/network/common/network_logger.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/websocket/detail/hybi13.hpp>

#include "include_catch.hpp"

#include <condition_variable>
#include <sstream>

using namespace repro;

namespace
{
struct server_under_test
{
  std::unique_ptr<api_server> api;
  std::unique_ptr<asio_server> asio;

  server_under_test(bool use_asio, const std::string& name)
  {
    if(use_asio)
    {
      asio = std::make_unique<asio_server>(name);
      add_float(asio->root(), "/f", 0.f);
      asio->start();
    }
    else
    {
      api = std::make_unique<api_server>(name);
      add_float(api->root(), "/f", 0.f);
    }
  }
  uint16_t ws() const { return api ? api->ws : asio->ws; }
  std::string url() const { return "ws://127.0.0.1:" + std::to_string(ws()); }
  ossia::net::generic_device& dev() { return api ? *api->dev : *asio->dev; }
  ossia::net::parameter_base* param()
  {
    return ossia::net::find_node(dev().get_root_node(), "/f")->get_parameter();
  }
  const char* kind() const { return api ? "C API server" : "asio server"; }
};

// What a server answers to ?PEERS: its clients, and
// the UDP sources that are no client
struct peer
{
  int osc_port{}, sender_port{};
  long long packets{};
};
struct peers_reply
{
  std::vector<peer> clients;
  int senders{-1};
  std::string body;
  // The clients that declared a UDP port: the mirrors
  std::vector<peer> streaming() const
  {
    std::vector<peer> r;
    for(auto& c : clients)
      if(c.osc_port)
        r.push_back(c);
    return r;
  }
};

peers_reply read_peers(uint16_t ws, const char* query = "/?PEERS")
{
  peers_reply r;
  r.body = http_get(ws, query).body;
  rapidjson::Document d;
  d.Parse(r.body.c_str());
  if(d.HasParseError() || !d.IsObject())
    return r;
  if(auto it = d.FindMember("CLIENTS"); it != d.MemberEnd() && it->value.IsArray())
  {
    for(auto& c : it->value.GetArray())
    {
      peer p;
      if(auto m = c.FindMember("OSC_PORT"); m != c.MemberEnd() && m->value.IsInt())
        p.osc_port = m->value.GetInt();
      if(auto m = c.FindMember("SENDER_PORT"); m != c.MemberEnd() && m->value.IsInt())
        p.sender_port = m->value.GetInt();
      if(auto m = c.FindMember("PACKETS"); m != c.MemberEnd() && m->value.IsInt64())
        p.packets = m->value.GetInt64();
      r.clients.push_back(p);
    }
  }
  if(auto it = d.FindMember("SENDERS"); it != d.MemberEnd() && it->value.IsArray())
    r.senders = int(it->value.GetArray().Size());
  return r;
}

// A mirror sends its values over UDP once it has read the HOST_INFO of the
// server, and declares its port then
void wait_host_info(ossia::oscquery::oscquery_mirror_protocol& m)
{
  for(int t = 0; t < 3000 && !m.get_host_info().osc_port; t += 10)
    std::this_thread::sleep_for(10ms);
  std::this_thread::sleep_for(200ms);
}

// Every message the mirror receives from the server, one line each
struct inbound_count
{
  std::ostringstream out;
  ossia::net::network_logger logger;
  inbound_count()
  {
    auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(out, true);
    logger.inbound_logger = std::make_shared<spdlog::logger>("mirror_in", sink);
    logger.inbound_logger->flush_on(spdlog::level::info);
  }
  int lines()
  {
    logger.inbound_logger->flush();
    const std::string s = out.str();
    int n = 0;
    for(std::size_t at = s.find("[input]"); at != std::string::npos;
        at = s.find("[input]", at + 1))
      n++;
    return n;
  }
};

float as_float(const ossia::value& v)
{
  return ossia::convert<float>(v);
}
}

// The values of the client leave from the socket that receives those of the
// server: the server sees one UDP port for the client, the one it declared
// for both directions in START_OSC_STREAMING. The server still knows the
// client by that port: a value the client writes goes to the other clients,
// not back to it, and no UDP source is left that is no client.
TEST_CASE("Mirror: one UDP socket receives and sends", "[mirror-one-socket]")
{
  const bool use_asio = GENERATE(true, false);
  server_under_test s{use_asio, "one_socket"};
  s.dev().set_echo(true);
  ws_client other{s.ws()};
  REQUIRE(other.connected());
  other.command("LISTEN", "/f");

  inbound_count inbound;
  auto proto
      = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(s.url(), free_port(false));
  auto* mirror = proto.get();
  mirror->set_logger(inbound.logger);
  ossia::net::generic_device client{std::move(proto), "one_socket_client"};
  REQUIRE(mirror->update(client.get_root_node()));
  wait_host_info(*mirror);
  auto* node = ossia::net::find_node(client.get_root_node(), "/f");
  REQUIRE(node);
  auto* p = node->get_parameter();
  REQUIRE(p);
  std::atomic<float> last{-1.f};
  p->add_callback([&](const ossia::value& v) { last = as_float(v); });
  std::this_thread::sleep_for(500ms);

  // From the server to the client: what it LISTENs to arrives
  const int inbound_idle = inbound.lines();
  s.param()->push_value(0.25f);
  for(int t = 0; t < 200 && last != 0.25f; t++)
    std::this_thread::sleep_for(10ms);
  const float listened = last;
  std::this_thread::sleep_for(200ms);
  const int inbound_pushed = inbound.lines() - inbound_idle;

  // From the client to the server, 20 writes
  other.take();
  const int inbound_before = inbound.lines();
  for(int i = 1; i <= 20; i++)
  {
    p->push_value(float(i));
    std::this_thread::sleep_for(20ms);
  }
  for(int t = 0; t < 200 && as_float(s.param()->value()) != 20.f; t++)
    std::this_thread::sleep_for(10ms);
  std::this_thread::sleep_for(500ms);
  const float written = as_float(s.param()->value());
  const auto forwarded = ws_client::messages(other.take(), "/f").size();
  const int back = inbound.lines() - inbound_before;

  const auto peers = read_peers(s.ws());
  const auto mirrors = peers.streaming();
  std::printf(
      "mirror-one-socket: %s: value listened %g (%d message(s) in); 20 writes: server at %g, "
      "%zu forwarded to the other client, %d back to the writer; ?PEERS: %zu client(s) with a "
      "UDP port, OSC_PORT %d, SENDER_PORT %d, PACKETS %lld, %d sender(s) that are no client\n",
      s.kind(), listened, inbound_pushed, written, forwarded, back, mirrors.size(),
      mirrors.empty() ? 0 : mirrors[0].osc_port, mirrors.empty() ? 0 : mirrors[0].sender_port,
      mirrors.empty() ? 0ll : mirrors[0].packets, peers.senders);
  CHECK(listened == 0.25f);
  // The count of what comes in sees a value of the server
  CHECK(inbound_pushed >= 1);
  CHECK(written == 20.f);
  CHECK(forwarded == 20);
  CHECK(back == 0);
  REQUIRE(mirrors.size() == 1);
  CHECK(mirrors[0].osc_port > 0);
  CHECK(mirrors[0].sender_port == mirrors[0].osc_port);
  CHECK(mirrors[0].packets >= 20);
  CHECK(peers.senders == 0);
}

// A polled mirror, as ossia.client's, applies what its server sends on the
// thread that polls it: the callbacks of its parameters, ossia.client's
// outlets, run there, never on the thread of its socket ("ossia osc") nor on
// the one of its WebSocket. A critical parameter comes by the WebSocket.
TEST_CASE("Mirror: a polled mirror calls back on the polling thread", "[mirror-polled-thread]")
{
  const bool critical = GENERATE(false, true);
  server_under_test s{true, "polled_thread"};
  s.param()->set_critical(critical);
  auto proto
      = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(s.url(), free_port(false));
  auto* mirror = proto.get();
  ossia::net::generic_device client{std::move(proto), "polled_thread_client"};
  REQUIRE(mirror->update(client.get_root_node()));
  wait_host_info(*mirror);
  mirror->set_polled(true);
  auto* node = ossia::net::find_node(client.get_root_node(), "/f");
  REQUIRE(node);
  auto* p = node->get_parameter();
  REQUIRE(p);

  std::mutex m;
  std::vector<std::thread::id> threads;
  p->add_callback([&](const ossia::value&) {
    std::lock_guard lock{m};
    threads.push_back(std::this_thread::get_id());
  });
  auto calls = [&] {
    std::lock_guard lock{m};
    return threads.size();
  };
  // The LISTEN, and the value read again after it, applied
  for(int t = 0; t < 50; t++)
  {
    mirror->run_commands();
    std::this_thread::sleep_for(10ms);
  }
  const auto polling = std::this_thread::get_id();
  const auto first = calls();

  for(int i = 1; i <= 10; i++)
  {
    s.param()->push_value(float(i));
    std::this_thread::sleep_for(10ms);
  }
  std::this_thread::sleep_for(300ms);
  // Nothing polls meanwhile: nothing is applied
  const auto unpolled = calls() - first;
  for(int t = 0; t < 200 && as_float(p->value()) != 10.f; t++)
  {
    mirror->run_commands();
    std::this_thread::sleep_for(10ms);
  }
  std::size_t elsewhere = 0, total = 0;
  {
    std::lock_guard lock{m};
    total = threads.size();
    for(auto id : threads)
      elsewhere += id != polling;
  }
  std::printf(
      "mirror-polled-thread: %s: 10 values pushed: %zu called back before any poll; "
      "%zu callback(s) in all, %zu not on the polling thread; client at %g\n",
      critical ? "critical, WebSocket" : "UDP", unpolled, total, elsewhere,
      as_float(p->value()));
  CHECK(unpolled == 0);
  CHECK(elsewhere == 0);
  CHECK(as_float(p->value()) == 10.f);
}

// Port 0 asks the system for a free port. The client declares the port it
// got, so the values it follows arrive, and destroying it stops its receiving
// thread before the socket goes. A hundred clients, one after the other.
TEST_CASE("Mirror: local port 0 takes a free port", "[mirror-port-zero]")
{
  server_under_test s{true, "port_zero"};
  int connected = 0, declared = 0, received = 0;
  std::vector<int> ports;
  for(int i = 0; i < 100; i++)
  {
    auto proto = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(s.url(), 0);
    auto* mirror = proto.get();
    ossia::net::generic_device client{std::move(proto), "port_zero_client"};
    if(!mirror->update(client.get_root_node()))
      continue;
    connected++;
    // The first ten follow a value and are looked up on the server; the
    // others are created and destroyed at once, which is when it crashed
    if(i < 10)
    {
      wait_host_info(*mirror);
      auto* node = ossia::net::find_node(client.get_root_node(), "/f");
      REQUIRE(node);
      std::atomic<float> last{-1.f};
      node->get_parameter()->add_callback(
          [&](const ossia::value& v) { last = as_float(v); });
      std::this_thread::sleep_for(300ms);
      const auto mirrors = read_peers(s.ws()).streaming();
      if(mirrors.size() == 1 && mirrors[0].osc_port > 0)
      {
        declared++;
        ports.push_back(mirrors[0].osc_port);
      }
      const float v = 0.01f * float(i + 1);
      s.param()->push_value(v);
      for(int t = 0; t < 200 && last != v; t++)
        std::this_thread::sleep_for(10ms);
      if(last == v)
        received++;
    }
  }
  std::printf(
      "mirror-port-zero: 100 clients with port 0: %d connected and destroyed; of the first "
      "ten, %d declared a port to the server (first %d), %d received the value they follow\n",
      connected, declared, ports.empty() ? 0 : ports.front(), received);
  CHECK(connected == 100);
  CHECK(declared == 10);
  CHECK(received == 10);
}

// HOST_INFO carries the NAME of the server: the client keeps it.
TEST_CASE("Mirror: the NAME of HOST_INFO is read", "[mirror-hostinfo-name]")
{
  const bool use_asio = GENERATE(true, false);
  server_under_test s{use_asio, "bench-a"};
  auto proto
      = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(s.url(), free_port(false));
  auto* mirror = proto.get();
  ossia::net::generic_device client{std::move(proto), "name_client"};
  REQUIRE(mirror->update(client.get_root_node()));
  wait_host_info(*mirror);
  const auto info = mirror->get_host_info();
  const auto served = http_get(s.ws(), "/?HOST_INFO").body;
  std::printf("mirror-hostinfo-name: %s: HOST_INFO %s NAME bench-a; the client reads \"%s\"\n",
              s.kind(), served.find("\"NAME\":\"bench-a\"") != std::string::npos ? "carries" : "lacks",
              info.name.c_str());
  CHECK(served.find("\"NAME\":\"bench-a\"") != std::string::npos);
  CHECK(info.name == "bench-a");
}

namespace
{
// An OSCQuery server written by hand, as another implementation may be. It
// answers HOST_INFO only once the test lets it, and stops reading its
// WebSocket while the test says so. Its tree: /f, a float, and /text, a
// string. What it receives on its WebSocket and over UDP, in one list, in the
// order it read it. HTTP and WebSocket on one port, a thread per connection.
struct holding_server
{
  struct arrival
  {
    bool udp{};
    osc_message message;
  };

  boost::asio::io_context ctx;
  boost::asio::ip::tcp::acceptor acceptor{ctx};
  boost::asio::ip::udp::socket udp{ctx};
  uint16_t port{}, osc{};
  std::atomic_bool running{true}, paused{false};
  std::mutex mutex;
  std::condition_variable released_cv;
  bool released{};
  std::vector<arrival> arrivals;
  std::vector<std::thread> threads;
  std::thread accept_thread, udp_thread;

  holding_server()
  {
    using namespace boost::asio::ip;
    acceptor.open(tcp::v4());
    acceptor.bind({make_address("127.0.0.1"), 0});
    acceptor.listen();
    acceptor.non_blocking(true);
    port = acceptor.local_endpoint().port();
    udp.open(udp::v4());
    boost::system::error_code ignored;
    udp.set_option(boost::asio::socket_base::receive_buffer_size(1 << 20), ignored);
    udp.bind({make_address("127.0.0.1"), 0});
    udp.non_blocking(true);
    osc = udp.local_endpoint().port();
    accept_thread = std::thread([this] { accept_loop(); });
    udp_thread = std::thread([this] { udp_loop(); });
  }
  ~holding_server()
  {
    running = false;
    release_host_info();
    accept_thread.join();
    udp_thread.join();
    for(auto& t : threads)
      t.join();
  }
  std::string url() const { return "ws://127.0.0.1:" + std::to_string(port); }
  void release_host_info()
  {
    {
      std::lock_guard lock{mutex};
      released = true;
    }
    released_cv.notify_all();
  }
  std::vector<arrival> received()
  {
    std::lock_guard lock{mutex};
    return arrivals;
  }

  void accept_loop()
  {
    while(running)
    {
      auto s = std::make_shared<boost::asio::ip::tcp::socket>(ctx);
      boost::system::error_code ec;
      acceptor.accept(*s, ec);
      if(ec)
      {
        std::this_thread::sleep_for(2ms);
        continue;
      }
      s->non_blocking(true);
      threads.emplace_back([this, s] { serve(*s); });
    }
  }
  void udp_loop()
  {
    std::vector<char> buf(65536);
    while(running)
    {
      boost::system::error_code ec;
      boost::asio::ip::udp::endpoint from;
      const auto n = udp.receive_from(boost::asio::buffer(buf), from, 0, ec);
      if(ec)
      {
        std::this_thread::sleep_for(200us);
        continue;
      }
      std::vector<osc_message> got;
      decode_osc(buf.data(), n, got);
      std::lock_guard lock{mutex};
      for(auto& m : got)
        arrivals.push_back({true, m});
    }
  }
  // n bytes, or false once the server stops or the client closes. While
  // paused, a WebSocket is not read.
  bool read_exact(boost::asio::ip::tcp::socket& s, char* p, std::size_t n, bool pausable)
  {
    std::size_t got = 0;
    while(got < n)
    {
      if(!running)
        return false;
      if(pausable && paused)
      {
        std::this_thread::sleep_for(2ms);
        continue;
      }
      boost::system::error_code ec;
      const auto k = s.read_some(boost::asio::buffer(p + got, n - got), ec);
      if(ec == boost::asio::error::would_block || ec == boost::asio::error::try_again)
      {
        std::this_thread::sleep_for(1ms);
        continue;
      }
      if(ec)
        return false;
      got += k;
    }
    return true;
  }
  bool write_all(boost::asio::ip::tcp::socket& s, const std::string& data)
  {
    std::size_t sent = 0;
    while(sent < data.size() && running)
    {
      boost::system::error_code ec;
      const auto k = s.write_some(boost::asio::buffer(data.data() + sent, data.size() - sent), ec);
      if(ec == boost::asio::error::would_block || ec == boost::asio::error::try_again)
      {
        std::this_thread::sleep_for(1ms);
        continue;
      }
      if(ec)
        return false;
      sent += k;
    }
    return sent == data.size();
  }
  void serve(boost::asio::ip::tcp::socket& s)
  {
    std::string head;
    char c{};
    while(head.size() < 8192 && head.find("\r\n\r\n") == std::string::npos)
    {
      if(!read_exact(s, &c, 1, false))
        return;
      head.push_back(c);
    }
    const auto sp1 = head.find(' '), sp2 = head.find(' ', sp1 + 1);
    const std::string target = head.substr(sp1 + 1, sp2 - sp1 - 1);
    std::string lower = head;
    for(auto& ch : lower)
      ch = (char)std::tolower(ch);
    if(lower.find("upgrade: websocket") != std::string::npos)
    {
      std::string key;
      if(auto k = lower.find("sec-websocket-key:"); k != std::string::npos)
      {
        key = head.substr(k + 18, head.find("\r\n", k) - k - 18);
        key.erase(0, key.find_first_not_of(' '));
        key.erase(key.find_last_not_of(" \r") + 1);
      }
      boost::beast::websocket::detail::sec_ws_accept_type accept;
      boost::beast::websocket::detail::make_sec_ws_accept(accept, key);
      if(write_all(
             s, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                "Sec-WebSocket-Accept: "
                    + std::string(accept.data(), accept.size()) + "\r\n\r\n"))
        read_websocket(s);
    }
    else
    {
      std::string status = "200 OK", body;
      if(target.find("HOST_INFO") != std::string::npos)
      {
        std::unique_lock lock{mutex};
        released_cv.wait(lock, [this] { return released; });
        body = "{\"NAME\":\"holding\",\"OSC_PORT\":" + std::to_string(osc)
               + ",\"OSC_TRANSPORT\":\"UDP\",\"EXTENSIONS\":{\"LISTEN\":true,\"VALUE\":true}}";
      }
      else if(target == "/")
        body = "{\"FULL_PATH\":\"/\",\"ACCESS\":0,\"CONTENTS\":{"
               "\"f\":{\"FULL_PATH\":\"/f\",\"TYPE\":\"f\",\"ACCESS\":3,\"VALUE\":0.0},"
               "\"text\":{\"FULL_PATH\":\"/text\",\"TYPE\":\"s\",\"ACCESS\":3,\"VALUE\":\"\"}}}";
      else
        status = "204 No Content";
      write_all(
          s, "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\n"
                 + (body.empty() ? std::string{} : "Content-Length: " + std::to_string(body.size()) + "\r\n")
                 + "Connection: close\r\n\r\n" + body);
    }
    boost::system::error_code ec;
    s.shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
    s.close(ec);
  }
  void read_websocket(boost::asio::ip::tcp::socket& s)
  {
    std::string message;
    int message_opcode = 0;
    for(;;)
    {
      unsigned char h[2];
      if(!read_exact(s, (char*)h, 2, true))
        return;
      const bool fin = h[0] & 0x80;
      const int opcode = h[0] & 0x0f;
      uint64_t n = h[1] & 0x7f;
      if(n == 126 || n == 127)
      {
        unsigned char e[8];
        const int k = n == 126 ? 2 : 8;
        if(!read_exact(s, (char*)e, k, true))
          return;
        n = 0;
        for(int i = 0; i < k; i++)
          n = (n << 8) | e[i];
      }
      unsigned char mask[4]{};
      if((h[1] & 0x80) && !read_exact(s, (char*)mask, 4, true))
        return;
      std::string payload(std::size_t(n), '\0');
      if(n > 0 && !read_exact(s, payload.data(), payload.size(), true))
        return;
      for(std::size_t i = 0; i < payload.size(); i++)
        payload[i] = char(payload[i] ^ mask[i % 4]);
      if(opcode == 8)
        return;
      if(opcode == 9 && payload.size() < 126)
      {
        std::string pong{char(0x8A), char(payload.size())};
        write_all(s, pong + payload);
        continue;
      }
      if(opcode >= 8)
        continue;
      if(opcode != 0)
      {
        message_opcode = opcode;
        message.clear();
      }
      message += payload;
      if(!fin || message_opcode != 2)
        continue;
      std::vector<osc_message> got;
      decode_osc(message.data(), message.size(), got);
      std::lock_guard lock{mutex};
      for(auto& m : got)
        arrivals.push_back({false, m});
    }
  }
};
}

// A client writes its values over its WebSocket until it has read the
// HOST_INFO of the server, then over UDP. Values still waiting on its
// WebSocket then were overtaken by the next one, sent over UDP at once: the
// server applied the newer value, then the older ones, and kept an old one.
// The client goes on over the WebSocket until what waits there has left,
// then over UDP. (The servers do the same towards their clients:
// [stream-order] of ReproWebSocketTest.)
TEST_CASE("Mirror: UDP starts once what waits on the WebSocket has left", "[mirror-stream-order]")
{
  holding_server s;
  auto proto = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(s.url(), 0);
  auto* mirror = proto.get();
  ossia::net::generic_device client{std::move(proto), "holding_client"};
  // The tree is read; HOST_INFO is not answered yet
  REQUIRE(mirror->update(client.get_root_node()));
  auto* f = ossia::net::find_node(client.get_root_node(), "/f");
  auto* text = ossia::net::find_node(client.get_root_node(), "/text");
  REQUIRE(f);
  REQUIRE(text);
  REQUIRE(!mirror->get_host_info().osc_port);

  // The server stops reading: 16 MiB wait on the client's WebSocket, more
  // than the system keeps, then the value 1 behind them
  s.paused = true;
  const std::string chunk(1 << 16, 'x');
  for(int i = 0; i < 256; i++)
    text->get_parameter()->push_value(chunk);
  f->get_parameter()->push_value(1.f);
  std::this_thread::sleep_for(300ms);

  // HOST_INFO now: the client could switch to UDP. The value 2, written
  // after all of them, must not reach the server before them.
  s.release_host_info();
  wait_host_info(*mirror);
  REQUIRE(mirror->get_host_info().osc_port.value_or(0) == s.osc);
  f->get_parameter()->push_value(2.f);
  std::this_thread::sleep_for(300ms);
  bool overtook = false;
  for(auto& a : s.received())
    overtook |= a.message.address == "/f";

  // The server reads again: the last value it gets for /f is the last one
  // written
  s.paused = false;
  auto values_of_f = [&] {
    std::vector<holding_server::arrival> r;
    for(auto& a : s.received())
      if(a.message.address == "/f")
        r.push_back(a);
    return r;
  };
  for(int t = 0; t < 500 && values_of_f().size() < 2; t++)
    std::this_thread::sleep_for(10ms);
  std::this_thread::sleep_for(200ms);
  const auto before = values_of_f();
  std::string order;
  for(auto& a : before)
    order += (order.empty() ? "" : ", ") + std::to_string(int(a.message.value)) + (a.udp ? " (UDP)" : " (WebSocket)");

  // Once nothing waits, the values go over UDP
  f->get_parameter()->push_value(3.f);
  bool streams = false;
  for(int t = 0; t < 100 && !streams; t++)
  {
    std::this_thread::sleep_for(10ms);
    for(auto& a : values_of_f())
      streams |= a.udp && a.message.value == 3.f;
  }
  std::printf("mirror-stream-order: the value written last reached the server before the 256 that waited: %d; the server received for /f: %s; UDP once nothing waits: %d\n",
              int(overtook), order.c_str(), int(streams));
  CHECK(!overtook);
  REQUIRE(before.size() == 2);
  CHECK(before[0].message.value == 1.f);
  CHECK(before[1].message.value == 2.f);
  CHECK(streams);
}
