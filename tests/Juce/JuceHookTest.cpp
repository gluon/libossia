// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// A host with a hub (prism-host): graph_server with a hook. Every write of a
// client goes to the hook, on the message thread, one call per write, never
// merged, in the order of arrival; accepted, it goes to the other clients;
// refused, its node takes back its value. The host writes the tree by set().
// Without a hook, nothing of this applies: [graph], [graph-burst].
#include "JuceTestCommon.hpp"

#include <catch2/catch_all.hpp>

#include <atomic>
#include <cmath>
#include <thread>

using namespace ojt;
using ossia::juce::access;
using ossia::juce::publisher;

namespace
{
// A hub: records each call of its hook, and judges it
struct hub
{
  struct call
  {
    std::string address;
    ossia::juce::value v;
    bool on_message_thread{};
  };
  std::vector<call> calls;
  std::function<std::optional<std::string>(const call&)> judge
      = [](const call&) -> std::optional<std::string> { return std::nullopt; };

  ossia::juce::write_hook hook()
  {
    return [this](std::string_view address, const ossia::juce::value& v) -> std::optional<std::string> {
      calls.push_back({std::string{address}, v, juce::MessageManager::existsAndIsCurrentThread()});
      return judge(calls.back());
    };
  }
};

float float_of(const ossia::juce::value& v)
{
  return std::holds_alternative<float>(v) ? std::get<float>(v) : NAN;
}

bool near(float a, float b)
{
  return std::abs(a - b) < 1e-3f;
}

float as_float(const ossia::value& v)
{
  return ossia::convert<float>(v);
}

rapidjson::Document tree_of(uint16_t port)
{
  auto r = http_get(port, "/");
  rapidjson::Document d;
  d.Parse(r.body.c_str());
  return d;
}

// The VALUE of a node in the tree a client reads: NaN when absent
float tree_float(uint16_t port, const std::string& path)
{
  auto d = tree_of(port);
  auto* n = node_at(d, path);
  auto* v = n ? value_of(*n) : nullptr;
  return v && v->IsNumber() ? v->GetFloat() : NAN;
}

std::string tree_string(uint16_t port, const std::string& path)
{
  auto d = tree_of(port);
  auto* n = node_at(d, path);
  auto* v = n ? value_of(*n) : nullptr;
  return v && v->IsString() ? std::string{v->GetString()} : std::string{"<no string>"};
}

void idle(std::vector<ws_client*> clients, int ms)
{
  run_until(clients, [] { return false; }, ms);
}
}

TEST_CASE("Hook: every write of a client goes to the hook, in order, never merged", "[hook]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  hub h;
  ossia::juce::graph_server server;
  nodes_processor bol, verre;
  REQUIRE(server.add(bol, "bol", h.hook()) == "/bol");
  REQUIRE(server.add(verre, "verre", h.hook()) == "/verre");
  server.start();
  ws_client c;
  REQUIRE(c.connect(server.ws_port()));

  c.write("/bol/gain", -6.f);
  c.write("/verre/gain", -3.f);
  c.write_floats("/bol/solid/strike", {0.1f, 0.2f, 0.3f});
  c.write("/verre/solid/hardness", 0.25f);
  c.write("/bol/gain", -5.f);
  c.write("/bol/gain", -4.f);
  // The network thread receives them while the message loop does not run:
  // they wait, none is merged
  std::this_thread::sleep_for(std::chrono::milliseconds{300});
  CHECK(h.calls.empty());
  REQUIRE(run_until({&c}, [&] { return h.calls.size() >= 6; }));
  idle({&c}, 200);
  REQUIRE(h.calls.size() == 6);

  const std::vector<std::string> order{"/bol/gain",   "/verre/gain",           "/bol/solid/strike",
                                       "/verre/solid/hardness", "/bol/gain", "/bol/gain"};
  for(std::size_t i = 0; i < order.size(); i++)
  {
    INFO(i);
    CHECK(h.calls[i].address == order[i]);
    CHECK(h.calls[i].on_message_thread);
  }
  CHECK(near(float_of(h.calls[0].v), -6.f));
  CHECK(near(float_of(h.calls[1].v), -3.f));
  CHECK(h.calls[2].v == ossia::juce::value{std::vector<float>{0.1f, 0.2f, 0.3f}});
  CHECK(near(float_of(h.calls[3].v), 0.25f));
  CHECK(near(float_of(h.calls[4].v), -5.f));
  CHECK(near(float_of(h.calls[5].v), -4.f));

  // Nothing reached the plugins: the hub does it, by its own means
  CHECK(std::abs(bol.gain->get()) < 1e-6f);
  CHECK(std::abs(verre.gain->get()) < 1e-6f);
  CHECK(verre.writes_copy().empty());
  juce::AudioBuffer<float> buffer{2, 64};
  juce::MidiBuffer midi;
  bol.processBlock(buffer, midi);
  CHECK(bol.strikes.empty());

  // Accepted: the tree holds the last value written
  CHECK(near(tree_float(server.ws_port(), "/bol/gain"), -4.f));
  // The nodes of the module are still published
  CHECK(tree_string(server.ws_port(), "/bol/ossia-juce/publisher") == "host");
  CHECK(bol.oscquery.who_publishes() == publisher::host);
}

