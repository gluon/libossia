// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// An OSCQuery server given port 0 lets the system choose its ports, then
// says which ones it took: get_osc_port() and get_ws_port(), HOST_INFO
// (OSC_PORT, WS_PORT) and its mDNS announcement. Before, it kept the 0 it was
// given: HOST_INFO and mDNS announced port 0, and a client could not reach it.
// oscquery_asio::oscquery_server_protocol, as the ossia-juce module, Max and
// Unity build it. Loopback, except the mDNS case.
#include "ReproCommon.hpp"

#include "include_catch.hpp"

#include <rapidjson/document.h>

#if defined(OSSIA_DNSSD)
#include <servus/servus.h>
#endif

using namespace repro;

namespace
{
// The server, given port 0 for both, under a multiplex, its context run by a
// thread
struct port_zero_server
{
  ossia::net::network_context_ptr ctx = ossia::net::create_network_context();
  ossia::net::generic_device dev;
  ossia::oscquery_asio::oscquery_server_protocol* server{};
  ossia::net::parameter_base* p{};
  std::thread net;

  port_zero_server(const std::string& name, const std::string& bind)
      : dev{std::make_unique<ossia::net::multiplex_protocol>(), name}
  {
    p = add_float(dev.get_root_node(), "/p", 0.f);
    auto s = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
        ctx, 0, 0, false, bind);
    server = s.get();
    static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol()).expose_to(std::move(s));
    net = std::thread([this] { ctx->run(); });
  }
  ~port_zero_server()
  {
    ossia::net::stop_network_context(*ctx);
    net.join();
  }
};

// closesocket on Windows: close() there takes a file of the C runtime, and a
// Winsock socket given to it ends the program (0xc0000409)
void send_udp(uint16_t port, const std::string& m)
{
  int fd = int(::socket(AF_INET, SOCK_DGRAM, 0));
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons(port);
  ::sendto(fd, m.data(), int(m.size()), 0, (sockaddr*)&a, sizeof(a));
  test_sockets::close_socket(fd);
}
}

TEST_CASE("Port 0: the server says the ports it took", "[port0]")
{
  port_zero_server s{"port_zero", "127.0.0.1"};
  const int ws = s.server->get_ws_port();
  const int osc = s.server->get_osc_port();
  std::printf("port0: WebSocket %d, OSC %d\n", ws, osc);
  REQUIRE(ws > 0);
  REQUIRE(osc > 0);

  // HOST_INFO, read on the port the server says, gives those two ports
  const auto reply = http_get(uint16_t(ws), "/?HOST_INFO");
  REQUIRE(reply.status == 200);
  rapidjson::Document d;
  d.Parse(reply.body.c_str());
  REQUIRE(!d.HasParseError());
  REQUIRE(d.HasMember("WS_PORT"));
  REQUIRE(d.HasMember("OSC_PORT"));
  CHECK(d["WS_PORT"].GetInt() == ws);
  CHECK(d["OSC_PORT"].GetInt() == osc);

  // A value sent over UDP to the OSC port it says is applied: that port is
  // the one its socket is bound to
  send_udp(uint16_t(osc), osc_float("/p", 0.75f));
  bool applied = false;
  for(int i = 0; i < 100 && !applied; i++)
  {
    applied = ossia::convert<float>(s.p->value()) == 0.75f;
    if(!applied)
      std::this_thread::sleep_for(20ms);
  }
  CHECK(applied);
}

#if defined(OSSIA_DNSSD)
// Announces on the local network for a few seconds
TEST_CASE("Port 0: mDNS announces the port the server took", "[port0-mdns]")
{
  const std::string name = "port_zero_" + std::to_string(getpid());
  port_zero_server s{name, "0.0.0.0"};
  const int ws = s.server->get_ws_port();
  REQUIRE(ws > 0);

  servus::Servus browser{"_oscjson._tcp"};
  browser.beginBrowsing(servus::Interface::IF_ALL);
  std::string announced;
  for(int i = 0; i < 300 && announced.empty(); i++)
  {
    browser.browse(10);
    for(const auto& instance : browser.getInstances())
      if(instance.rfind(name, 0) == 0)
        announced = browser.get(instance, "servus_port");
  }
  browser.endBrowsing();
  std::printf("port0-mdns: WebSocket %d, announced \"%s\"\n", ws, announced.c_str());
  REQUIRE(!announced.empty());
  CHECK(announced == std::to_string(ws));
}
#endif
