// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// A TCP port has one server: a second one is told the port is in use, and the
// clients still reach the first. On Windows, SO_REUSEADDR let both listen, and
// a client reached either.
// The WebSocket server of OSCQuery in its three ways to listen, the two
// OSCQuery servers, the TCP server of OSC and the Socket.IO server. Then, a
// port that was just left can be taken back. Loopback only.
#include "ReproCommon.hpp"

#include <ossia/network/sockets/tcp_socket.hpp>
#include <ossia/network/sockets/websocket_server_beast.hpp>
#include <ossia/protocols/socketio/socketio_server.hpp>

#include "include_catch.hpp"

#include <functional>

using namespace repro;

namespace
{
using ws_server = ossia::net::websocket_server_beast;

// A program that listens on a port, over IPv4, without any option
struct holder
{
  int fd = int(::socket(AF_INET, SOCK_STREAM, 0));
  uint16_t port{};

  explicit holder(uint32_t address = INADDR_ANY)
  {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(address);
    ::bind(fd, (sockaddr*)&a, sizeof(a));
    ::listen(fd, 8);
    socklen_t len = sizeof(a);
    ::getsockname(fd, (sockaddr*)&a, &len);
    port = ntohs(a.sin_port);
  }
  ~holder() { close_socket(fd); }
};

void listen_as(ws_server& s, const std::string& how, uint16_t port)
{
  if(how == "one address")
  {
    s.listen("127.0.0.1", port);
    return;
  }
  s.set_dual_stack(how == "dual stack");
  s.listen(port);
}

bool refused(const std::function<void()>& f)
{
  try
  {
    f();
  }
  catch(const std::exception& e)
  {
    std::printf("refused: %s\n", e.what());
    return true;
  }
  return false;
}
}

TEST_CASE("websocket_server_port_in_use", "[port_in_use]")
{
  const std::string how = GENERATE("IPv4", "dual stack", "one address");
  CAPTURE(how);
  auto ctx = ossia::net::create_network_context();

  SECTION("by a server of the same kind")
  {
    ws_server first{ctx};
    listen_as(first, how, 0);
    REQUIRE(first.local_port() != 0);
    ws_server second{ctx};
    CHECK(refused([&] { listen_as(second, how, first.local_port()); }));
  }
  SECTION("by a dual-stack server")
  {
    ws_server first{ctx};
    listen_as(first, "dual stack", 0);
    ws_server second{ctx};
    // One address beside a server on all of them: the system decides, except on
    // Windows, where the first has the exclusive use of its port
#if !defined(_WIN32)
    if(how == "one address")
      return;
#endif
    CHECK(refused([&] { listen_as(second, how, first.local_port()); }));
  }
  SECTION("by another program")
  {
    holder other{how == "one address" ? INADDR_LOOPBACK : INADDR_ANY};
    REQUIRE(other.port != 0);
    ws_server server{ctx};
    CHECK(refused([&] { listen_as(server, how, other.port); }));
  }
}

// Each beside a server of its own kind, on the same addresses: the asio one on
// the loopback, the classic one on every address
TEST_CASE("oscquery_server_port_in_use", "[port_in_use]")
{
  uint16_t port = 0;
  const auto first_answers = [&] {
    for(int i = 0; i < 10; i++)
      if(http_get(port, "/first?VALUE").body.find("1") == std::string::npos)
        return false;
    return true;
  };

  SECTION("asio")
  {
    asio_server first{"first"};
    add_float(first.root(), "/first", 1.f);
    first.start();
    port = first.ws;
    auto ctx = ossia::net::create_network_context();
    CHECK(refused([&] {
      ossia::oscquery_asio::oscquery_server_protocol second{
          ctx, free_port(false), port, false, "127.0.0.1"};
      ossia::net::generic_device dev{
          std::make_unique<ossia::net::multiplex_protocol>(), "second"};
      second.set_device(dev);
    }));
    CHECK(first_answers());
  }
  SECTION("classic")
  {
    api_server first{"first"};
    add_float(first.root(), "/first", 1.f);
    port = first.ws;
    CHECK(refused([&] {
      auto p = std::make_unique<ossia::oscquery::oscquery_server_protocol>(
          free_port(false), port);
      p->disable_zeroconf();
      ossia::net::generic_device dev{std::move(p), "second"};
    }));
    CHECK(first_answers());
  }
}

TEST_CASE("tcp_server_port_in_use", "[port_in_use]")
{
  auto ctx = ossia::net::create_network_context();
  const std::string bind = GENERATE("0.0.0.0", "127.0.0.1");
  CAPTURE(bind);
  ossia::net::inbound_socket_configuration conf{};
  conf.bind = bind;
  conf.port = 0;
  ossia::net::tcp_server first{conf, ctx};
  conf.port = first.m_acceptor.local_endpoint().port();
  CHECK(refused([&] { ossia::net::tcp_server second{conf, ctx}; }));
}

// It says nothing of a port it cannot have, but leaves it to who holds it
TEST_CASE("socketio_server_port_in_use", "[port_in_use]")
{
  holder other;
  auto ctx = ossia::net::create_network_context();
  ossia::net::socketio_server server{ctx};
  server.listen(other.port);
  std::thread net{[&] { ctx->run(); }};

  // Whoever answers an HTTP request is not the holder, which never does
  const auto reply = http_get(other.port, "/socket.io/?EIO=4&transport=polling", 500);
  ossia::net::stop_network_context(*ctx);
  net.join();
  CHECK(reply.status <= 0);
}

// A server turned off and on again, with a client connected when it stops: the
// connections it leaves behind do not hold its port
TEST_CASE("websocket_server_takes_its_port_back", "[port_in_use]")
{
  const std::string how = GENERATE("IPv4", "dual stack", "one address");
  CAPTURE(how);
  uint16_t port = 0;
  for(int i = 0; i < 5; i++)
  {
    auto ctx = ossia::net::create_network_context();
    ws_server server{ctx};
    REQUIRE_NOTHROW(listen_as(server, how, port));
    port = server.local_port();
    REQUIRE(port != 0);

    std::thread net{[&] { ctx->run(); }};
    const int client = connect_loopback(port, 2000);
    CHECK(client >= 0);
    std::this_thread::sleep_for(50ms);
    server.stop();
    ossia::net::stop_network_context(*ctx);
    net.join();
    if(client >= 0)
      close_socket(client);
  }
}
