// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The WebSocket client socket of the QML protocols: the real header, against
// the few Qt types of Network/qt_stub, so that it runs where Qt is not.
#include "WsClientCommon.hpp"

#include <ossia-qt/protocols/qml_ws_outbound_socket.hpp>

#include "include_catch.hpp"

#include <cstdio>

using namespace ws_client_test;
using socket_t = ossia::qt::qml_websocket_outbound_socket;

namespace
{
// The state of the socket is private
template <auto Member>
struct reach
{
  friend std::shared_ptr<socket_t::state>& state_of(socket_t& s) { return s.*Member; }
};
std::shared_ptr<socket_t::state>& state_of(socket_t&);
template struct reach<&socket_t::m_state>;

struct running_context
{
  boost::asio::io_context ctx;
  boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard{
      ctx.get_executor()};
  std::thread thread{[this] { ctx.run(); }};
  ~running_context()
  {
    ctx.stop();
    thread.join();
  }
};
}

// The socket gone, its client goes with it
TEST_CASE("QML WebSocket client socket: destroyed with its client", "[qml-ws-outbound]")
{
  server s;
  running_context c;
  std::weak_ptr<socket_t::state> state;
  {
    socket_t sock;
    sock.open({.host = "127.0.0.1", .port = s.port}, c.ctx);
    state = state_of(sock);
    REQUIRE(wait_for([&] { return state_of(sock)->client->connected(); }, 2000ms));
  }
  const bool freed = wait_for([&] { return state.expired(); }, 1000ms);
  std::printf("qml-ws-outbound: socket destroyed: its client too %d\n", int(freed));
  CHECK(freed);
}

// Opened again, the socket leaves its first connection: the server, which
// takes one at a time, gets the second
TEST_CASE("QML WebSocket client socket: opened again", "[qml-ws-outbound]")
{
  server s;
  running_context c;
  socket_t sock;
  sock.open({.host = "127.0.0.1", .port = s.port}, c.ctx);
  REQUIRE(wait_for([&] { return s.accepted == 1; }, 2000ms));
  sock.open({.host = "127.0.0.1", .port = s.port}, c.ctx);
  const bool second = wait_for([&] { return s.accepted == 2; }, 1000ms);
  std::printf("qml-ws-outbound: opened again: first connection left %d\n", int(second));
  CHECK(second);
}

// The messages still reach the script
TEST_CASE("QML WebSocket client socket: receives", "[qml-ws-outbound]")
{
  server s{[](int, tcp::socket& sock, std::atomic_bool& done) {
    write_bytes(sock, std::string_view{"\x81\x05hello", 7});
    for(int k = 0; k < 300 && !done; k++)
      std::this_thread::sleep_for(10ms);
  }};
  std::atomic_int received{0};
  running_context c;
  socket_t sock;
  sock.onTextMessage = QJSValue{[&] { received++; }};
  sock.open({.host = "127.0.0.1", .port = s.port}, c.ctx);
  CHECK(wait_for([&] { return received == 1; }, 2000ms));
}
