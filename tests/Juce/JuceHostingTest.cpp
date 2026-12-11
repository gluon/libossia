// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The example's VST3, loaded by the hosting of JUCE as a host loads it, with
// no DAW: its state gives it a name, a port and an instance ID,
// prepareToPlay starts its server, a client reads its tree, writes its gain,
// strikes it and reads its meter. A graph_server of this program does not
// recognise it: the VST3 has its own copy of the module. The proof that the
// plugin built on a system runs there (Windows included).
#include "JuceTestCommon.hpp"
#include "juce_test_paths.hpp"

#include <catch2/catch_all.hpp>

#include <cmath>
#include <cstdio>

using namespace ojt;

TEST_CASE("Hosting: the example's VST3 publishes its parameters", "[hosting]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  const juce::File bundle{juce::String{ossia_juce_test::gain_vst3}};
  std::printf("hosting: %s\n", bundle.getFullPathName().toRawUTF8());
  REQUIRE(bundle.exists());

  juce::VST3PluginFormatHeadless format;
  juce::OwnedArray<juce::PluginDescription> types;
  format.findAllTypesForFile(types, bundle.getFullPathName());
  REQUIRE(types.size() == 1);
  CHECK(types[0]->name == "ossia-juce Gain");

  juce::AudioPluginFormatManager manager;
  manager.addFormat(std::make_unique<juce::VST3PluginFormatHeadless>());
  juce::String error;
  auto plugin = manager.createPluginInstance(*types[0], 48000., 256, error);
  INFO(error.toStdString());
  REQUIRE(plugin);

  // A host of JUCE prepares the plugin when it creates it, at the rate given:
  // its server may run from here on. The scan alone (findAllTypesForFile)
  // starts nothing that this test can see.
  run_for(300);

  // A host of this program cannot mount it: the VST3 carries its own copy of
  // the module, which this program does not see
  ossia::juce::graph_server host_server;
  CHECK(host_server.add(*plugin, "gain").empty());

  // Its state: a name, a fixed port and an instance ID, in the child the
  // module writes (save_state). A host of JUCE keeps the state of a VST3 as
  // <VST3PluginState>, the state of its component in base64 in <IComponent>;
  // the plugin receives the bytes inside.
  const uint16_t port = free_tcp_port();
  const std::string instance = "0123456789abcdef0123456789abcdef";
  juce::XmlElement state{"OssiaJuceGain"};
  auto* module_state = state.createNewChildElement("ossia-juce");
  module_state->setAttribute("name", "hosted gain");
  module_state->setAttribute("wsPort", int(port));
  module_state->setAttribute("instance", juce::String{instance});
  module_state->setAttribute("publish", "auto");
  juce::MemoryBlock inner;
  juce::AudioProcessor::copyXmlToBinary(state, inner);
  juce::XmlElement host_state{"VST3PluginState"};
  host_state.createNewChildElement("IComponent")->addTextElement(inner.toBase64Encoding());
  juce::MemoryBlock block;
  juce::AudioProcessor::copyXmlToBinary(host_state, block);
  plugin->setStateInformation(block.getData(), int(block.getSize()));

  plugin->setRateAndBufferSizeDetails(48000., 256);
  plugin->prepareToPlay(48000., 256);
  http_reply info;
  REQUIRE(run_until([&] {
    info = http_get(port, "/?HOST_INFO", 300);
    return info.status == 200;
  }, 4000));
  rapidjson::Document d;
  d.Parse(info.body.c_str());
  CHECK(str_at(d, "NAME") == "hosted gain");

  auto tree_reply = http_get(port, "/");
  REQUIRE(tree_reply.status == 200);
  rapidjson::Document tree;
  tree.Parse(tree_reply.body.c_str());
  REQUIRE(node_at(tree, "/gain"));
  REQUIRE(node_at(tree, "/mute"));
  REQUIRE(node_at(tree, "/channels"));
  auto channels_range = range_of(*node_at(tree, "/channels"));
  REQUIRE(channels_range);
  REQUIRE(channels_range->HasMember("VALS"));
  CHECK((*channels_range)["VALS"].Size() == 3);
  REQUIRE(node_at(tree, "/level"));
  CHECK(int_at(*node_at(tree, "/level"), "ACCESS") == 1);
  REQUIRE(node_at(tree, "/strike"));
  CHECK(str_at(*node_at(tree, "/strike"), "TYPE") == "fff");
  auto string_at = [&](const char* path) {
    auto* n = node_at(tree, path);
    auto* v = n ? value_of(*n) : nullptr;
    return v && v->IsString() ? std::string{v->GetString()} : std::string{};
  };
  CHECK(string_at("/ossia-juce/publisher") == "plugin");
  CHECK(string_at("/ossia-juce/instance") == instance);

  // A value written by a client reaches the parameter, as the host sees it
  juce::AudioProcessorParameter* gain{};
  for(auto* q : plugin->getParameters())
    if(q->getName(64) == "Gain")
      gain = q;
  REQUIRE(gain);
  ws_client c;
  REQUIRE(c.connect(port));
  c.listen("/level");
  c.write("/gain", -6.f);
  const float expected = juce::NormalisableRange<float>{-60.f, 12.f, 0.f, 2.f}.convertTo0to1(-6.f);
  CHECK(run_until({&c}, [&] { return std::abs(gain->getValue() - expected) < 1e-4f; }));

  // The meter the audio thread writes reaches the client
  juce::AudioBuffer<float> buffer{2, 256};
  juce::MidiBuffer midi;
  for(int block_index = 0; block_index < 40; block_index++)
  {
    for(int ch = 0; ch < 2; ch++)
      for(int i = 0; i < 256; i++)
        buffer.setSample(ch, i, 0.5f * std::sin(float(i) * 0.1f));
    plugin->processBlock(buffer, midi);
  }
  CHECK(run_until({&c}, [&] {
    auto v = c.last_for("/level");
    return v && ossia::convert<float>(*v) > 0.05f;
  }));

  // Silence, then a strike: processBlock drains it and plays its click, which
  // the meter shows
  for(int block_index = 0; block_index < 40; block_index++)
  {
    buffer.clear();
    plugin->processBlock(buffer, midi);
  }
  CHECK(run_until({&c}, [&] {
    auto v = c.last_for("/level");
    return v && ossia::convert<float>(*v) < 1e-4f;
  }));
  c.write_floats("/strike", {0.5f, 0.5f, 1.f});
  CHECK(run_until({&c}, [&] {
    buffer.clear();
    plugin->processBlock(buffer, midi);
    return buffer.getMagnitude(0, 0, 256) > 0.01f;
  }));

  plugin->releaseResources();
  plugin.reset();
  run_for(100);
}
