// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// Stopping the OSCQuery server of an ossia.device while a client is
// connected: oscquery_asio::oscquery_server_protocol under a multiplex,
// removed with stop_expose_to, as ossia-max does on "stop". Build with
// OSSIA_DNSSD=OFF to keep these tests off mDNS. Loopback.
#include "ReproCommon.hpp"

#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/zeroconf/zeroconf.hpp>

#include "include_catch.hpp"

#include <csignal>
#include <cstdlib>
#include <future>
#include <optional>
#include <stdexcept>

using namespace repro;

// Max polls the network context of a device from its scheduler and does not
// catch what the poll throws: an exception there ends Max. Here the context is
// polled the same way by a thread, which records the first exception.
TEST_CASE("Server stop: no exception out of the poll afterwards", "[stop-polled]")
{
  const bool mirror_client = GENERATE(false, true);
  auto ctx = ossia::net::create_network_context();
  ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), "stop_polled"};
  add_float(dev.get_root_node(), "/foo/bar", 0.f);
  auto& multiplex = static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol());
  const uint16_t ws = free_port(true);
  auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(ctx, free_port(false), ws, false);
  auto* exposed = server.get();
  multiplex.expose_to(std::move(server));

  std::atomic_bool stop{false};
  std::mutex error_mutex;
  std::string error;
  std::thread scheduler([&] {
    while(!stop)
    {
      try
      {
        ctx->context.restart();
        ctx->context.poll();
      }
      catch(const std::exception& e)
      {
        std::lock_guard lock{error_mutex};
        if(error.empty())
          error = e.what();
      }
      std::this_thread::sleep_for(10ms);
    }
  });

  // The client: a raw WebSocket connection, or an ossia mirror (built away
  // from the polling thread, as ossia.client does).
  std::optional<ws_client> raw;
  std::unique_ptr<ossia::net::generic_device> mirror;
  if(mirror_client)
  {
    std::thread connect([&] {
      try
      {
        mirror = std::make_unique<ossia::net::generic_device>(
            std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
                "ws://127.0.0.1:" + std::to_string(ws), free_port(false)),
            "mirror");
      }
      catch(...)
      {
      }
    });
    connect.join();
  }
  else
  {
    raw.emplace(ws);
  }
  const bool connected = mirror_client ? bool(mirror) : raw->connected();
  REQUIRE(connected);

  multiplex.stop_expose_to(*exposed);
  std::this_thread::sleep_for(2000ms);
  stop = true;
  scheduler.join();
  mirror.reset();
  raw.reset();

  std::lock_guard lock{error_mutex};
  std::printf("stop-polled: client %s; exception out of the poll after the stop: \"%s\"\n",
              mirror_client ? "ossia mirror" : "raw WebSocket", error.c_str());
  CHECK(error.empty());
}

// stop() alone, the server kept alive in the multiplex: the client's
// connection, closed by the stop or by the client leaving afterwards, must not
// call back into the stopped server. The stop runs on the polling thread, as
// in Max, where the scheduler both polls and stops.
TEST_CASE("Server stop: a stopped server kept alive, a client that leaves", "[stop-kept]")
{
  auto ctx = ossia::net::create_network_context();
  ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), "stop_kept"};
  add_float(dev.get_root_node(), "/foo/bar", 0.f);
  auto& multiplex = static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol());
  const uint16_t ws = free_port(true);
  auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(ctx, free_port(false), ws, false);
  auto* exposed = server.get();
  multiplex.expose_to(std::move(server));

  std::atomic_bool stop{false};
  std::mutex error_mutex;
  std::string error;
  std::thread scheduler([&] {
    while(!stop)
    {
      try
      {
        ctx->context.restart();
        ctx->context.poll();
      }
      catch(const std::exception& e)
      {
        std::lock_guard lock{error_mutex};
        if(error.empty())
          error = e.what();
      }
      std::this_thread::sleep_for(10ms);
    }
  });

  std::optional<ws_client> raw;
  raw.emplace(ws);
  REQUIRE(raw->connected());
  std::this_thread::sleep_for(300ms);

  boost::asio::post(ctx->context, [exposed] { exposed->stop(); });
  std::this_thread::sleep_for(500ms);
  raw.reset();
  std::this_thread::sleep_for(1000ms);
  stop = true;
  scheduler.join();

  std::lock_guard lock{error_mutex};
  std::printf("stop-kept: exception out of the poll after stop() and the client's leaving: \"%s\"\n",
              error.c_str());
  CHECK(error.empty());
}

