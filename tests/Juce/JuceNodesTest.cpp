// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The nodes a plugin declares (value nodes, triggers), the nodes of the module
// (/ossia-juce/*), the state, the publish mode and the mount by a host of the
// same program. The host is simulated by a libossia device with no server:
// what it would publish is what its nodes hold, and what it receives is a
// push_value on its nodes.
#include "JuceTestCommon.hpp"

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>

#include <catch2/catch_all.hpp>

#include <cmath>
#include <thread>

using namespace ojt;
using ossia::juce::publish;
using ossia::juce::publisher;

namespace
{
ossia::juce::options manual()
{
  ossia::juce::options o;
  o.start_when_used = false;
  return o;
}

rapidjson::Document tree_of(uint16_t port)
{
  auto r = http_get(port, "/");
  rapidjson::Document d;
  d.Parse(r.body.c_str());
  return d;
}

std::string string_value(const rapidjson::Document& d, const std::string& path)
{
  auto* n = node_at(d, path);
  if(!n)
    return "<no node>";
  auto* v = value_of(*n);
  return v && v->IsString() ? std::string{v->GetString()} : std::string{"<no string>"};
}

// A host of the same program, with its own libossia device
struct test_host
{
  ossia::net::generic_device device{std::make_unique<ossia::net::multiplex_protocol>(), "host"};

  ossia::net::node_base& under(const std::string& name)
  {
    return ossia::net::create_node(device.get_root_node(), name);
  }
  ossia::net::parameter_base* param(const std::string& path)
  {
    auto* n = ossia::net::find_node(device.get_root_node(), path);
    return n ? n->get_parameter() : nullptr;
  }
  std::string string_at(const std::string& path)
  {
    auto* p = param(path);
    return p ? ossia::convert<std::string>(p->value()) : std::string{"<no node>"};
  }
};
}

TEST_CASE("Value nodes: declared, written on the message thread, set by the plugin", "[value]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  nodes_processor p{manual()};
  p.oscquery.start();
  REQUIRE(p.oscquery.running());
  const uint16_t port = p.oscquery.ws_port();

  auto d = tree_of(port);
  auto* h = node_at(d, "/solid/hardness");
  REQUIRE(h);
  CHECK(str_at(*h, "TYPE") == "f");
  CHECK(int_at(*h, "ACCESS") == 3);
  CHECK(str_at(*h, "DESCRIPTION") == "Hardness");
  auto* range = range_of(*h);
  REQUIRE(range);
  CHECK((*range)["MIN"].GetDouble() == 0.);
  CHECK((*range)["MAX"].GetDouble() == 1.);
  auto* label = node_at(d, "/label");
  REQUIRE(label);
  CHECK(str_at(*label, "TYPE") == "s");
  CHECK(int_at(*label, "ACCESS") == 1);
  CHECK(string_value(d, "/label") == "start");
  auto* pos = node_at(d, "/pos");
  REQUIRE(pos);
  CHECK(str_at(*pos, "TYPE") == "ff");
  CHECK(node_at(d, "/gain"));

  ws_client writer, other;
  REQUIRE(writer.connect(port));
  REQUIRE(other.connect(port));
  other.listen("/solid/hardness");
  other.listen("/label");
  run_for(100);

  // Two values before the message thread runs: the callback receives the
  // last one, once, on the message thread
  writer.write("/solid/hardness", 0.2f);
  writer.write("/solid/hardness", 0.7f);
  std::this_thread::sleep_for(std::chrono::milliseconds{200});
  CHECK(run_until({&writer, &other}, [&] { return !p.writes_copy().empty(); }));
  run_for(100);
  auto w = p.writes_copy();
  REQUIRE(w.size() == 1);
  REQUIRE(std::holds_alternative<float>(w[0].v));
  CHECK(std::abs(std::get<float>(w[0].v) - 0.7f) < 1e-6f);
  CHECK(w[0].on_message_thread);
  CHECK(std::abs(std::get<float>(p.hardness.get()) - 0.7f) < 1e-6f);

  // set(): the value reaches the clients that listen
  p.hardness.set(0.25f);
  CHECK(run_until({&writer, &other}, [&] {
    auto x = other.last_for("/solid/hardness");
    return x && std::abs(ossia::convert<float>(*x) - 0.25f) < 1e-6f;
  }));
  p.label.set(std::string{"hello"});
  CHECK(run_until({&writer, &other}, [&] {
    auto x = other.last_for("/label");
    return x && ossia::convert<std::string>(*x) == "hello";
  }));

  // ACCESS 1: what a client writes is not applied
  writer.write("/label", "x");
  run_for(300);
  CHECK(std::get<std::string>(p.label.get()) == "hello");
  CHECK(p.writes_copy().size() == 1);
}

