// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The WebSocket client (websocket_client_beast): its pings, its stop, its
// destruction and its reconnection, each against a plain server on 127.0.0.1.
#include "WsClientCommon.hpp"

#include <ossia/network/generic/generic_device.hpp>
#include <ossia/protocols/osc/osc_factory.hpp>

#include "include_catch.hpp"

#include <cstdio>
#include <future>
#include <mutex>
#include <utility>
#include <vector>

using namespace ws_client_test;

// stop() from another thread while the timer re-arms itself: nothing is
// left that keeps the context running
TEST_CASE("WebSocket client: stop() from another thread while its timer re-arms", "[ws-client-stop-thread]")
{
  server s;
  const int rounds = 400;
  int late = 0, not_opened = 0;
  double worst = 0;
  for(int r = 0; r < rounds; r++)
  {
    boost::asio::io_context ctx;
    client_t ws{ctx};
    ws.set_idle_timeout(3000ms);
    ws.set_ping_interval(1ms);
    ws.connect(s.url());
    auto out = std::async(std::launch::async, [&] { ctx.run(); });
    if(!wait_for([&] { return ws.connected(); }, 2000ms))
      not_opened++;
    std::this_thread::sleep_for(std::chrono::microseconds(500 + (r * 37) % 2500));
    const auto t0 = std::chrono::steady_clock::now();
    ws.stop();
    if(out.wait_for(1000ms) != std::future_status::ready)
      late++;
    worst = std::max(
        worst, std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - t0)
                   .count());
    ctx.stop();
    out.wait();
  }
  std::printf("ws-client-stop-thread: rounds %d, not opened %d, context still running 1 s after stop() %d, worst %.1f ms\n",
              rounds, not_opened, late, worst);
  CHECK(not_opened == 0);
  CHECK(late == 0);
}

// The client destroyed while its context runs on: what still runs
// for it reaches nothing of it. A plain build crashes on it, AddressSanitizer
// says where
static void destroy_rounds(const char* name, bool stop_first, int rounds)
{
  server s;
  boost::asio::io_context ctx;
  auto guard = boost::asio::make_work_guard(ctx);
  std::thread t{[&] { ctx.run(); }};
  int opened = 0;
  for(int r = 0; r < rounds; r++)
  {
    auto ws = std::make_unique<client_t>(ctx);
    ws->set_idle_timeout(3000ms);
    ws->set_ping_interval(1ms);
    ws->connect(s.url());
    opened += wait_for([&] { return ws->connected(); }, 2000ms);
    std::this_thread::sleep_for(3ms);
    if(stop_first)
      ws->stop();
    ws.reset();
  }
  std::this_thread::sleep_for(50ms);
  guard.reset();
  ctx.stop();
  t.join();
  std::printf("ws-client-destroyed: %s rounds %d, opened %d, survived\n", name, rounds, opened);
}
TEST_CASE("WebSocket client: destroyed after stop() while its context runs", "[ws-client-destroyed]")
{
  destroy_rounds("stop() then destroyed:", true, 100);
}
TEST_CASE("WebSocket client: destroyed without stop() while its context runs", "[ws-client-destroyed]")
{
  destroy_rounds("destroyed alone:", false, 100);
}

// The first connection drops in the middle of a message, the same client
// connects again: the next message arrives alone
TEST_CASE("WebSocket client: connected again after half a message", "[ws-client-reconnect]")
{
  server s{[](int i, tcp::socket& sock, std::atomic_bool& done) {
    if(i == 0)
    {
      write_bytes(sock, std::string_view{"\x81\x0astale", 7});
      std::this_thread::sleep_for(100ms);
      boost::beast::error_code ec;
      sock.shutdown(tcp::socket::shutdown_both, ec);
      sock.close(ec);
      return;
    }
    write_bytes(sock, std::string_view{"\x81\x05hello", 7});
    for(int k = 0; k < 300 && !done; k++)
      std::this_thread::sleep_for(10ms);
  }};
  std::mutex m;
  std::vector<std::string> messages;
  boost::asio::io_context ctx;
  auto guard = boost::asio::make_work_guard(ctx);
  client_t ws{
      ctx, [&](const ossia::net::ws_connection_handle&, ossia::net::ws_opcode,
               const std::string& msg) {
    std::lock_guard l{m};
    messages.push_back(msg);
  }};
  ws.connect(s.url());
  std::thread t{[&] { ctx.run(); }};
  REQUIRE(wait_for([&] { return s.accepted == 1; }, 2000ms));
  // Well after the first connection is over: only what it left is tested
  std::this_thread::sleep_for(400ms);
  CHECK(!ws.connected());
  ws.connect(s.url());
  auto count = [&] {
    std::lock_guard l{m};
    return messages.size();
  };
  wait_for([&] { return count() > 0; }, 2000ms);
  {
    std::lock_guard l{m};
    std::printf("ws-client-reconnect: second connection, sent \"hello\", received \"%s\"\n",
                messages.empty() ? "(nothing)" : messages[0].c_str());
    CHECK(messages == std::vector<std::string>{"hello"});
  }
  ws.stop();
  std::this_thread::sleep_for(50ms);
  guard.reset();
  ctx.stop();
  t.join();
}