TEST_CASE("Hook: an accepted write goes to the other clients; set() goes to all", "[hook-r1]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  hub h;
  ossia::juce::graph_server server;
  nodes_processor bol;
  REQUIRE(server.add(bol, "bol", h.hook()) == "/bol");
  server.add_value("/host/audio", std::string{"start"}, access::read_write, h.hook(),
                   {.min = {}, .max = {}, .values = {"start", "stop"}, .description = "Audio"});
  server.start();
  ws_client a, b;
  REQUIRE(a.connect(server.ws_port()));
  REQUIRE(b.connect(server.ws_port()));
  for(auto* c : {&a, &b})
  {
    c->listen("/bol/gain");
    c->listen("/host/audio");
  }
  idle({&a, &b}, 100);

  // R1: to the other client, never back to its writer
  a.write("/bol/gain", -6.f);
  REQUIRE(run_until({&a, &b}, [&] {
    auto v = b.last_for("/bol/gain");
    return v && near(as_float(*v), -6.f);
  }));
  idle({&a, &b}, 300);
  CHECK(a.messages_for("/bol/gain").empty());
  CHECK(b.messages_for("/bol/gain").size() == 1);
  CHECK(h.calls.size() == 1);
  CHECK(near(tree_float(server.ws_port(), "/bol/gain"), -6.f));

  // set(): to every client, the writer included
  CHECK(server.set("/bol/gain", -12.f));
  REQUIRE(run_until({&a, &b}, [&] {
    auto x = a.last_for("/bol/gain");
    auto y = b.last_for("/bol/gain");
    return x && y && near(as_float(*x), -12.f) && near(as_float(*y), -12.f);
  }));
  CHECK(near(tree_float(server.ws_port(), "/bol/gain"), -12.f));

  // A write received before a set() and judged after it: its writer got the
  // value of set() meanwhile, so the write accepted goes to all, its writer
  // too, and every client ends at the value the host holds
  a.write("/bol/gain", -3.f);
  std::this_thread::sleep_for(std::chrono::milliseconds{300}); // received, not judged
  CHECK(server.set("/bol/gain", -9.f));
  REQUIRE(run_until({&a, &b}, [&] { return h.calls.size() == 2; }));
  idle({&a, &b}, 300);
  for(auto* c : {&a, &b})
  {
    auto v = c->last_for("/bol/gain");
    REQUIRE(v);
    CHECK(near(as_float(*v), -3.f));
  }
  CHECK(near(tree_float(server.ws_port(), "/bol/gain"), -3.f));

  // A node of the host: the same
  a.write("/host/audio", "stop");
  REQUIRE(run_until({&a, &b}, [&] {
    auto v = b.last_for("/host/audio");
    return v && ossia::convert<std::string>(*v) == "stop";
  }));
  REQUIRE(h.calls.size() == 3);
  CHECK(h.calls[2].address == "/host/audio");
  CHECK(h.calls[2].v == ossia::juce::value{std::string{"stop"}});
  CHECK(a.messages_for("/host/audio").empty());
  CHECK(server.set("/host/audio", std::string{"start"}));
  REQUIRE(run_until({&a, &b}, [&] {
    auto x = a.last_for("/host/audio");
    auto y = b.last_for("/host/audio");
    return x && y && ossia::convert<std::string>(*x) == "start"
           && ossia::convert<std::string>(*y) == "start";
  }));

  // What set() does not write
  CHECK_FALSE(server.set("/nowhere", 1.f));
  CHECK_FALSE(server.set("/bol/ossia-juce/instance", std::string{"x"}));
  CHECK_FALSE(server.set("/bol/solid/strike", std::vector<float>{1.f, 2.f, 3.f}));
  CHECK_FALSE(server.set("/bol/gain", ossia::juce::value{}));
}