// What ossia-max's scheduler calls: network_context::poll() logs what a
// handler throws instead of letting it out, and the context keeps going.
TEST_CASE("Network context: poll() keeps an exception in and the context going", "[context-poll]")
{
  auto ctx = ossia::net::create_network_context();
  int ran = 0;
  boost::asio::post(ctx->context, [] { throw std::runtime_error("thrown by a handler"); });
  boost::asio::post(ctx->context, [&] { ran++; });
  CHECK_NOTHROW(ctx->poll());
  CHECK_NOTHROW(ctx->poll());
  boost::asio::post(ctx->context, [&] { ran++; });
  CHECK_NOTHROW(ctx->poll());
  std::printf("context-poll: %d of 2 handlers ran after one threw\n", ran);
  CHECK(ran == 2);
}

// After a server is removed from a running network context, a server exposed
// again on that context, on the same ports or others, must answer HTTP.
TEST_CASE("Server stop: a server exposed again answers HTTP", "[reexpose]")
{
  const bool with_client = GENERATE(true, false);
  const bool same_ports = GENERATE(true, false);
  auto ctx = ossia::net::create_network_context();
  ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), "reexpose"};
  add_float(dev.get_root_node(), "/value", 0.f);
  auto& multiplex = static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol());
  const uint16_t osc = free_port(false), ws = free_port(true), ws2 = free_port(true);
  auto first = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(ctx, osc, ws, false);
  auto* exposed = first.get();
  multiplex.expose_to(std::move(first));
  std::thread net([&] { ctx->run(); });
  std::this_thread::sleep_for(200ms);
  const int before = http_get(ws, "/", 3000).status;

  std::optional<ws_client> client;
  if(with_client)
    client.emplace(ws);
  const bool connected = with_client ? client->connected() : true;

  multiplex.stop_expose_to(*exposed);
  std::this_thread::sleep_for(1000ms);
  std::string error;
  try
  {
    multiplex.expose_to(std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
        ctx, same_ports ? osc : free_port(false), same_ports ? ws : ws2, false));
  }
  catch(const std::exception& e)
  {
    error = e.what();
  }
  std::this_thread::sleep_for(500ms);
  const int after = http_get(same_ports ? ws : ws2, "/", 3000).status;
  std::printf("reexpose: client %d, same ports %d: HTTP before %d, after exposing again %d%s%s\n",
              int(with_client), int(same_ports), before, after, error.empty() ? "" : ", expose_to threw ",
              error.c_str());
  client.reset();
  ossia::net::stop_network_context(*ctx);
  net.join();

  CHECK(before == 200);
  CHECK(connected);
  CHECK(error.empty());
  CHECK(after == 200);
}

// The WebSocket port of a server is held by another program. The server
// cannot listen: its device is not made, and nothing is announced under its
// name. Before, the failure was silent: the device was announced over mDNS at
// a port where the other program answered.
TEST_CASE("Server: a WebSocket port already taken is an error, and nothing is announced", "[listen-taken]")
{
  const bool use_asio = GENERATE(false, true);
  // The other program: it listens on every interface
  const int taken = int(::socket(AF_INET, SOCK_STREAM, 0));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  REQUIRE(::bind(taken, (sockaddr*)&addr, sizeof(addr)) == 0);
  REQUIRE(::listen(taken, 8) == 0);
  socklen_t len = sizeof(addr);
  ::getsockname(taken, (sockaddr*)&addr, &len);
  const uint16_t port = ntohs(addr.sin_port);

  const std::string name
      = std::string(use_asio ? "taken_asio_" : "taken_api_") + std::to_string(::getpid());
  bool made = false, announced = false;
  std::string error;
  auto browse = [&] {
    for(auto& d : ossia::net::list_oscquery_devices(std::chrono::milliseconds{1500}))
      if(d.name == name)
        announced = true;
  };
  try
  {
    if(use_asio)
    {
      auto ctx = ossia::net::create_network_context();
      ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), name};
      static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol())
          .expose_to(std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
              ctx, free_port(false), port, false));
      made = true;
      browse();
    }
    else
    {
      ossia::net::generic_device dev{
          std::make_unique<ossia::oscquery::oscquery_server_protocol>(free_port(false), port),
          name};
      made = true;
      browse();
    }
  }
  catch(const std::exception& e)
  {
    error = e.what();
  }
  if(!made)
    browse();
  close_socket(taken);
  std::printf("listen-taken: %s: port %d held by another socket: device made %d (%s), announced as %s: %d\n",
              use_asio ? "asio server" : "C API server", int(port), int(made), error.c_str(),
              name.c_str(), int(announced));
  CHECK(!made);
  CHECK(!announced);
}

