// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// A host of the same program as its plugins, as prism-host: it builds the
// processors itself, two instances of the example's gain, in an
// AudioProcessorGraph, and publishes them with one graph_server, under /bol
// and /verre. Their own servers never start (publish mode Auto).
//
//   ossia-juce graph host [--no-audio] [--seconds N] [--hub]
//
// A client sees /bol/gain, /verre/gain, /bol/strike... Writing [x, y, v] to
// /bol/strike plays a click on the default audio output. Ctrl-C quits.
//
// Without --hub, a write reaches its processor as in a DAW: a gesture, a
// burst merged. With --hub, every write goes to a hub on the message thread,
// one call per write, in order (the hook of graph_server, D-0137): the hub
// refuses a gain above 0 dB, applies the rest to the processor itself, and
// publishes what it chooses by set(): the meters, and /host/refused.
#include <JuceHeader.h>

#include "GainProcessor.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace
{
std::atomic<bool> quit{false};
void on_signal(int)
{
  quit = true;
}

juce::RangedAudioParameter* parameter(GainProcessor& p, std::string_view id)
{
  for(auto* param : p.getParameters())
    if(auto* r = dynamic_cast<juce::RangedAudioParameter*>(param);
       r && r->getParameterID() == juce::String{std::string{id}})
      return r;
  return nullptr;
}

// A hub as prism-host has one: the module asks it about every write, on the
// message thread; nullopt accepts it
struct hub
{
  ossia::juce::graph_server& server;
  int refused{};

  ossia::juce::write_hook hook(GainProcessor& p)
  {
    return [this, &p](std::string_view address, const ossia::juce::value& v) {
      auto verdict = apply(p, address.substr(address.rfind('/') + 1), v);
      if(verdict)
      {
        std::printf("hub: %.*s refused: %s\n", int(address.size()), address.data(), verdict->c_str());
        server.set("/host/refused", ++refused);
      }
      return verdict;
    };
  }

  static std::optional<std::string>
  apply(GainProcessor& p, std::string_view leaf, const ossia::juce::value& v)
  {
    if(leaf == "strike")
    {
      auto* xyv = std::get_if<std::vector<float>>(&v);
      if(!xyv || !p.strike(xyv->data(), int(xyv->size())))
        return "the strikes wait already";
      return std::nullopt;
    }
    auto* param = parameter(p, leaf);
    if(!param)
      return "no such parameter";
    float x{};
    if(auto* f = std::get_if<float>(&v))
      x = *f;
    else if(auto* i = std::get_if<int>(&v))
      x = float(*i);
    else if(auto* b = std::get_if<bool>(&v))
      x = *b ? 1.f : 0.f;
    else if(auto* s = std::get_if<std::string>(&v);
            s && dynamic_cast<juce::AudioParameterChoice*>(param))
      x = float(static_cast<juce::AudioParameterChoice*>(param)->choices.indexOf(juce::String{*s}));
    else
      return "not a value of this parameter";
    if(leaf == "gain" && x > 0.f)
      return "above 0 dB";
    param->beginChangeGesture();
    param->setValueNotifyingHost(param->convertTo0to1(x));
    param->endChangeGesture();
    return std::nullopt;
  }
};
}

int main(int argc, char** argv)
{
  bool audio = true;
  bool with_hub = false;
  double seconds = 0.;
  for(int i = 1; i < argc; i++)
  {
    if(std::strcmp(argv[i], "--no-audio") == 0)
      audio = false;
    else if(std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc)
      seconds = std::atof(argv[++i]);
    else if(std::strcmp(argv[i], "--hub") == 0)
      with_hub = true;
  }

  juce::ScopedJuceInitialiser_GUI juce_init;
  using io = juce::AudioProcessorGraph::AudioGraphIOProcessor;
  juce::AudioProcessorGraph graph;
  graph.setPlayConfigDetails(0, 2, 48000., 512);
  auto out = graph.addNode(std::make_unique<io>(io::audioOutputNode));

  ossia::juce::options o;
  o.name = "ossia-juce graph host";
  ossia::juce::graph_server server{o};
  hub h{server};
  if(with_hub)
    server.add_value("/host/refused", 0, ossia::juce::access::read, {},
                     {.description = "Writes the hub refused"});

  std::vector<juce::AudioProcessorGraph::Node::Ptr> nodes;
  for(const char* name : {"bol", "verre"})
  {
    auto node = graph.addNode(std::make_unique<GainProcessor>());
    auto& gain = *static_cast<GainProcessor*>(node->getProcessor());
    // Mounted in the same pass of the message thread as its creation, before
    // the graph prepares it: its own server never starts
    const auto path = server.add(gain, name, with_hub ? h.hook(gain) : ossia::juce::write_hook{});
    std::printf("%s: %s\n", name, path.empty() ? "not mounted" : path.c_str());
    for(int ch = 0; ch < 2; ch++)
      graph.addConnection({{node->nodeID, ch}, {out->nodeID, ch}});
    nodes.push_back(node);
  }

  try
  {
    server.start();
  }
  catch(const std::exception& e)
  {
    std::fprintf(stderr, "the server did not start: %s\n", e.what());
    return 1;
  }
  std::printf("server \"%s\": OSC (UDP) %d, WebSocket and HTTP %d, http://localhost:%d/\n",
              server.name().c_str(), int(server.osc_port()), int(server.ws_port()),
              int(server.ws_port()));
  std::fflush(stdout);

  juce::AudioDeviceManager devices;
  juce::AudioProcessorPlayer player;
  if(audio)
  {
    const auto error = devices.initialiseWithDefaultDevices(0, 2);
    if(error.isNotEmpty())
      std::fprintf(stderr, "audio: %s\n", error.toRawUTF8());
    player.setProcessor(&graph);
    devices.addAudioCallback(&player);
  }
  else
  {
    graph.prepareToPlay(48000., 512);
  }

  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);
  const auto start = std::chrono::steady_clock::now();
  while(!quit)
  {
    juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
    // With a hub, the module no longer reads the processors: the hub sends
    // the meters itself
    if(with_hub)
      for(std::size_t i = 0; i < nodes.size(); i++)
        if(auto* level = parameter(*static_cast<GainProcessor*>(nodes[i]->getProcessor()), "level"))
          server.set(std::string{i == 0 ? "/bol" : "/verre"} + "/level", level->convertFrom0to1(level->getValue()));
    if(seconds > 0.
       && std::chrono::steady_clock::now() - start > std::chrono::duration<double>{seconds})
      break;
  }

  if(audio)
  {
    devices.removeAudioCallback(&player);
    player.setProcessor(nullptr);
  }
  else
  {
    graph.releaseResources();
  }
  for(auto& node : nodes)
    server.remove(*node->getProcessor());
  server.stop();
  nodes.clear();
  graph.clear();
  return 0;
}
