// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The synth of examples/simple_synth, its two VST3s loaded by the hosting of
// JUCE as a host loads them, with no DAW. SimpleSynthOSCQuery: a client
// writes /note [pitch, velocity], the next blocks sound, a velocity of 0
// releases the note; a client writes a parameter. SimpleSynth: the same
// synth without the module, played by MIDI, with the same parameters and no
// state of the module.
#include "JuceTestCommon.hpp"
#include "juce_test_paths.hpp"

#include <catch2/catch_all.hpp>

#include <cmath>
#include <cstdio>

using namespace ojt;

namespace
{
std::unique_ptr<juce::AudioPluginInstance> load_vst3(const char* path)
{
  const juce::File bundle{juce::String{path}};
  std::printf("synth: %s\n", bundle.getFullPathName().toRawUTF8());
  if(!bundle.exists())
    return nullptr;
  juce::VST3PluginFormatHeadless format;
  juce::OwnedArray<juce::PluginDescription> types;
  format.findAllTypesForFile(types, bundle.getFullPathName());
  if(types.size() != 1)
    return nullptr;
  juce::AudioPluginFormatManager manager;
  manager.addFormat(std::make_unique<juce::VST3PluginFormatHeadless>());
  juce::String error;
  auto plugin = manager.createPluginInstance(*types[0], 48000., 512, error);
  INFO(error.toStdString());
  return plugin;
}

// The state a host of JUCE keeps for a VST3: <VST3PluginState>, the state of
// the component in base64 in <IComponent>
void set_component_state(juce::AudioPluginInstance& plugin, const juce::XmlElement& state)
{
  juce::MemoryBlock inner;
  juce::AudioProcessor::copyXmlToBinary(state, inner);
  juce::XmlElement host_state{"VST3PluginState"};
  host_state.createNewChildElement("IComponent")->addTextElement(inner.toBase64Encoding());
  juce::MemoryBlock block;
  juce::AudioProcessor::copyXmlToBinary(host_state, block);
  plugin.setStateInformation(block.getData(), int(block.getSize()));
}

std::unique_ptr<juce::XmlElement> component_state(juce::AudioPluginInstance& plugin)
{
  juce::MemoryBlock block;
  plugin.getStateInformation(block);
  auto host_state = juce::AudioProcessor::getXmlFromBinary(block.getData(), int(block.getSize()));
  if(!host_state)
    return nullptr;
  auto* component = host_state->getChildByName("IComponent");
  if(!component)
    return nullptr;
  juce::MemoryBlock inner;
  inner.fromBase64Encoding(component->getAllSubText());
  return juce::AudioProcessor::getXmlFromBinary(inner.getData(), int(inner.getSize()));
}

float rms(const juce::AudioBuffer<float>& b)
{
  float r = 0.f;
  for(int c = 0; c < b.getNumChannels(); c++)
    r = std::max(r, b.getRMSLevel(c, 0, b.getNumSamples()));
  return r;
}

juce::StringArray parameter_names(juce::AudioProcessor& p)
{
  juce::StringArray names;
  for(auto* q : p.getParameters())
    names.add(q->getName(64));
  return names;
}
}