TEST_CASE("Hook: a refused write is seen by no other client, and its node goes back", "[hook-refuse]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  hub h;
  h.judge = [](const hub::call& c) -> std::optional<std::string> {
    if(c.address == "/bol/gain" && float_of(c.v) > 0.f)
      return "above 0 dB";
    if(c.address == "/bol/solid/strike")
      return "no strike now";
    return std::nullopt;
  };
  ossia::juce::graph_server server;
  nodes_processor bol;
  REQUIRE(server.add(bol, "bol", h.hook()) == "/bol");
  server.start();
  ws_client a, b;
  REQUIRE(a.connect(server.ws_port()));
  REQUIRE(b.connect(server.ws_port()));
  a.listen("/bol/gain");
  b.listen("/bol/gain");
  idle({&a, &b}, 100);

  a.write("/bol/gain", -6.f);
  REQUIRE(run_until({&a, &b}, [&] {
    auto v = b.last_for("/bol/gain");
    return v && near(as_float(*v), -6.f);
  }));

  // Refused: its writer gets the value back, the other client never sees 6
  a.write("/bol/gain", 6.f);
  REQUIRE(run_until({&a, &b}, [&] {
    auto v = a.last_for("/bol/gain");
    return v && near(as_float(*v), -6.f);
  }));
  idle({&a, &b}, 300);
  for(auto& m : b.messages_for("/bol/gain"))
    CHECK_FALSE(near(as_float(m.value), 6.f));
  CHECK(near(tree_float(server.ws_port(), "/bol/gain"), -6.f));
  CHECK(std::abs(bol.gain->get()) < 1e-6f);
  REQUIRE(h.calls.size() == 2);

  // A trigger refused: nothing to give back, nothing delivered
  a.write_floats("/bol/solid/strike", {0.1f, 0.2f, 0.3f});
  REQUIRE(run_until({&a, &b}, [&] { return h.calls.size() == 3; }));
  juce::AudioBuffer<float> buffer{2, 64};
  juce::MidiBuffer midi;
  bol.processBlock(buffer, midi);
  CHECK(bol.strikes.empty());
  CHECK(h.calls[2].address == "/bol/solid/strike");

  // The hub keeps another value than the one written, and sets it from its
  // hook: that value stands, for every client, its writer included (R2)
  h.judge = [&server](const hub::call& c) -> std::optional<std::string> {
    if(c.address == "/bol/gain" && float_of(c.v) < -40.f)
      server.set("/bol/gain", -40.f);
    return std::nullopt;
  };
  a.write("/bol/gain", -50.f);
  REQUIRE(run_until({&a, &b}, [&] { return h.calls.size() == 4; }));
  idle({&a, &b}, 300);
  for(auto* c : {&a, &b})
  {
    auto v = c->last_for("/bol/gain");
    REQUIRE(v);
    CHECK(near(as_float(*v), -40.f));
  }
  CHECK(near(tree_float(server.ws_port(), "/bol/gain"), -40.f));
}

TEST_CASE("Hook: the module no longer reads the plugin; the host writes the tree", "[hook-readback]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  hub h;
  ossia::juce::graph_server server;
  nodes_processor bol;
  REQUIRE(server.add(bol, "bol", h.hook()) == "/bol");
  server.start();
  const auto port = server.ws_port();
  ws_client c;
  REQUIRE(c.connect(port));
  for(auto* path : {"/bol/gain", "/bol/solid/hardness", "/bol/label"})
    c.listen(path);
  idle({&c}, 100);

  // The plugin changes a parameter and its nodes: nothing leaves
  host_set(*bol.gain, bol.gain->convertTo0to1(-12.f));
  bol.hardness.set(0.9f);
  bol.label.set(std::string{"moved"});
  idle({&c}, 400);
  CHECK(c.messages_for("/bol/gain").empty());
  CHECK(c.messages_for("/bol/solid/hardness").empty());
  CHECK(c.messages_for("/bol/label").empty());
  CHECK(near(tree_float(port, "/bol/gain"), 0.f));

  // set() does, a read-only node of the plugin included
  CHECK(server.set("/bol/label", std::string{"set by the host"}));
  REQUIRE(run_until({&c}, [&] {
    auto v = c.last_for("/bol/label");
    return v && ossia::convert<std::string>(*v) == "set by the host";
  }));
  CHECK(tree_string(port, "/bol/ossia-juce/publisher") == "host");

  // Mounted again without a hook: the values of the plugin, as before
  server.remove(bol);
  REQUIRE(server.add(bol, "bol") == "/bol");
  CHECK(run_until([&] { return near(tree_float(port, "/bol/gain"), -12.f); }));
  CHECK(tree_string(port, "/bol/label") == "moved");
}

