// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The host side: a host of the same program as its plugins (as prism-host),
// an AudioProcessorGraph, two instances of the same processor, one
// graph_server that publishes them under /bol and /verre.
#include "JuceTestCommon.hpp"

#include <catch2/catch_all.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

using namespace ojt;
using ossia::juce::publisher;

namespace
{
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
}

TEST_CASE("Graph: one server for the processors of a graph, each under its name", "[graph]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  using io = juce::AudioProcessorGraph::AudioGraphIOProcessor;
  juce::AudioProcessorGraph graph;
  graph.setPlayConfigDetails(0, 2, 48000., 256);
  auto out = graph.addNode(std::make_unique<io>(io::audioOutputNode));
  auto n1 = graph.addNode(std::make_unique<nodes_processor>());
  auto n2 = graph.addNode(std::make_unique<nodes_processor>());
  for(auto& n : {n1, n2})
    for(int ch = 0; ch < 2; ch++)
      graph.addConnection({{n->nodeID, ch}, {out->nodeID, ch}});
  auto& bol = *static_cast<nodes_processor*>(n1->getProcessor());
  auto& verre = *static_cast<nodes_processor*>(n2->getProcessor());

  ossia::juce::options o;
  o.name = "graph test";
  ossia::juce::graph_server server{o};

  // Mounted in the same pass of the message thread as their creation, before
  // the graph prepares them
  CHECK(server.add(bol, "bol") == "/bol");
  CHECK(server.add(verre, "verre") == "/verre");
  CHECK(server.add(bol, "again") == "/bol"); // mounted already: its path
  CHECK(server.add(*out->getProcessor(), "out").empty()); // no module in it

  server.start();
  REQUIRE(server.running());
  const uint16_t port = server.ws_port();
  CHECK(port != 0);
  CHECK(server.osc_port() != 0);
  auto info = http_get(port, "/?HOST_INFO");
  REQUIRE(info.status == 200);
  rapidjson::Document hi;
  hi.Parse(info.body.c_str());
  CHECK(str_at(hi, "NAME") == "graph test");

  graph.prepareToPlay(48000., 256);
  run_for(400); // the module looks every 100 ms whether a plugin is used
  for(auto* p : {&bol, &verre})
  {
    CHECK_FALSE(p->oscquery.running());
    CHECK(p->oscquery.osc_port() == 0);
    CHECK(p->oscquery.ws_port() == 0);
    CHECK(p->oscquery.who_publishes() == publisher::host);
  }

  auto d = tree_of(port);
  CHECK(node_at(d, "/bol/gain"));
  CHECK(node_at(d, "/verre/gain"));
  CHECK(node_at(d, "/bol/solid/strike"));
  CHECK(node_at(d, "/verre/solid/hardness"));
  CHECK(string_value(d, "/bol/ossia-juce/publisher") == "host");
  CHECK(string_value(d, "/bol/ossia-juce/instance") == bol.oscquery.instance_id());
  CHECK(string_value(d, "/verre/ossia-juce/instance") == verre.oscquery.instance_id());
  CHECK(bol.oscquery.instance_id() != verre.oscquery.instance_id());
  CHECK(node_at(d, "/gain") == nullptr);
  CHECK(node_at(d, "/out") == nullptr);

  ws_client c;
  REQUIRE(c.connect(port));
  c.listen("/verre/gain");
  run_for(100);

  // A write reaches its processor only
  c.write("/bol/gain", -6.f);
  CHECK(run_until({&c}, [&] { return std::abs(bol.gain->get() + 6.f) < 1e-3f; }));
  CHECK(std::abs(verre.gain->get()) < 1e-6f);

  // A trigger on /verre: drained by the second processor only, through the
  // processBlock of the graph
  c.write_floats("/verre/solid/strike", {0.1f, 0.2f, 0.3f});
  juce::AudioBuffer<float> buffer{2, 256};
  juce::MidiBuffer midi;
  CHECK(run_until({&c}, [&] {
    buffer.clear();
    graph.processBlock(buffer, midi);
    return !verre.strikes.empty();
  }));
  CHECK(bol.strikes.empty());
  REQUIRE(verre.strikes.size() == 1);
  CHECK(verre.strikes[0] == std::array<float, 3>{0.1f, 0.2f, 0.3f});

  // A value the host sets on a plugin reaches the host's clients
  host_set(*verre.gain, verre.gain->convertTo0to1(-12.f));
  CHECK(run_until({&c}, [&] {
    auto x = c.last_for("/verre/gain");
    return x && std::abs(ossia::convert<float>(*x) + 12.f) < 1e-3f;
  }));

  // Two processors named alike
  auto n3 = graph.addNode(std::make_unique<nodes_processor>());
  CHECK(server.add(*n3->getProcessor(), "bol") == "/bol_2");
  CHECK(node_at(tree_of(port), "/bol_2/gain"));
  server.remove(*n3->getProcessor());
  CHECK(node_at(tree_of(port), "/bol_2") == nullptr);
  graph.removeNode(n3->nodeID);
  n3 = nullptr;

  // remove: /bol leaves the tree, /verre stays; bol, used and in Auto,
  // publishes again by its own server
  server.remove(bol);
  d = tree_of(port);
  CHECK(node_at(d, "/bol") == nullptr);
  CHECK(node_at(d, "/verre/gain"));
  CHECK(run_until([&] { return bol.oscquery.running(); }, 2000));
  CHECK(bol.oscquery.who_publishes() == publisher::plugin);

  // A processor destroyed without remove leaves the tree by itself. The graph
  // keeps a node removed in its render sequence until its audio thread has
  // moved to the next one: the audio goes on here as it would in a host
  graph.removeNode(n2->nodeID);
  n2 = nullptr;
  CHECK(run_until([&] {
    buffer.clear();
    graph.processBlock(buffer, midi);
    return node_at(tree_of(port), "/verre") == nullptr;
  }, 3000));

  graph.releaseResources();
}