// A server given another device no longer follows the one it left: a
// parameter made there is not told to its clients.
TEST_CASE("Server: a server given another device leaves the first one", "[set-device-again]")
{
  auto ctx = ossia::net::create_network_context();
  const uint16_t ws = free_port(true);
  // The second device first: it outlives the server, which the first one owns
  const std::string pid = std::to_string(::getpid());
  ossia::net::generic_device second{
      std::make_unique<ossia::net::multiplex_protocol>(), "second_" + pid};
  ossia::net::generic_device first{
      std::make_unique<ossia::net::multiplex_protocol>(), "first_" + pid};
  // On every interface, the way that did not throw when asked to listen twice
  auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol_base>(
      ctx,
      std::vector<ossia::net::osc_server_configuration>{
          ossia::net::udp_server_configuration{{{"0.0.0.0"}, free_port(false)}}},
      ws, false);
  auto* exposed = server.get();
  static_cast<ossia::net::multiplex_protocol&>(first.get_protocol()).expose_to(std::move(server));
  std::thread net([&] { ctx->run(); });
  exposed->set_device(second);
  std::this_thread::sleep_for(100ms);

  ws_client c{ws};
  REQUIRE(c.connected());
  std::this_thread::sleep_for(100ms);
  add_float(first.get_root_node(), "/on_first", 1.f);
  std::this_thread::sleep_for(300ms);
  const auto of_first = c.take();
  add_float(second.get_root_node(), "/on_second", 2.f);
  std::this_thread::sleep_for(300ms);
  const auto of_second = c.take();
  std::printf("set-device-again: %zu message(s) for a parameter of the device left, %zu for one of the device held\n",
              of_first.size(), of_second.size());
  CHECK(of_first.empty());
  CHECK(ws_client::count_text(of_second, "/on_second") > 0);

  static_cast<ossia::net::multiplex_protocol&>(first.get_protocol()).stop_expose_to(*exposed);
  ossia::net::stop_network_context(*ctx);
  net.join();
}

// A client sends LISTEN and IGNORE without pause while its server is stopped
// from another thread, as a host that runs the network context on a thread of
// its own does. The client the server finds for a LISTEN must not be freed
// before the LISTEN is applied. Under AddressSanitizer nothing was found over
// 1600 rounds; under a debugger on Windows, 1 run in 100 read a client freed
// by stop() in start_listen. [stop-listen-held] holds that window open.
TEST_CASE("Server stop: while a client sends LISTEN", "[stop-listen]")
{
  // The clients write to a server that closes on them. Windows has no SIGPIPE
#if defined(SIGPIPE)
  ::signal(SIGPIPE, SIG_IGN);
#endif
  int connected = 0;
  // OSSIA_TEST_ROUNDS: more rounds, to look for a race that is seldom lost
  const char* asked = std::getenv("OSSIA_TEST_ROUNDS");
  const int rounds = asked ? std::atoi(asked) : 150;
  for(int round = 0; round < rounds; round++)
  {
    auto ctx = ossia::net::create_network_context();
    ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), "stop_listen"};
    for(int i = 0; i < 8; i++)
      add_float(dev.get_root_node(), "/p" + std::to_string(i), 0.f);
    auto& multiplex = static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol());
    const uint16_t ws = free_port(true);
    auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
        ctx, free_port(false), ws, false, "127.0.0.1");
    auto* exposed = server.get();
    multiplex.expose_to(std::move(server));
    std::thread net([&] { ctx->run(); });

    std::atomic_bool stop{false};
    std::vector<std::thread> clients;
    std::atomic<int> up{0};
    for(int k = 0; k < 3; k++)
      clients.emplace_back([&, k] {
        ws_client c{ws};
        if(!c.connected())
          return;
        up++;
        for(int i = 0; !stop && c.connected(); i++)
        {
          const std::string path = "/p" + std::to_string((i + k) % 8);
          c.command("LISTEN", path);
          // The server takes TRUE and FALSE, upper case
          c.send_text(path + "?LISTEN=TRUE");
          c.command("IGNORE", path);
        }
      });
    for(int i = 0; i < 400 && up < 3; i++)
      std::this_thread::sleep_for(1ms);
    connected += up;
    std::this_thread::sleep_for(std::chrono::microseconds(500 + 37 * (round % 40)));
    multiplex.stop_expose_to(*exposed);
    stop = true;
    for(auto& t : clients)
      t.join();
    ossia::net::stop_network_context(*ctx);
    net.join();
  }
  std::printf("stop-listen: %d clients connected over %d rounds\n", connected, rounds);
  CHECK(connected > rounds);
}