TEST_CASE("Hook: the plugin's own server does not run while a host with a hook publishes it", "[hook]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  hub h;
  ossia::juce::options o;
  o.publish_mode = ossia::juce::publish::yes;
  nodes_processor p{o};
  p.oscquery.start();
  REQUIRE(p.oscquery.running());

  ossia::juce::graph_server server;
  REQUIRE(server.add(p, "p", h.hook()) == "/p");
  CHECK_FALSE(p.oscquery.running());
  CHECK(p.oscquery.who_publishes() == publisher::host);
  p.oscquery.start();
  CHECK_FALSE(p.oscquery.running());

  // Removed: publish::yes again
  server.remove(p);
  p.oscquery.start();
  CHECK(p.oscquery.running());
  CHECK(p.oscquery.who_publishes() == publisher::plugin);
}

TEST_CASE("Hook: writes beyond the queue are dropped, counted, and their node goes back", "[hook-queue]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  hub h;
  ossia::juce::options o;
  o.write_queue = 4;
  ossia::juce::graph_server server{o};
  nodes_processor bol;
  REQUIRE(server.add(bol, "bol", h.hook()) == "/bol");
  server.start();
  ws_client c;
  REQUIRE(c.connect(server.ws_port()));
  for(int i = 1; i <= 10; i++)
    c.write("/bol/gain", -float(i));
  // The queue is full: dropped too, on a node with no write waiting
  c.write("/bol/solid/hardness", 0.75f);
  c.write("/bol/solid/hardness", 0.25f);
  std::this_thread::sleep_for(std::chrono::milliseconds{300});
  REQUIRE(run_until({&c}, [&] { return h.calls.size() >= 4 && server.dropped_writes() >= 8; }));
  idle({&c}, 200);
  CHECK(server.dropped_writes() == 8);
  REQUIRE(h.calls.size() == 4);
  for(int i = 0; i < 4; i++)
    CHECK(near(float_of(h.calls[std::size_t(i)].v), -float(i + 1)));
  // The node held -10, written last and dropped: it goes back to -4
  CHECK(near(tree_float(server.ws_port(), "/bol/gain"), -4.f));
  // No accepted write sets it again: the node goes back to the value it had
  CHECK(near(tree_float(server.ws_port(), "/bol/solid/hardness"), 0.5f));
}

TEST_CASE("Hook: clients write while hooked processors come and go, and set() runs on another thread", "[hook-churn]")
{
  // Under TSan: the queue of the hooks, set() from a thread of its own, and
  // the tree changed on the network thread, all at once
  juce::ScopedJuceInitialiser_GUI juce;
  int calls = 0;
  auto hook = [&calls](std::string_view, const ossia::juce::value&) -> std::optional<std::string> {
    return ++calls % 3 ? std::nullopt : std::optional<std::string>{"every third"};
  };
  ossia::juce::graph_server server;
  server.add_value("/host/blocks", 0, access::read);
  server.start();
  const auto port = server.ws_port();
  nodes_processor keep;
  REQUIRE(server.add(keep, "keep", hook) == "/keep");

  std::atomic<bool> stop{false};
  std::atomic<int> written{0}, set{0};
  std::thread writer([&] {
    ws_client c;
    if(!c.connect(port))
      return;
    c.listen("/keep/gain");
    c.listen("/bol/gain");
    for(int i = 0; !stop; i++)
    {
      c.write("/bol/gain", float(i % 12) - 6.f);
      c.write_floats("/bol/solid/strike", {0.1f, 0.2f, 0.3f});
      c.write("/keep/gain", float(i % 6) - 3.f);
      c.write("/keep/solid/hardness", 0.5f);
      c.poll();
      written++;
      std::this_thread::sleep_for(std::chrono::microseconds{500});
    }
  });
  std::thread setter([&] {
    for(int i = 0; !stop; i++)
    {
      server.set("/keep/gain", float(i % 10) - 5.f);
      server.set("/bol/gain", -1.f);
      server.set("/host/blocks", i);
      set++;
      std::this_thread::sleep_for(std::chrono::microseconds{300});
    }
  });

  for(int k = 0; k < 40; k++)
  {
    auto p = std::make_unique<nodes_processor>();
    CHECK(server.add(*p, "bol", hook) == "/bol");
    run_for(10);
    if(k % 2)
      server.remove(*p); // half removed, half destroyed while mounted
    p.reset();
    run_for(5);
  }
  stop = true;
  writer.join();
  setter.join();
  run_for(100);
  CHECK(written > 0);
  CHECK(set > 0);
  CHECK(calls > 0);
  INFO("written " << written.load() << ", set " << set.load() << ", hook calls " << calls);

  auto d = tree_of(port);
  CHECK(node_at(d, "/bol") == nullptr);
  CHECK(node_at(d, "/keep/gain"));
  CHECK(std::abs(keep.gain->get()) < 1e-6f);
}

