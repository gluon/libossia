// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// A host of the same program as its plugins, as prism-host: it builds the
// processors itself, two instances of the example's gain, in an
// AudioProcessorGraph, and publishes them with one graph_server, under /bol
// and /verre. Their own servers never start (publish mode Auto).
//
//   ossia-juce graph host [--no-audio] [--seconds N]
//
// A client sees /bol/gain, /verre/gain, /bol/strike... Writing [x, y, v] to
// /bol/strike plays a click on the default audio output. Ctrl-C quits.
#include <JuceHeader.h>

#include "GainProcessor.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
std::atomic<bool> quit{false};
void on_signal(int)
{
  quit = true;
}
}

int main(int argc, char** argv)
{
  bool audio = true;
  double seconds = 0.;
  for(int i = 1; i < argc; i++)
  {
    if(std::strcmp(argv[i], "--no-audio") == 0)
      audio = false;
    else if(std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc)
      seconds = std::atof(argv[++i]);
  }

  juce::ScopedJuceInitialiser_GUI juce_init;
  using io = juce::AudioProcessorGraph::AudioGraphIOProcessor;
  juce::AudioProcessorGraph graph;
  graph.setPlayConfigDetails(0, 2, 48000., 512);
  auto out = graph.addNode(std::make_unique<io>(io::audioOutputNode));

  ossia::juce::options o;
  o.name = "ossia-juce graph host";
  ossia::juce::graph_server server{o};

  std::vector<juce::AudioProcessorGraph::Node::Ptr> nodes;
  for(const char* name : {"bol", "verre"})
  {
    auto node = graph.addNode(std::make_unique<GainProcessor>());
    // Mounted in the same pass of the message thread as its creation, before
    // the graph prepares it: its own server never starts
    const auto path = server.add(*node->getProcessor(), name);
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