namespace
{
// A node whose parameter, once armed, is read on the network thread between
// the lookup of the client of a LISTEN and its use. It holds the LISTEN there
// until the server has freed its clients, or for 500 ms. If they were freed,
// it throws: the LISTEN stops before it uses the freed client.
struct gate_node final : ossia::net::generic_node_base
{
  using generic_node_base::generic_node_base;
  ~gate_node() override { about_to_be_deleted(*this); }

  ossia::net::parameter_base* get_parameter() const override
  {
    if(!armed.exchange(false))
      return nullptr;
    entered = true;
    const auto until = std::chrono::steady_clock::now() + 500ms;
    while(clients->load() > 0 && std::chrono::steady_clock::now() < until)
      std::this_thread::sleep_for(1ms);
    if(clients->load() == 0)
    {
      freed = true;
      throw std::runtime_error("the client of this LISTEN is freed");
    }
    return nullptr;
  }
  ossia::net::parameter_base* create_parameter(ossia::val_type) override { return nullptr; }
  bool remove_parameter() override { return false; }
  std::unique_ptr<ossia::net::node_base> make_child(const std::string&) override { return {}; }
  void removing_child(ossia::net::node_base&) override { }

  // The count of the clients of the server, which stop() sets to 0 once it
  // has freed them
  const std::atomic_int* clients{};
  mutable std::atomic_bool armed{false};
  mutable std::atomic_bool entered{false};
  mutable std::atomic_bool freed{false};
};

struct counted_server : ossia::oscquery_asio::oscquery_server_protocol
{
  using oscquery_server_protocol::oscquery_server_protocol;
  const std::atomic_int& client_count() const noexcept { return m_clientCount; }
};
}

// The window of [stop-listen], held open: a LISTEN, by the LISTEN command or
// by ?LISTEN=TRUE, has found its client when the server is stopped from
// another thread. stop() must not free that client before the LISTEN is
// applied. IGNORE has no such point between the lookup of its client and its
// use: [stop-listen] alone watches it.
TEST_CASE("Server stop: a client found for a LISTEN outlives it", "[stop-listen-held]")
{
  const bool command = GENERATE(true, false);
  INFO((command ? "the LISTEN command" : "?LISTEN=TRUE"));
  auto ctx = ossia::net::create_network_context();
  ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), "stop_listen_held"};
  auto& root = dev.get_root_node();
  auto* gate = static_cast<gate_node*>(root.add_child(std::make_unique<gate_node>("gate", dev, root)));
  REQUIRE(gate);
  auto& multiplex = static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol());
  const uint16_t ws = free_port(true);
  auto server = std::make_unique<counted_server>(ctx, free_port(false), ws, false, "127.0.0.1");
  auto* exposed = server.get();
  gate->clients = &exposed->client_count();
  multiplex.expose_to(std::move(server));
  std::thread net([&] { ctx->run(); });

  bool connected = false;
  bool entered = false;
  {
    ws_client c{ws};
    connected = c.connected();
    for(int i = 0; connected && i < 2000 && gate->clients->load() < 1; i++)
      std::this_thread::sleep_for(1ms);
    if(connected && gate->clients->load() == 1)
    {
      gate->armed = true;
      if(command)
        c.command("LISTEN", "/gate");
      else
        c.send_text("/gate?LISTEN=TRUE");
      for(int i = 0; i < 2000 && !gate->entered; i++)
        std::this_thread::sleep_for(1ms);
      entered = gate->entered;
    }
    // Nothing reads the count of a server destroyed
    gate->armed = false;
    // Stopped while the LISTEN waits at the gate
    multiplex.stop_expose_to(*exposed);
  }
  ossia::net::stop_network_context(*ctx);
  net.join();

  REQUIRE(connected);
  REQUIRE(entered);
  CHECK_FALSE(gate->freed);
}