TEST_CASE("Value nodes: a host that pushes into a read node does not write it", "[value]")
{
  // The server of libossia refuses a client's write to a read node; a host
  // of the same program may push a value into its tree by its own code: the
  // module does not apply it either
  juce::ScopedJuceInitialiser_GUI juce;
  test_host host;
  nodes_processor p{manual()};
  REQUIRE(ossia::juce::mount(p, host.under("p")));
  auto* label = host.param("/p/label");
  REQUIRE(label);
  label->push_value(std::string{"pushed"});
  auto* hardness = host.param("/p/solid/hardness");
  REQUIRE(hardness);
  hardness->push_value(0.3f);
  CHECK(run_until([&] { return !p.writes_copy().empty(); }));
  run_for(200);
  CHECK(std::get<std::string>(p.label.get()) == "start");
  // The host's node goes back to the plugin's value
  CHECK(run_until([&] { return host.string_at("/p/label") == "start"; }));
  REQUIRE(p.writes_copy().size() == 1);
  CHECK(std::abs(std::get<float>(p.writes_copy()[0].v) - 0.3f) < 1e-6f);
  ossia::juce::unmount(p);
}

TEST_CASE("Triggers: each write delivered to the audio thread, in order; losses counted and published", "[trigger]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  nodes_processor p{manual(), 8};
  p.oscquery.start();
  const uint16_t port = p.oscquery.ws_port();

  auto d = tree_of(port);
  auto* s = node_at(d, "/solid/strike");
  REQUIRE(s);
  CHECK(str_at(*s, "TYPE") == "fff");
  CHECK(int_at(*s, "ACCESS") == 2);
  auto* b = node_at(d, "/bang");
  REQUIRE(b);
  CHECK(str_at(*b, "TYPE") == "I");
  auto* dropped = node_at(d, "/ossia-juce/dropped");
  REQUIRE(dropped);
  CHECK(str_at(*dropped, "TYPE") == "i");
  CHECK(int_at(*dropped, "ACCESS") == 1);

  ws_client c;
  REQUIRE(c.connect(port));
  c.listen("/ossia-juce/dropped");
  run_for(100);

  // Five strikes, two of them equal: five deliveries, in order, never merged
  const float xs[5] = {0.1f, 0.2f, 0.2f, 0.3f, 0.4f};
  for(float x : xs)
    c.write_floats("/solid/strike", {x, 1.f - x, 0.5f});
  CHECK(run_until({&c}, [&] {
    p.drain_audio();
    return p.strikes.size() >= 5;
  }));
  run_for(100);
  p.drain_audio();
  REQUIRE(p.strikes.size() == 5);
  for(std::size_t i = 0; i < 5; i++)
  {
    CHECK(p.strikes[i][0] == xs[i]);
    CHECK(p.strikes[i][1] == 1.f - xs[i]);
    CHECK(p.strikes[i][2] == 0.5f);
  }

  // An impulse: a message with no argument
  c.send_frame(2, osc_encode_floats("/bang", {}));
  CHECK(run_until({&c}, [&] {
    p.drain_audio();
    return p.bangs == 1;
  }));

  // The audio thread drains nothing for a while: of 12 strikes, the 8 first
  // are kept, 4 are dropped, counted and published
  p.strikes.clear();
  for(int i = 0; i < 12; i++)
    c.write_floats("/solid/strike", {float(i), 0.f, 1.f});
  CHECK(run_until({&c}, [&] { return p.strike.dropped() == 4; }));
  p.drain_audio();
  REQUIRE(p.strikes.size() == 8);
  for(std::size_t i = 0; i < 8; i++)
    CHECK(p.strikes[i][0] == float(i));
  CHECK(run_until({&c}, [&] {
    auto x = c.last_for("/ossia-juce/dropped");
    return x && ossia::convert<int>(*x) == 4;
  }));
}

TEST_CASE("Instance ID: drawn per instance, published read-only", "[instance]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  nodes_processor a{manual()}, b{manual()};
  const auto id = a.oscquery.instance_id();
  CHECK(id.size() == 32);
  CHECK(id.find_first_not_of("0123456789abcdef") == std::string::npos);
  CHECK(id != b.oscquery.instance_id());

  a.oscquery.start();
  auto d = tree_of(a.oscquery.ws_port());
  auto* n = node_at(d, "/ossia-juce/instance");
  REQUIRE(n);
  CHECK(int_at(*n, "ACCESS") == 1);
  CHECK(str_at(*n, "TYPE") == "s");
  CHECK(string_value(d, "/ossia-juce/instance") == id);
}