// A ping interval of 0, or not below the idle timeout, with a live server
TEST_CASE("WebSocket client: a ping interval that does not fit the idle timeout", "[ws-client-ping-interval]")
{
  for(auto [ping, idle] : {std::pair{0ms, 500ms}, {500ms, 500ms}, {5000ms, 500ms}, {200ms, 0ms}})
  {
    server s;
    boost::asio::io_context ctx;
    client_t ws{ctx};
    ws.set_idle_timeout(idle);
    ws.set_ping_interval(ping);
    ws.connect(s.url());
    std::thread t{[&] { ctx.run(); }};
    REQUIRE(wait_for([&] { return s.accepted == 1; }, 2000ms));
    std::this_thread::sleep_for(1500ms);
    const bool kept = ws.connected();
    const int pings = s.pings;
    std::printf("ws-client-ping-interval: ping %d ms, idle timeout %d ms, live server: kept %d after 1.5 s, %d pings\n",
                int(ping.count()), int(idle.count()), int(kept), pings);
    CHECK(kept);
    CHECK(pings < 50);
    ws.stop();
    std::this_thread::sleep_for(50ms);
    ctx.stop();
    t.join();
  }
}

// Destroyed before its connection is made: nothing goes on connecting
TEST_CASE("WebSocket client: destroyed while it connects", "[ws-client-destroyed]")
{
  server s;
  boost::asio::io_context ctx;
  auto guard = boost::asio::make_work_guard(ctx);
  std::thread t{[&] { ctx.run(); }};
  for(int r = 0; r < 200; r++)
  {
    auto ws = std::make_unique<client_t>(ctx);
    ws->connect(s.url());
    std::this_thread::sleep_for(std::chrono::microseconds((r * 13) % 700));
  }
  std::this_thread::sleep_for(50ms);
  guard.reset();
  // Nothing is left in the context: run() returns by itself
  auto out = std::async(std::launch::async, [&] { t.join(); });
  const bool returned = out.wait_for(2000ms) == std::future_status::ready;
  std::printf("ws-client-destroyed: while it connects: context left empty %d\n", int(returned));
  CHECK(returned);
  ctx.stop();
  out.wait();
}

// stop() while the connection is being made: it does not open afterwards
TEST_CASE("WebSocket client: stopped while it connects", "[ws-client-stop-connecting]")
{
  server s;
  boost::asio::io_context ctx;
  auto guard = boost::asio::make_work_guard(ctx);
  std::thread t{[&] { ctx.run(); }};
  int opened_after = 0;
  std::vector<std::unique_ptr<client_t>> clients;
  for(int r = 0; r < 200; r++)
  {
    auto& ws = clients.emplace_back(std::make_unique<client_t>(ctx));
    ws->connect(s.url());
    std::this_thread::sleep_for(std::chrono::microseconds((r * 13) % 700));
    ws->stop();
    std::this_thread::sleep_for(2ms);
    opened_after += ws->connected();
  }
  std::printf("ws-client-stop-connecting: rounds 200, open 2 ms after stop() %d\n", opened_after);
  CHECK(opened_after == 0);
  guard.reset();
  ctx.stop();
  t.join();
}

// The destructor waits for the message handler that runs, and none runs after
TEST_CASE("WebSocket client: destroyed while its handler runs", "[ws-client-destroyed]")
{
  server s{[](int, tcp::socket& sock, std::atomic_bool& done) {
    write_bytes(sock, std::string_view{"\x81\x05hello\x81\x05hello", 14});
    for(int k = 0; k < 300 && !done; k++)
      std::this_thread::sleep_for(10ms);
  }};
  boost::asio::io_context ctx;
  auto guard = boost::asio::make_work_guard(ctx);
  std::thread t{[&] { ctx.run(); }};
  std::atomic_int entered{0}, left{0};
  auto ws = std::make_unique<client_t>(
      ctx, [&](const ossia::net::ws_connection_handle&, ossia::net::ws_opcode, std::string&) {
    entered++;
    std::this_thread::sleep_for(100ms);
    left++;
  });
  ws->connect(s.url());
  REQUIRE(wait_for([&] { return entered > 0; }, 2000ms));
  ws.reset();
  const int in = entered, out = left;
  std::this_thread::sleep_for(250ms);
  std::printf("ws-client-destroyed: while its handler runs: entered %d, left %d, entered later %d\n",
              in, out, entered - in);
  CHECK(in == out);
  CHECK(entered == in);
  guard.reset();
  ctx.stop();
  t.join();
}

// An OSC device over a WebSocket client, removed while the network goes on
TEST_CASE("OSC over WebSocket: the client device removed while its context runs", "[ws-client-destroyed]")
{
  server s;
  auto ctx = ossia::net::create_network_context();
  auto guard = boost::asio::make_work_guard(ctx->context);
  std::thread t{[&] { ctx->context.run(); }};
  int opened = 0;
  for(int r = 0; r < 50; r++)
  {
    using conf = ossia::net::osc_protocol_configuration;
    auto proto = ossia::net::make_osc_protocol(
        ctx, {.mode = conf::MIRROR, .version = conf::OSC1_1, .transport = ossia::net::ws_client_configuration{{s.url()}}});
    REQUIRE(proto);
    ossia::net::generic_device dev{std::move(proto), "osc"};
    opened += wait_for([&] { return dev.get_protocol().connected(); }, 2000ms);
  }
  std::this_thread::sleep_for(50ms);
  std::printf("ws-client-destroyed: OSC device: rounds 50, opened %d, survived\n", opened);
  CHECK(opened == 50);
  guard.reset();
  ctx->context.stop();
  t.join();
}