namespace
{
// A hook that keeps what it gets of each write
struct seen_write
{
  std::string address;
  ossia::juce::value v, written;
  std::string client;
  std::chrono::steady_clock::time_point arrived;
};
struct observer
{
  std::vector<seen_write> writes;
  std::function<std::optional<std::string>(const seen_write&)> judge
      = [](const seen_write&) -> std::optional<std::string> { return std::nullopt; };
  ossia::juce::write_hook hook()
  {
    return [this](const ossia::juce::write& w) -> std::optional<std::string> {
      writes.push_back({std::string{w.address}, w.v, w.written, std::string{w.client}, w.arrived});
      return judge(writes.back());
    };
  }
};

std::vector<float> firsts(const ws_client& c, const std::string& path)
{
  std::vector<float> r;
  for(auto& m : c.messages_for(path))
    r.push_back(as_float(m.value));
  return r;
}

std::string osc_encode_strings(const std::string& address, std::vector<std::string> v)
{
  char buf[1024];
  oscpack::OutboundPacketStream p{buf, sizeof(buf)};
  p << oscpack::BeginMessage(address.c_str());
  for(auto& x : v)
    p << std::string_view{x};
  p << oscpack::EndMessage();
  return std::string{p.Data(), p.Size()};
}
}

TEST_CASE("Hook: a write comes as its client wrote it, with who and when", "[hook-written]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  observer o;
  o.judge = [](const seen_write& w) -> std::optional<std::string> {
    auto* f = std::get_if<float>(&w.written);
    if(w.address == "/bol/gain" && (!f || *f > 6.f))
      return "out of range or not a float";
    return std::nullopt;
  };
  ossia::juce::graph_server server;
  nodes_processor bol;
  REQUIRE(server.add(bol, "bol", o.hook()) == "/bol");
  server.start();
  ws_client a, b;
  REQUIRE(a.connect(server.ws_port()));
  REQUIRE(b.connect(server.ws_port()));
  a.listen("/bol/gain");
  idle({&a, &b}, 100);
  const auto t0 = std::chrono::steady_clock::now();

  a.write("/bol/gain", 200.f);
  idle({&a, &b}, 100);
  b.write("/bol/gain", 3);
  idle({&a, &b}, 100);
  a.write("/bol/gain", "loud");
  idle({&a, &b}, 100);
  a.write("/bol/gain", -6.f);
  // Received now, judged later
  std::this_thread::sleep_for(std::chrono::milliseconds{300});
  const auto t1 = std::chrono::steady_clock::now();
  REQUIRE(run_until({&a, &b}, [&] { return o.writes.size() >= 4; }));
  idle({&a, &b}, 200);
  REQUIRE(o.writes.size() == 4);

  // Clipped for the node, whole for the hook
  CHECK(float_of(o.writes[0].v) < 200.f);
  CHECK(float_of(o.writes[0].written) == 200.f);
  CHECK(o.writes[1].v == ossia::juce::value{3.f});
  CHECK(o.writes[1].written == ossia::juce::value{3});
  CHECK(o.writes[2].written == ossia::juce::value{std::string{"loud"}});
  CHECK(o.writes[3].v == o.writes[3].written);

  // Refused, its writer gets the value back
  CHECK(!firsts(a, "/bol/gain").empty());
  CHECK(near(tree_float(server.ws_port(), "/bol/gain"), -6.f));

  CHECK(o.writes[0].client.rfind("127.0.0.1:", 0) == 0);
  CHECK(o.writes[0].client == o.writes[2].client);
  CHECK(o.writes[0].client != o.writes[1].client);
  CHECK(t0 <= o.writes[0].arrived);
  CHECK(o.writes[0].arrived < o.writes[1].arrived);
  CHECK(o.writes[3].arrived < t1 - std::chrono::milliseconds{200});
}