TEST_CASE("Graph without a hook: writes reach the plugin as in a DAW, the last one in one gesture", "[graph-burst]")
{
  // A host without a hub: graph_server as before D-0137, the write applied to
  // the plugin as a gesture, a burst merged as [burst] does in a DAW
  juce::ScopedJuceInitialiser_GUI juce;
  ossia::juce::graph_server server;
  test_processor p;
  REQUIRE(server.add(p, "bol") == "/bol");
  server.start();
  ws_client a, b;
  REQUIRE(a.connect(server.ws_port()));
  REQUIRE(b.connect(server.ws_port()));
  b.listen("/bol/gain");
  run_until({&a, &b}, [] { return false; }, 100);

  for(float v : {-10.f, -20.f, -30.f})
    a.write("/bol/gain", v);
  std::this_thread::sleep_for(std::chrono::milliseconds{300});
  CHECK(std::abs(p.gain->get()) < 1e-3f);
  REQUIRE(run_until({&a, &b}, [&] { return std::abs(p.gain->get() + 30.f) < 1e-3f; }));
  run_until({&a, &b}, [] { return false; }, 300);
  CHECK(std::abs(p.gain->get() + 30.f) < 1e-3f);
  const auto ev = p.events_of(p.gain->getParameterIndex());
  CHECK(std::count_if(ev.begin(), ev.end(), [](const auto& e) { return e.what == 'b'; }) == 1);
  // R1 as before: the other client, never the writer
  CHECK(a.messages_for("/bol/gain").empty());
  auto last = b.last_for("/bol/gain");
  REQUIRE(last);
  CHECK(std::abs(ossia::convert<float>(*last) + 30.f) < 1e-3f);
  CHECK(server.dropped_writes() == 0);
}

TEST_CASE("Graph: clients write and read while processors are mounted and removed", "[graph-churn]")
{
  // A writer and a reader of the whole tree, without pause, while the message
  // thread mounts, removes and destroys processors: under TSan, a change of
  // the tree made outside the network thread of the server meets the reader
  juce::ScopedJuceInitialiser_GUI juce;
  ossia::juce::graph_server server;
  server.start();
  const uint16_t port = server.ws_port();
  nodes_processor keep;
  REQUIRE(server.add(keep, "keep") == "/keep");

  std::atomic<bool> stop{false};
  std::atomic<int> written{0}, read{0};
  std::thread writer([&] {
    ws_client c;
    if(!c.connect(port))
      return;
    c.listen("/keep/gain");
    for(int i = 0; !stop; i++)
    {
      c.write("/bol/gain", float(i % 12) - 6.f);
      c.write_floats("/bol/solid/strike", {0.1f, 0.2f, 0.3f});
      c.write("/bol/solid/hardness", 0.5f);
      c.write("/keep/gain", float(i % 6) - 3.f);
      c.poll();
      written++;
      std::this_thread::sleep_for(std::chrono::microseconds{500});
    }
  });
  std::thread reader([&] {
    while(!stop)
      if(http_get(port, "/", 500).status == 200)
        read++;
  });

  for(int k = 0; k < 40; k++)
  {
    auto p = std::make_unique<nodes_processor>();
    CHECK(server.add(*p, "bol") == "/bol");
    run_for(10);
    if(k % 2)
      server.remove(*p); // half removed, half destroyed while mounted
    p.reset();
    run_for(5);
  }
  stop = true;
  writer.join();
  reader.join();
  CHECK(written > 0);
  CHECK(read > 0);
  INFO("written " << written.load() << ", trees read " << read.load());

  auto d = tree_of(port);
  CHECK(node_at(d, "/bol") == nullptr);
  CHECK(node_at(d, "/keep/gain"));
}