TEST_CASE("SimpleSynthOSCQuery: /note plays a note at the next block", "[synth]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  auto plugin = load_vst3(ossia_juce_test::synth_oscquery_vst3);
  REQUIRE(plugin);
  CHECK(plugin->getName() == "Simple Synth OSCQuery");

  // A fixed port for its server, in the child the module reads
  const uint16_t port = free_tcp_port();
  juce::XmlElement state{"SimpleSynth"};
  state.createNewChildElement("ossia-juce")->setAttribute("wsPort", int(port));
  set_component_state(*plugin, state);

  plugin->setRateAndBufferSizeDetails(48000., 512);
  plugin->prepareToPlay(48000., 512);
  http_reply info;
  REQUIRE(run_until([&] {
    info = http_get(port, "/?HOST_INFO", 300);
    return info.status == 200;
  }, 4000));
  rapidjson::Document hi;
  hi.Parse(info.body.c_str());
  CHECK(str_at(hi, "NAME") == "Simple Synth OSCQuery");

  auto reply = http_get(port, "/");
  REQUIRE(reply.status == 200);
  rapidjson::Document tree;
  tree.Parse(reply.body.c_str());
  for(const char* path : {"/waveform", "/attack", "/decay", "/sustain", "/release", "/cutoff", "/resonance", "/gain"})
  {
    INFO(path);
    CHECK(node_at(tree, path));
  }
  auto* note = node_at(tree, "/note");
  REQUIRE(note);
  CHECK(str_at(*note, "TYPE") == "ff");
  CHECK(int_at(*note, "ACCESS") == 2);
  auto* waveform = node_at(tree, "/waveform");
  REQUIRE(waveform);
  auto* vals = range_of(*waveform);
  REQUIRE(vals);
  REQUIRE(vals->HasMember("VALS"));
  CHECK((*vals)["VALS"].Size() == 2);

  // Silence until a note
  juce::AudioBuffer<float> buffer{2, 512};
  juce::MidiBuffer midi;
  for(int i = 0; i < 10; i++)
  {
    plugin->processBlock(buffer, midi);
    REQUIRE(rms(buffer) == 0.f);
  }

  ws_client c;
  REQUIRE(c.connect(port));
  c.write_floats("/note", {60.f, 0.8f});
  float loudest = 0.f;
  CHECK(run_until({&c}, [&] {
    plugin->processBlock(buffer, midi);
    loudest = std::max(loudest, rms(buffer));
    return loudest > 0.01f;
  }));
  std::printf("synth: /note [60, 0.8], RMS %.3f\n", loudest);

  // A velocity of 0 releases the note: silence again once the release is
  // over (0.3 s by default)
  c.write_floats("/note", {60.f, 0.f});
  int blocks = 0;
  CHECK(run_until({&c}, [&] {
    plugin->processBlock(buffer, midi);
    blocks++;
    return blocks > 3 && rms(buffer) < 1e-5f;
  }, 4000));

  // A parameter written by a client reaches the plugin
  juce::AudioProcessorParameter* cutoff{};
  for(auto* q : plugin->getParameters())
    if(q->getName(64) == "Cutoff")
      cutoff = q;
  REQUIRE(cutoff);
  const float before = cutoff->getValue();
  c.write("/cutoff", 500.f);
  CHECK(run_until({&c}, [&] { return std::abs(cutoff->getValue() - before) > 0.05f; }));

  // Its state carries the state of the module
  auto saved = component_state(*plugin);
  REQUIRE(saved);
  CHECK(saved->getChildByName("ossia-juce") != nullptr);

  plugin->releaseResources();
  plugin.reset();
  run_for(100);
}

TEST_CASE("SimpleSynth: the same synth without the module, played by MIDI", "[synth]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  auto plain = load_vst3(ossia_juce_test::synth_vst3);
  REQUIRE(plain);
  CHECK(plain->getName() == "Simple Synth");
  auto with_module = load_vst3(ossia_juce_test::synth_oscquery_vst3);
  REQUIRE(with_module);
  CHECK(parameter_names(*plain) == parameter_names(*with_module));
  with_module.reset();

  plain->setRateAndBufferSizeDetails(48000., 512);
  plain->prepareToPlay(48000., 512);
  juce::AudioBuffer<float> buffer{2, 512};
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
  float loudest = 0.f;
  for(int i = 0; i < 20; i++)
  {
    plain->processBlock(buffer, midi);
    midi.clear();
    loudest = std::max(loudest, rms(buffer));
  }
  std::printf("synth: MIDI note 60, RMS %.3f\n", loudest);
  CHECK(loudest > 0.01f);

  // No state of the module
  auto saved = component_state(*plain);
  REQUIRE(saved);
  CHECK(saved->getChildByName("ossia-juce") == nullptr);

  plain->releaseResources();
  plain.reset();
  run_for(100);
}