TEST_CASE("Publisher: plugin, host, plugin+host or none, kept up to date", "[publisher]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_host host;
  auto yes = manual();
  yes.publish_mode = publish::yes;
  nodes_processor p{yes};
  CHECK(p.oscquery.who_publishes() == publisher::none);

  p.oscquery.start();
  CHECK(p.oscquery.who_publishes() == publisher::plugin);
  const uint16_t port = p.oscquery.ws_port();
  auto d = tree_of(port);
  CHECK(string_value(d, "/ossia-juce/publisher") == "plugin");
  auto* n = node_at(d, "/ossia-juce/publisher");
  REQUIRE(n);
  auto* range = range_of(*n);
  REQUIRE(range);
  REQUIRE(range->HasMember("VALS"));
  CHECK((*range)["VALS"].Size() == 4);

  ws_client c;
  REQUIRE(c.connect(port));
  c.listen("/ossia-juce/publisher");
  run_for(100);

  // Mounted, Yes: both publish; both trees say so at once
  REQUIRE(ossia::juce::mount(p, host.under("p")));
  CHECK(p.oscquery.who_publishes() == publisher::plugin_and_host);
  CHECK(host.string_at("/p/ossia-juce/publisher") == "plugin+host");
  CHECK(p.oscquery.running());
  CHECK(run_until({&c}, [&] {
    auto x = c.last_for("/ossia-juce/publisher");
    return x && ossia::convert<std::string>(*x) == "plugin+host";
  }));
  // Mounted already
  CHECK_FALSE(ossia::juce::mount(p, host.under("other")));

  // Unmounted: its nodes leave the host's tree
  ossia::juce::unmount(p);
  CHECK(p.oscquery.who_publishes() == publisher::plugin);
  CHECK(host.param("/p/ossia-juce/publisher") == nullptr);
  CHECK(host.param("/p/gain") == nullptr);
  CHECK(run_until({&c}, [&] {
    auto x = c.last_for("/ossia-juce/publisher");
    return x && ossia::convert<std::string>(*x) == "plugin";
  }));

  // Stopped, then mounted alone
  p.oscquery.stop();
  CHECK(p.oscquery.who_publishes() == publisher::none);
  REQUIRE(ossia::juce::mount(p, host.under("q")));
  CHECK(p.oscquery.who_publishes() == publisher::host);
  CHECK(host.string_at("/q/ossia-juce/publisher") == "host");
  CHECK(host.string_at("/q/ossia-juce/instance") == p.oscquery.instance_id());
  ossia::juce::unmount(p);
  CHECK(p.oscquery.who_publishes() == publisher::none);

  // A processor without the module
  juce::AudioProcessorGraph no_module;
  CHECK_FALSE(ossia::juce::mount(no_module, host.under("x")));
}

TEST_CASE("Publish: Auto gives way to a host that mounts the plugin before prepareToPlay", "[publish]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_host host;
  nodes_processor p;  // Auto, starts when used
  test_processor t;   // Auto, starts when used
  REQUIRE(ossia::juce::mount(p, host.under("p")));
  REQUIRE(ossia::juce::mount(t, host.under("t")));
  for(juce::AudioProcessor* proc : {static_cast<juce::AudioProcessor*>(&p), static_cast<juce::AudioProcessor*>(&t)})
  {
    proc->setRateAndBufferSizeDetails(48000., 256);
    proc->prepareToPlay(48000., 256);
  }
  run_for(400); // the module looks every 100 ms whether the plugin is used

  CHECK_FALSE(p.oscquery.running());
  CHECK(p.oscquery.osc_port() == 0);
  CHECK(p.oscquery.ws_port() == 0);
  CHECK(p.oscquery.who_publishes() == publisher::host);
  CHECK_FALSE(t.oscquery.running());

  // The tree of the plugin, under the host's node
  CHECK(host.param("/p/gain"));
  CHECK(host.param("/p/solid/hardness"));
  CHECK(host.param("/p/solid/strike"));
  CHECK(host.string_at("/p/ossia-juce/instance") == p.oscquery.instance_id());
  CHECK(host.string_at("/p/ossia-juce/publisher") == "host");

  // A value the host receives: applied on the message thread, as a gesture
  auto* gain = host.param("/t/gain");
  REQUIRE(gain);
  gain->push_value(-6.f);
  CHECK(run_until([&] { return std::abs(t.gain->get() + 6.f) < 1e-3f; }));
  auto ev = t.events_of(0);
  REQUIRE(ev.size() >= 3);
  CHECK(ev.front().what == 'b');
  CHECK(ev.back().what == 'e');

  // A trigger the host receives: in the queue, drained by the audio thread
  auto* strike = host.param("/p/solid/strike");
  REQUIRE(strike);
  strike->push_value(ossia::vec3f{0.1f, 0.2f, 0.3f});
  p.drain_audio();
  REQUIRE(p.strikes.size() == 1);
  CHECK(p.strikes[0] == std::array<float, 3>{0.1f, 0.2f, 0.3f});

  // A value the plugin sets reaches the host's node
  p.hardness.set(0.9f);
  CHECK(run_until([&] {
    auto* h = host.param("/p/solid/hardness");
    return h && std::abs(ossia::convert<float>(h->value()) - 0.9f) < 1e-6f;
  }));

  // Unmounted while used: Auto publishes again by its own server
  ossia::juce::unmount(t);
  CHECK(run_until([&] { return t.oscquery.running(); }, 2000));
  CHECK(t.oscquery.who_publishes() == publisher::plugin);
  ossia::juce::unmount(p);
}

