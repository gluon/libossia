// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// Stopping the WebSocket client of an OSCQuery mirror from another thread
// than the one that runs it, while its writes are in flight: the mirror does
// so when it is destroyed (cleanup_connections). Against the asio server of
// an ossia.device, on 127.0.0.1, not announced. The race shows under
// ThreadSanitizer on every run; without it, now and then as a SIGSEGV in the
// write the client's thread was doing.
#include "ReproCommon.hpp"

#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/sockets/websocket_client_beast.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include "include_catch.hpp"

using namespace repro;

TEST_CASE("WebSocket client: stopped from another thread while it writes", "[ws-client-stop]")
{
  asio_server s{"ws_client_stop"};
  add_float(s.root(), "/a", 0.f);
  s.start();
  const std::string url = "ws://127.0.0.1:" + std::to_string(s.ws);
  const std::string listen = R"({"COMMAND":"LISTEN","DATA":"/a"})";

  const int rounds = 100;
  int opened = 0;
  for(int r = 0; r < rounds; r++)
  {
    auto client = std::make_unique<ossia::net::websocket_client_beast>(
        [](const ossia::net::ws_connection_handle&, ossia::net::ws_opcode, std::string&) {});
    std::thread run([&] { client->connect_and_run(url); });
    for(int i = 0; i < 2000 && !client->connected(); i++)
      std::this_thread::sleep_for(1ms);
    if(client->connected())
    {
      opened++;
      // writes queued on the client's strand, the first ones in flight
      for(int i = 0; i < 200; i++)
        client->send_message(listen);
    }
    client->stop();
    run.join();
  }
  INFO(opened << " of " << rounds << " clients opened");
  REQUIRE(opened == rounds);
}

#include <ossia/network/sockets/websocket_server_beast.hpp>

namespace
{
// What the client and the server of this library let a test set, if anything
template <typename T>
bool set_idle_timeout(T& t, std::chrono::milliseconds ms)
{
  if constexpr(requires { t.set_idle_timeout(ms); })
  {
    t.set_idle_timeout(ms);
    return true;
  }
  return false;
}
template <typename T>
bool set_write_queue_limit(T& t, std::size_t bytes)
{
  if constexpr(requires { t.set_write_queue_limit(bytes); })
  {
    t.set_write_queue_limit(bytes);
    return true;
  }
  return false;
}

// A WebSocket server whose context a test stops and resumes: stopped, it
// neither reads nor answers a ping, and closes nothing, as a machine gone
struct freezable_server
{
  ossia::net::network_context_ptr ctx = ossia::net::create_network_context();
  ossia::net::websocket_server_beast ws{ctx};
  uint16_t port = free_port(true);
  std::atomic<int> opened{0}, closed{0};
  std::atomic<std::size_t> received{0};
  std::thread thread;
  freezable_server()
  {
    ws.set_open_handler([this](ossia::net::ws_connection_handle) { opened++; });
    ws.set_close_handler([this](ossia::net::ws_connection_handle) { closed++; });
    ws.set_message_handler(
        [this](const ossia::net::ws_connection_handle&, ossia::net::ws_opcode,
               const std::string& text) {
      received += text.size();
      return ossia::net::server_reply{};
    });
    ws.listen("127.0.0.1", port);
    thread = std::thread([this] { ctx->run(); });
  }
  void freeze()
  {
    ossia::net::stop_network_context(*ctx);
    thread.join();
  }
  ~freezable_server()
  {
    if(thread.joinable())
      freeze();
    ws.stop();
  }
  std::string url() const { return "ws://127.0.0.1:" + std::to_string(port); }
};
}

// A server that goes without closing its connection: its client sees it by
// its silence, within the idle timeout, instead of never. Silence alone is
// not it: a server at rest sends nothing for a long time and is alive. The
// client pings an idle connection, and closes it only when nothing comes
// back: a server that answers the pings is kept, however long it says
// nothing else.
TEST_CASE("WebSocket client: a server gone silent is seen", "[ws-client-idle]")
{
  freezable_server s;
  std::atomic_bool closed{false};
  auto client = std::make_unique<ossia::net::websocket_client_beast>(
      [](const ossia::net::ws_connection_handle&, ossia::net::ws_opcode, std::string&) {});
  const bool settable = set_idle_timeout(*client, 1000ms);
  std::thread run([&] { client->connect_and_run(s.url()); });
  for(int i = 0; i < 2000 && !client->connected(); i++)
    std::this_thread::sleep_for(1ms);
  REQUIRE(client->connected());
  // Alive and silent for more than three idle timeouts: kept
  std::this_thread::sleep_for(3500ms);
  const bool kept = client->connected();
  s.freeze();
  const auto t0 = std::chrono::steady_clock::now();
  for(int i = 0; i < 4000 && client->connected(); i++)
    std::this_thread::sleep_for(1ms);
  closed = !client->connected();
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::printf("ws-client-idle: idle timeout settable %d (1 s); server alive and silent for 3.5 s: kept %d; server frozen: the client saw it %d, after %lld ms\n",
              int(settable), int(kept), int(closed.load()), (long long)ms);
  CHECK(settable);
  CHECK(kept);
  CHECK(closed);
  CHECK(!client->connected());
  client->stop();
  run.join();
}

