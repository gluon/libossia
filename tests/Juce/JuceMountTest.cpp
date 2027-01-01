// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// mount() on the tree of a host that has a libossia device of its own, whose
// server runs on another thread: the host takes a processor out of the tree,
// and destroys it, while clients write to its nodes and read them.
//
// - [mount-churn]: the message thread mounts, unmounts and destroys processors
//   without a pause. Clients that write: a crash with libossia 2.1.0+prism.27.
//   A client that reads: a guard, it passed there too. A read and
//   mount() are kept apart, as docs/host.md asks: a reader must not meet a node
//   whose attributes are being set. A read and unmount() are not.
// - [mount-wait]: the removal placed while a message is applied to a node of
//   the processor. The callbacks of the module use the processor: none may
//   still run once it is unmounted.
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/context.hpp>
#include <ossia/network/context_functions.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>
#include <ossia/protocols/oscquery/oscquery_server_asio.hpp>

#include "JuceTestCommon.hpp"

#include <catch2/catch_all.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <future>
#include <memory>
#include <thread>

using namespace ojt;

namespace
{
// A host: a device and its server, on a thread of their own
struct host
{
  ossia::net::network_context_ptr ctx = ossia::net::create_network_context();
  std::unique_ptr<ossia::net::generic_device> device;
  ossia::oscquery_asio::oscquery_server_protocol* server{};
  uint16_t ws{}, osc{};
  std::thread net;

  host()
  {
    auto multiplex = std::make_unique<ossia::net::multiplex_protocol>();
    auto& mp = *multiplex;
    device = std::make_unique<ossia::net::generic_device>(std::move(multiplex), "host");
    auto s = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
        ctx, 0, 0, false, "127.0.0.1");
    server = s.get();
    mp.expose_to(std::move(s));
    ws = uint16_t(server->get_ws_port());
    osc = uint16_t(server->get_osc_port());
    net = std::thread{[c = ctx] { c->run(); }};
  }
  ~host()
  {
    device.reset();
    ossia::net::stop_network_context(*ctx);
    net.join();
  }
  ossia::net::node_base& root() { return device->get_root_node(); }
};

// mount() waits for the read in progress, and none starts before it returns
struct turns
{
  std::atomic<bool> reading{false}, building{false};

  template <typename F>
  void read(F&& f)
  {
    reading = true;
    if(!building)
      f();
    reading = false;
    if(building)
      std::this_thread::yield();
  }
  template <typename F>
  auto build(F&& f)
  {
    building = true;
    while(reading)
      std::this_thread::yield();
    const auto r = f();
    building = false;
    return r;
  }
  // Until a read has begun, then a while, another one each time: the removal
  // that follows meets the read at one point or another of the tree
  void meet(int k) const
  {
    while(!reading)
      std::this_thread::yield();
    const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds{(k * 7) % 120};
    while(std::chrono::steady_clock::now() < end)
      ;
  }
};

// Processors under /bol of h, unmounted or destroyed while mounted, for a
// while, as client runs on another thread. apart: for a client that reads
int churn(host& h, const std::function<void()>& client, turns* apart = nullptr)
{
  auto& bol = ossia::net::create_node(h.root(), "/bol");
  std::atomic<bool> stop{false};
  std::atomic<int> calls{0};
  std::thread other{[&] {
    while(!stop)
    {
      client();
      calls++;
    }
  }};
  int mounted = 0;
  for(auto end = std::chrono::steady_clock::now() + 3s; std::chrono::steady_clock::now() < end;
      mounted++)
  {
    auto p = std::make_unique<nodes_processor>();
    const auto mount = [&] { return ossia::juce::mount(*p, bol); };
    if(!(apart ? apart->build(mount) : mount()))
      break;
    if(apart)
      apart->meet(mounted);
    else if(mounted % 4 == 0)
      run_for(2);
    if(mounted % 2)
      ossia::juce::unmount(*p);
    p.reset();
  }
  stop = true;
  other.join();
  std::printf("mount: %d processors mounted and taken out, %d calls of the client\n", mounted, calls.load());
  CHECK(mounted > 10);
  CHECK(calls > 10);
  CHECK(bol.children().empty());
  CHECK(http_get(h.ws, "/").status == 200);
  return mounted;
}
}

TEST_CASE("Mount: a processor leaves the tree of a host while a client writes over UDP", "[mount-churn][mount-udp]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  host h;
  juce::DatagramSocket s;
  const auto gain = osc_encode("/bol/gain", -3.f);
  const auto hardness = osc_encode("/bol/solid/hardness", 0.25f);
  const auto strike = osc_encode_floats("/bol/solid/strike", {0.1f, 0.2f, 0.3f});
  churn(h, [&] {
    for(auto* m : {&gain, &hardness, &strike})
      s.write("127.0.0.1", h.osc, m->data(), int(m->size()));
  });
}

TEST_CASE("Mount: a processor leaves the tree of a host while a client writes over WebSocket", "[mount-churn][mount-ws]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  host h;
  ws_client c;
  REQUIRE(c.connect(h.ws));
  churn(h, [&] {
    c.write("/bol/gain", -3.f);
    c.write("/bol/solid/hardness", 0.25f);
    c.write_floats("/bol/solid/strike", {0.1f, 0.2f, 0.3f});
    c.poll();
  });
}

TEST_CASE("Mount: a processor leaves the tree of a host while a client reads it", "[mount-churn][mount-http]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  host h;
  turns apart;
  std::atomic<int> read{0};
  churn(
      h,
      [&] {
    apart.read([&] {
      if(http_get(h.ws, "/bol", 5000).status == 200)
        read++;
    });
      },
      &apart);
  std::printf("mount: %d reads answered\n", read.load());
  CHECK(read > 10);
}

TEST_CASE("Mount: once a processor is unmounted, no message reaches it any more", "[mount-wait]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  host h;
  auto& bol = ossia::net::create_node(h.root(), "/bol");
  auto p = std::make_unique<nodes_processor>();
  REQUIRE(ossia::juce::mount(*p, bol));

  // Called before the callback of the module: the last one added comes first
  std::promise<void> entered, leave;
  std::atomic<bool> left{false};
  auto* gain = ossia::net::find_node(h.root(), "/bol/gain");
  REQUIRE(gain);
  gain->get_parameter()->add_callback([&](const ossia::value&) {
    entered.set_value();
    leave.get_future().wait();
    std::this_thread::sleep_for(50ms);
    left = true;
  });
  ws_client c;
  REQUIRE(c.connect(h.ws));
  c.write("/bol/gain", -3.f);
  REQUIRE(entered.get_future().wait_for(5s) == std::future_status::ready);

  // The message is being applied: the processor goes meanwhile
  std::thread later{[&] {
    std::this_thread::sleep_for(200ms);
    leave.set_value();
  }};
  bool waited{};
  SECTION("unmounted")
  {
    ossia::juce::unmount(*p);
    waited = left;
  }
  SECTION("destroyed while mounted")
  {
    p.reset();
    waited = left;
  }
  later.join();
  run_for(300);
  CHECK(waited);
  CHECK(bol.children().empty());
  p.reset();
  CHECK(http_get(h.ws, "/").status == 200);
}