TEST_CASE("Publish: a mount stops a server Auto had started", "[publish]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_host host;
  nodes_processor p{manual()};
  p.oscquery.start();
  REQUIRE(p.oscquery.running());
  REQUIRE(ossia::juce::mount(p, host.under("p")));
  CHECK_FALSE(p.oscquery.running());
  CHECK(p.oscquery.ws_port() == 0);
  // start() does nothing while mounted
  p.oscquery.start();
  CHECK_FALSE(p.oscquery.running());
  ossia::juce::unmount(p);
  p.oscquery.start();
  CHECK(p.oscquery.running());
}

TEST_CASE("Publish: Yes publishes, mounted or not; No never does", "[publish]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_host host;
  ossia::juce::options yes;
  yes.publish_mode = publish::yes;
  ossia::juce::options no;
  no.publish_mode = publish::no;
  nodes_processor y{yes};
  nodes_processor n{no};
  REQUIRE(ossia::juce::mount(y, host.under("y")));
  for(juce::AudioProcessor* proc : {static_cast<juce::AudioProcessor*>(&y), static_cast<juce::AudioProcessor*>(&n)})
  {
    proc->setRateAndBufferSizeDetails(48000., 256);
    proc->prepareToPlay(48000., 256);
  }
  CHECK(run_until([&] { return y.oscquery.running(); }, 2000));
  CHECK(y.oscquery.who_publishes() == publisher::plugin_and_host);
  CHECK(host.string_at("/y/ossia-juce/publisher") == "plugin+host");

  run_for(300);
  CHECK_FALSE(n.oscquery.running());
  n.oscquery.start();
  CHECK_FALSE(n.oscquery.running());
  CHECK(n.oscquery.ws_port() == 0);
  CHECK(n.oscquery.who_publishes() == publisher::none);
  // No: a host may still publish it
  REQUIRE(ossia::juce::mount(n, host.under("n")));
  CHECK(n.oscquery.who_publishes() == publisher::host);

  // The publish mode changed while it runs: No stops the server
  auto o = y.oscquery.get_options();
  o.publish_mode = publish::no;
  y.oscquery.set_options(o);
  CHECK_FALSE(y.oscquery.running());
  CHECK(y.oscquery.who_publishes() == publisher::host);
  ossia::juce::unmount(y);
  ossia::juce::unmount(n);
}

TEST_CASE("State: instance ID, publish mode, name and ports kept", "[state]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  juce::ValueTree saved{"State"};
  std::string id;
  const uint16_t ws = free_tcp_port();
  {
    auto o = manual();
    o.name = "kept";
    o.ws_port = ws;
    o.publish_mode = publish::yes;
    nodes_processor a{o};
    id = a.oscquery.instance_id();
    a.oscquery.save_state(saved);
  }
  REQUIRE(saved.getChildWithName("ossia-juce").isValid());

  nodes_processor b{manual()};
  CHECK(b.oscquery.instance_id() != id);
  b.oscquery.restore_state(saved);
  CHECK(b.oscquery.instance_id() == id);
  CHECK(b.oscquery.get_options().publish_mode == publish::yes);
  CHECK(b.oscquery.get_options().name == "kept");
  CHECK(b.oscquery.get_options().ws_port == ws);
  b.oscquery.start();
  CHECK(b.oscquery.ws_port() == ws);
  CHECK(b.oscquery.name() == "kept");
  auto d = tree_of(ws);
  CHECK(string_value(d, "/ossia-juce/instance") == id);

  // The same state in another live instance (a track duplicated in a DAW):
  // it keeps an ID of its own
  nodes_processor c{manual()};
  const auto own = c.oscquery.instance_id();
  c.oscquery.restore_state(saved);
  CHECK(c.oscquery.instance_id() == own);

  // A state without the child of the module changes nothing
  nodes_processor e{manual()};
  const auto before = e.oscquery.instance_id();
  e.oscquery.restore_state(juce::ValueTree{"Other"});
  CHECK(e.oscquery.instance_id() == before);
  CHECK(e.oscquery.get_options().publish_mode == publish::automatic);
}