TEST_CASE("Hook: a trigger accepted goes to the other clients that listen; emit() to all", "[hook-calls]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  observer o;
  o.judge = [](const seen_write& w) -> std::optional<std::string> {
    auto* f = std::get_if<std::vector<float>>(&w.v);
    return f && (*f)[0] > 1.f ? std::optional<std::string>{"outside"} : std::nullopt;
  };
  ossia::juce::graph_server server;
  nodes_processor bol, free;
  auto& hidden = bol.oscquery.add_trigger<1>("hidden", 8, false);
  REQUIRE(server.add(bol, "bol", o.hook()) == "/bol");
  REQUIRE(server.add(free, "free") == "/free");
  server.start();
  const std::string strike = "/bol/solid/strike";
  {
    auto d = tree_of(server.ws_port());
    auto* s = node_at(d, strike);
    REQUIRE(s);
    REQUIRE(s->HasMember("LISTEN_CALLS"));
    CHECK((*s)["LISTEN_CALLS"].GetBool());
    CHECK((*s)["ACCESS"].GetInt() == 2);
    CHECK_FALSE((*node_at(d, "/bol/hidden"))["LISTEN_CALLS"].GetBool());
  }
  ws_client a, b;
  REQUIRE(a.connect(server.ws_port()));
  REQUIRE(b.connect(server.ws_port()));
  for(auto* c : {&a, &b})
  {
    c->listen(strike);
    c->listen("/bol/hidden");
    c->listen("/bol/bang");
    c->listen("/free/solid/strike");
  }
  idle({&a, &b}, 100);

  // Twice the same, one refused: each accepted goes to b, none back to a
  for(float x : {0.5f, 0.5f, 2.f, 0.25f})
    a.write_floats(strike, {x, 0.f, 1.f});
  std::this_thread::sleep_for(std::chrono::milliseconds{200});
  a.poll();
  b.poll();
  CHECK(b.messages_for(strike).empty()); // not before the hook answers
  REQUIRE(run_until({&a, &b}, [&] { return o.writes.size() >= 4; }));
  idle({&a, &b}, 300);
  CHECK(o.writes.size() == 4);
  CHECK(firsts(b, strike) == std::vector<float>{0.5f, 0.5f, 0.25f});
  CHECK(a.messages_for(strike).empty());
  CHECK(o.writes[0].client.rfind("127.0.0.1:", 0) == 0);

  // emit(): to every client, never to the plugin nor to the hook
  CHECK(server.emit(strike, std::vector<float>{0.75f, 0.f, 1.f}));
  CHECK(server.emit(strike, std::vector<float>{0.75f, 0.f, 1.f}));
  CHECK(server.emit("/bol/bang"));
  idle({&a, &b}, 300);
  CHECK(firsts(a, strike) == std::vector<float>{0.75f, 0.75f});
  CHECK(firsts(b, strike) == std::vector<float>{0.5f, 0.5f, 0.25f, 0.75f, 0.75f});
  CHECK(a.messages_for("/bol/bang").size() == 1);
  CHECK(o.writes.size() == 4);
  juce::AudioBuffer<float> buffer{2, 64};
  juce::MidiBuffer midi;
  bol.processBlock(buffer, midi);
  CHECK(bol.strikes.empty());
  CHECK_FALSE(server.emit(strike, 1.f));
  CHECK_FALSE(server.emit("/bol/gain", 1.f));
  CHECK_FALSE(server.emit("/bol/hidden", 1.f));
  CHECK_FALSE(server.emit("/nowhere", 1.f));

  // Not listened to: to the hook, and to no client
  a.write("/bol/hidden", 1.f);
  REQUIRE(run_until({&a, &b}, [&] { return o.writes.size() >= 5; }));
  // Without a hook, on the same server: to the plugin and to the others
  a.write_floats("/free/solid/strike", {0.125f, 0.f, 1.f});
  idle({&a, &b}, 300);
  CHECK(b.messages_for("/bol/hidden").empty());
  CHECK(firsts(b, "/free/solid/strike") == std::vector<float>{0.125f});
  CHECK(a.messages_for("/free/solid/strike").empty());
  free.processBlock(buffer, midi);
  CHECK(free.strikes.size() == 1);
  CHECK(hidden.dropped() == 0);

  // A trigger leaves no value
  auto d = tree_of(server.ws_port());
  CHECK(value_of(*node_at(d, strike)) == nullptr);
}