// OSC datagrams arrive without pause while the server is removed from
// another thread, as a host that runs the network context on a thread of its
// own does. A datagram being handled must not outlive the server it is handed
// to. Under AddressSanitizer.
TEST_CASE("Server stop: while datagrams arrive", "[stop-udp]")
{
  const bool echo = GENERATE(false, true);
  std::atomic_bool flood{true};
  std::atomic<int> target{0};
  std::thread sender([&] {
    int fd = int(::socket(AF_INET, SOCK_DGRAM, 0));
    const std::string m = osc_float("/p", 0.5f);
    while(flood)
    {
      sockaddr_in a{};
      a.sin_family = AF_INET;
      a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      a.sin_port = htons(uint16_t(target.load()));
      if(a.sin_port)
        ::sendto(fd, m.data(), m.size(), 0, (sockaddr*)&a, sizeof(a));
    }
    close_socket(fd);
  });
  const int rounds = 150;
  for(int round = 0; round < rounds; round++)
  {
    auto ctx = ossia::net::create_network_context();
    ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), "stop_udp"};
    dev.set_echo(echo);
    add_float(dev.get_root_node(), "/p", 0.f);
    auto& multiplex = static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol());
    const uint16_t osc = free_port(false);
    auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
        ctx, osc, free_port(true), false, "127.0.0.1");
    auto* exposed = server.get();
    multiplex.expose_to(std::move(server));
    std::thread net([&] { ctx->run(); });
    target = osc;
    std::this_thread::sleep_for(std::chrono::microseconds(1500 + 53 * (round % 40)));
    multiplex.stop_expose_to(*exposed);
    target = 0;
    ossia::net::stop_network_context(*ctx);
    net.join();
  }
  flood = false;
  sender.join();
  SUCCEED();
}

namespace
{
// Either server with a tree whose JSON is larger than what the system keeps
// for a client that does not read
struct large_server
{
  std::unique_ptr<api_server> api;
  std::unique_ptr<asio_server> asio;
  large_server(bool use_asio, int leaves)
  {
    auto build = [&](ossia::net::node_base& root) {
      for(int i = 0; i < leaves; i++)
        add_float(
            root, "/a_group_with_a_long_name_" + std::to_string(i / 100) + "/a_parameter_" + std::to_string(i),
            float(i));
    };
    if(use_asio)
    {
      asio = std::make_unique<asio_server>("large");
      build(asio->root());
      asio->start();
    }
    else
    {
      api = std::make_unique<api_server>("large");
      build(api->root());
    }
  }
  uint16_t ws() const { return api ? api->ws : asio->ws; }
  const char* name() const { return api ? "C API server" : "asio server"; }
};
template <typename F>
bool within(std::chrono::milliseconds limit, F&& f)
{
  auto done = std::make_shared<std::promise<void>>();
  auto fut = done->get_future();
  std::thread([f = std::forward<F>(f), done]() mutable {
    f();
    done->set_value();
  }).detach();
  return fut.wait_for(limit) == std::future_status::ready;
}
}