// What waits to be written to a peer that does not read is bounded, on both
// sides: past the bound the connection is closed, instead of the memory of
// the process growing without end.
TEST_CASE("WebSocket client: what waits for a server that does not read is bounded", "[ws-queue-limit]")
{
  freezable_server s;
  std::atomic_bool closed{false};
  auto client = std::make_unique<ossia::net::websocket_client_beast>(
      [](const ossia::net::ws_connection_handle&, ossia::net::ws_opcode, std::string&) {});
  const bool settable = set_write_queue_limit(*client, 4 << 20);
  set_idle_timeout(*client, 60000ms);
  std::thread run([&] { client->connect_and_run(s.url()); });
  for(int i = 0; i < 2000 && !client->connected(); i++)
    std::this_thread::sleep_for(1ms);
  REQUIRE(client->connected());
  s.freeze();
  // 64 MiB to a server that reads nothing
  const std::string chunk(1 << 16, 'x');
  for(int i = 0; i < 1024 && client->connected(); i++)
    client->send_binary_message(chunk);
  for(int i = 0; i < 3000 && client->connected(); i++)
    std::this_thread::sleep_for(1ms);
  closed = !client->connected();
  std::printf("ws-queue-limit: client: limit settable %d; closed once past it: %d\n",
              int(settable), int(closed.load()));
  CHECK(settable);
  CHECK(closed);
  client->stop();
  run.join();
}

TEST_CASE("WebSocket server: what waits for a client that does not read is bounded", "[ws-queue-limit]")
{
  freezable_server s;
  const bool settable = set_write_queue_limit(s.ws, 4 << 20);
  std::mutex mutex;
  ossia::net::ws_connection_handle hdl;
  s.ws.set_open_handler([&](ossia::net::ws_connection_handle h) {
    std::lock_guard lock{mutex};
    hdl = h;
    s.opened++;
  });
  ws_client c{s.port};
  REQUIRE(c.connected());
  for(int i = 0; i < 2000 && s.opened == 0; i++)
    std::this_thread::sleep_for(1ms);
  REQUIRE(s.opened == 1);
  c.pause_reading(true);
  const std::string chunk(1 << 16, 'x');
  for(int i = 0; i < 1024 && s.closed == 0; i++)
  {
    std::lock_guard lock{mutex};
    s.ws.send_binary_message(hdl, chunk);
  }
  for(int i = 0; i < 3000 && s.closed == 0; i++)
    std::this_thread::sleep_for(1ms);
  std::printf("ws-queue-limit: server: limit settable %d; connection closed once past it: %d\n",
              int(settable), int(s.closed.load()));
  CHECK(settable);
  CHECK(s.closed == 1);
}

// A mirror stopped and connected again on the same object reads its server
// as the first time: its HTTP requests run.
TEST_CASE("Mirror: connect() after stop() reads the server again", "[mirror-reconnect]")
{
  asio_server s{"reconnect"};
  auto* sp = add_float(s.root(), "/a", 0.5f);
  s.start();
  auto proto = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
      "ws://127.0.0.1:" + std::to_string(s.ws), 0, "127.0.0.1");
  auto* mirror = proto.get();
  ossia::net::generic_device dev{std::move(proto), "reconnect"};
  REQUIRE(mirror->update(dev.get_root_node()));

  mirror->stop();
  mirror->connect();
  sp->set_value(0.75f);
  const bool updated = mirror->update(dev.get_root_node());
  auto* node = ossia::net::find_node(dev.get_root_node(), "/a");
  const float read = node && node->get_parameter()
                         ? ossia::convert<float>(node->get_parameter()->value())
                         : -1.f;
  std::printf("mirror-reconnect: update() after stop() and connect(): %d, /a read %g\n",
              int(updated), read);
  REQUIRE(updated);
  CHECK(read == 0.75f);
}

#include <ossia-c/ossia-c.h>

// Devices of the C API made and freed from several threads at once, as a
// host that connects its clients on threads of their own does: the table
// that holds them by name is shared. Under ThreadSanitizer.
TEST_CASE("C API: devices made and freed from several threads", "[c-devices-threads]")
{
  std::atomic<int> made{0};
  std::vector<std::thread> threads;
  for(int t = 0; t < 4; t++)
    threads.emplace_back([&, t] {
      for(int i = 0; i < 200; i++)
      {
        const std::string name = "c_thread_" + std::to_string(t) + "_" + std::to_string(i);
        auto dev = ossia_device_create(ossia_protocol_multiplex_create(), name.c_str());
        if(dev)
        {
          made++;
          ossia_device_get_root_node(dev);
          ossia_device_free(dev);
        }
      }
    });
  for(auto& t : threads)
    t.join();
  CHECK(made == 800);
}