TEST_CASE("Hook: a trigger that waited 5 s for the host is refused, and its hook not called", "[hook-calls-late]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  observer o;
  ossia::juce::graph_server server;
  nodes_processor bol;
  REQUIRE(server.add(bol, "bol", o.hook()) == "/bol");
  server.start();
  ws_client a, b;
  REQUIRE(a.connect(server.ws_port()));
  REQUIRE(b.connect(server.ws_port()));
  b.listen("/bol/solid/strike");
  idle({&a, &b}, 100);
  a.write_floats("/bol/solid/strike", {0.5f, 0.f, 1.f});
  a.write("/bol/gain", -6.f);
  std::this_thread::sleep_for(std::chrono::milliseconds{5300});
  REQUIRE(run_until({&a, &b}, [&] { return !o.writes.empty(); }));
  idle({&a, &b}, 200);
  REQUIRE(o.writes.size() == 1);
  CHECK(o.writes[0].address == "/bol/gain"); // a value waits as long as needed
  CHECK(server.dropped_writes() == 1);
  CHECK(b.messages_for("/bol/solid/strike").empty());
}

TEST_CASE("Hook: a list of strings", "[hook-strings]")
{
  using strings = std::vector<std::string>;
  juce::ScopedJuceInitialiser_GUI juce;
  observer o;
  ossia::juce::graph_server server;
  server.add_value("/host/create", strings{"", ""}, access::read_write, o.hook());
  server.add_value("/host/names", strings{"a", "b", "c"}, access::read);
  server.start();
  ws_client a, b;
  REQUIRE(a.connect(server.ws_port()));
  REQUIRE(b.connect(server.ws_port()));
  b.listen("/host/create");
  b.listen("/host/names");
  idle({&a, &b}, 100);
  a.send_frame(2, osc_encode_strings("/host/create", {"paroi-1", "solid"}));
  a.write("/host/create", "one");
  a.write_floats("/host/create", {1.f, 2.f});
  REQUIRE(run_until({&a, &b}, [&] { return o.writes.size() >= 3; }));
  idle({&a, &b}, 200);
  CHECK(o.writes[0].v == ossia::juce::value{strings{"paroi-1", "solid"}});
  CHECK(o.writes[0].written == o.writes[0].v);
  CHECK(o.writes[1].v == ossia::juce::value{strings{"one"}});
  REQUIRE(std::holds_alternative<strings>(o.writes[2].v));
  CHECK(std::get<strings>(o.writes[2].v).size() == 2);
  auto got = b.messages_for("/host/create");
  REQUIRE(!got.empty());
  CHECK(ossia::convert<std::string>(got[0].value) == "paroi-1");

  CHECK(server.set("/host/names", strings{"x", "y"}));
  REQUIRE(run_until({&a, &b}, [&] { return b.last_for("/host/names").has_value(); }));
  CHECK(ossia::convert<std::string>(*b.last_for("/host/names")) == "x");
  auto d = tree_of(server.ws_port());
  auto* n = node_at(d, "/host/names");
  REQUIRE(n);
  INFO((*n)["TYPE"].GetString());
  CHECK(std::string{(*n)["TYPE"].GetString()}.find("ss") != std::string::npos);
}

TEST_CASE("Hook: an empty function is no hook", "[hook-written]")
{
  using ossia::juce::write_hook;
  std::function<std::optional<std::string>(std::string_view, const ossia::juce::value&)> two;
  std::function<std::optional<std::string>(const ossia::juce::write&)> one;
  CHECK_FALSE(write_hook{two});
  CHECK_FALSE(write_hook{one});
  CHECK_FALSE(write_hook{nullptr});
  CHECK(write_hook{[](const ossia::juce::write&) { return std::optional<std::string>{}; }});
}