// A client asks for a large tree over HTTP and does not read the answer. The
// server goes on serving the others, and stops when asked: the answer is not
// written on the thread of the context while everything waits.
TEST_CASE("Server: a client that does not read its tree holds nobody", "[slow-http-reader]")
{
  const bool use_asio = GENERATE(false, true);
  auto s = std::make_shared<large_server>(use_asio, 40000);
  const uint16_t ws = s->ws();
  const char* name = s->name();
  const int slow = connect_loopback(ws, 3000);
  REQUIRE(slow >= 0);
  send_all(slow, "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
  std::this_thread::sleep_for(500ms);

  const auto t0 = std::chrono::steady_clock::now();
  const auto info = http_get(ws, "/?HOST_INFO", 2000);
  bool listens = false;
  {
    ws_client other{ws};
    listens = other.connected();
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  const bool stopped = within(3000ms, [s]() mutable { s.reset(); });
  std::printf("slow-http-reader: %s: while a client does not read the tree: HOST_INFO -> %d, another client connects %d (%lld ms); the server stops within 3 s: %d\n",
              name, info.status, int(listens), (long long)ms, int(stopped));
  CHECK(info.status == 200);
  CHECK(listens);
  CHECK(stopped);
  // Lets a server still writing end, so that the process can
  close_socket(slow);
  if(!stopped)
    std::this_thread::sleep_for(2s);
}

// A connection that sends nothing, as a port scan or `nc` leaves one: the
// server stops when asked all the same. It did before as well: kept so that
// it stays so.
TEST_CASE("Server: a connection that sends nothing does not keep the server from stopping", "[mute-connection]")
{
  const bool use_asio = GENERATE(false, true);
  auto s = std::make_shared<large_server>(use_asio, 1);
  const char* name = s->name();
  const int mute = connect_loopback(s->ws(), 3000);
  REQUIRE(mute >= 0);
  std::this_thread::sleep_for(300ms);
  const bool stopped = within(2000ms, [s]() mutable { s.reset(); });
  std::printf("mute-connection: %s: stops within 2 s with a connection that sent nothing: %d\n",
              name, int(stopped));
  CHECK(stopped);
  close_socket(mute);
  if(!stopped)
    std::this_thread::sleep_for(2s);
}

namespace
{
bool announced(const std::string& name, int ms = 2000)
{
  for(auto& d : ossia::net::list_oscquery_devices(std::chrono::milliseconds{ms}))
    if(d.name == name)
      return true;
  return false;
}
}

// A device renamed while it is exposed is announced under its new name, and
// no longer under the old one. Its address has not changed: no PATH_RENAMED.
TEST_CASE("Server: a device renamed is announced under its new name", "[device-renamed]")
{
  const bool use_asio = GENERATE(false, true);
  const std::string pid = std::to_string(::getpid()) + (use_asio ? "_asio" : "_api");
  const std::string before = "renamed_before_" + pid, after = "renamed_after_" + pid;
  auto ctx = ossia::net::create_network_context();
  const uint16_t ws = free_port(true);
  std::unique_ptr<ossia::net::generic_device> dev;
  std::thread net;
  // On every way out, a REQUIRE that fails included: the device goes, then the
  // thread of the context stops and is joined. A std::thread left joinable
  // ends the process (std::terminate).
  struct release
  {
    std::unique_ptr<ossia::net::generic_device>& dev;
    std::thread& net;
    ossia::net::network_context_ptr& ctx;
    ~release()
    {
      dev.reset();
      if(net.joinable())
      {
        ossia::net::stop_network_context(*ctx);
        net.join();
      }
    }
  } released{dev, net, ctx};
  if(use_asio)
  {
    dev = std::make_unique<ossia::net::generic_device>(
        std::make_unique<ossia::net::multiplex_protocol>(), before);
    static_cast<ossia::net::multiplex_protocol&>(dev->get_protocol())
        .expose_to(std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
            ctx, free_port(false), ws, false));
    net = std::thread([&] { ctx->run(); });
  }
  else
  {
    dev = std::make_unique<ossia::net::generic_device>(
        std::make_unique<ossia::oscquery::oscquery_server_protocol>(free_port(false), ws), before);
  }
  add_float(dev->get_root_node(), "/f", 0.f);
  REQUIRE(announced(before, 3000));
  ws_client c{ws};
  REQUIRE(c.connected());
  std::this_thread::sleep_for(200ms);
  c.take();

  dev->set_name(after);
  std::this_thread::sleep_for(500ms);
  const bool new_name = announced(after, 3000);
  const bool old_name = announced(before, 1500);
  const int renamed = ws_client::count_text(c.take(), "PATH_RENAMED");
  std::printf("device-renamed: %s: announced as %s: %d, still as %s: %d; PATH_RENAMED sent: %d\n",
              use_asio ? "asio server" : "C API server", after.c_str(), int(new_name),
              before.c_str(), int(old_name), renamed);
  CHECK(new_name);
  CHECK(!old_name);
  CHECK(renamed == 0);
  dev.reset();
  if(use_asio)
  {
    ossia::net::stop_network_context(*ctx);
    net.join();
  }
}

// The server of the C API, stopped and kept, is no longer announced, as the
// asio one.
TEST_CASE("Server: the C API server stopped is no longer announced", "[zeroconf-stop]")
{
  const std::string name = "stopped_api_" + std::to_string(::getpid());
  ossia::net::generic_device dev{
      std::make_unique<ossia::oscquery::oscquery_server_protocol>(
          free_port(false), free_port(true)),
      name};
  REQUIRE(announced(name, 3000));
  dev.get_protocol().stop();
  std::this_thread::sleep_for(500ms);
  const bool still = announced(name, 1500);
  std::printf("zeroconf-stop: C API server stopped and kept: still announced %d\n", int(still));
  CHECK(!still);
}
