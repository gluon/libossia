// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#include "SimpleSynthProcessor.h"

namespace
{
constexpr int voices = 8;

juce::AudioProcessorValueTreeState::ParameterLayout layout()
{
  using namespace juce;
  auto seconds = [](float lo, float hi, float centre) {
    NormalisableRange<float> r{lo, hi};
    r.setSkewForCentre(centre);
    return r;
  };
  NormalisableRange<float> cutoff{20.f, 20000.f};
  cutoff.setSkewForCentre(1000.f);
  NormalisableRange<float> resonance{0.5f, 10.f};
  resonance.setSkewForCentre(2.f);

  AudioProcessorValueTreeState::ParameterLayout l;
  l.add(std::make_unique<AudioParameterChoice>(
      ParameterID{"waveform", 1}, "Waveform", StringArray{"saw", "sine"}, 0));
  l.add(std::make_unique<AudioParameterFloat>(
      ParameterID{"attack", 1}, "Attack", seconds(0.001f, 5.f, 0.2f), 0.01f,
      AudioParameterFloatAttributes{}.withLabel("s")));
  l.add(std::make_unique<AudioParameterFloat>(
      ParameterID{"decay", 1}, "Decay", seconds(0.001f, 5.f, 0.3f), 0.2f,
      AudioParameterFloatAttributes{}.withLabel("s")));
  l.add(std::make_unique<AudioParameterFloat>(
      ParameterID{"sustain", 1}, "Sustain", NormalisableRange<float>{0.f, 1.f}, 0.7f));
  l.add(std::make_unique<AudioParameterFloat>(
      ParameterID{"release", 1}, "Release", seconds(0.001f, 10.f, 0.5f), 0.3f,
      AudioParameterFloatAttributes{}.withLabel("s")));
  l.add(std::make_unique<AudioParameterFloat>(
      ParameterID{"cutoff", 1}, "Cutoff", cutoff, 2000.f, AudioParameterFloatAttributes{}.withLabel("Hz")));
  l.add(std::make_unique<AudioParameterFloat>(
      ParameterID{"resonance", 1}, "Resonance", resonance, 0.707f));
  l.add(std::make_unique<AudioParameterFloat>(
      ParameterID{"gain", 1}, "Gain", NormalisableRange<float>{-60.f, 6.f}, -6.f,
      AudioParameterFloatAttributes{}.withLabel("dB")));
  return l;
}
}

SimpleSynthProcessor::SimpleSynthProcessor()
    : AudioProcessor{BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)}
    , m_parameters{*this, nullptr, "SimpleSynth", layout()}
    , m_waveform{*m_parameters.getRawParameterValue("waveform")}
    , m_attack{*m_parameters.getRawParameterValue("attack")}
    , m_decay{*m_parameters.getRawParameterValue("decay")}
    , m_sustain{*m_parameters.getRawParameterValue("sustain")}
    , m_release{*m_parameters.getRawParameterValue("release")}
    , m_cutoff{*m_parameters.getRawParameterValue("cutoff")}
    , m_resonance{*m_parameters.getRawParameterValue("resonance")}
    , m_gain{*m_parameters.getRawParameterValue("gain")}
{
  for(int i = 0; i < voices; i++)
    m_synth.addVoice(new SimpleSynthVoice);
  m_synth.addSound(new SimpleSynthSound);
}

bool SimpleSynthProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
  const auto out = layouts.getMainOutputChannelSet();
  return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
}

void SimpleSynthProcessor::prepareToPlay(double sample_rate, int block_size)
{
  m_synth.setCurrentPlaybackSampleRate(sample_rate);
  for(int i = 0; i < m_synth.getNumVoices(); i++)
    static_cast<SimpleSynthVoice*>(m_synth.getVoice(i))->prepare(sample_rate, block_size);
  m_smoothed_gain.reset(sample_rate, 0.02);
  m_smoothed_gain.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(m_gain.load()));
}

void SimpleSynthProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
  juce::ScopedNoDenormals no_denormals;
  buffer.clear();

#if SIMPLE_SYNTH_OSCQUERY
  // ossia-juce: each /note [pitch, velocity] written since the last block
  // plays at its start; a velocity of 0 releases the note. No allocation.
  m_note.drain([this](const std::array<float, 2>& note) {
    const int pitch = juce::jlimit(0, 127, juce::roundToInt(note[0]));
    if(note[1] > 0.f)
      m_synth.noteOn(1, pitch, juce::jlimit(0.f, 1.f, note[1]));
    else
      m_synth.noteOff(1, pitch, 0.f, true);
  });
#endif

  SimpleSynthVoice::settings s;
  s.waveform = juce::roundToInt(m_waveform.load());
  s.envelope = {m_attack.load(), m_decay.load(), m_sustain.load(), m_release.load()};
  s.cutoff = m_cutoff.load();
  s.resonance = m_resonance.load();
  for(int i = 0; i < m_synth.getNumVoices(); i++)
    static_cast<SimpleSynthVoice*>(m_synth.getVoice(i))->set(s);

  m_synth.renderNextBlock(buffer, midi, 0, buffer.getNumSamples());
  m_smoothed_gain.setTargetValue(juce::Decibels::decibelsToGain(m_gain.load()));
  m_smoothed_gain.applyGain(buffer, buffer.getNumSamples());
}

juce::AudioProcessorEditor* SimpleSynthProcessor::createEditor()
{
  return new juce::GenericAudioProcessorEditor{*this};
}

void SimpleSynthProcessor::getStateInformation(juce::MemoryBlock& data)
{
  auto state = m_parameters.copyState();
#if SIMPLE_SYNTH_OSCQUERY
  m_oscquery.save_state(state); // ossia-juce: publish mode, instance ID, name, ports
#endif
  if(auto xml = state.createXml())
    copyXmlToBinary(*xml, data);
}

void SimpleSynthProcessor::setStateInformation(const void* data, int size)
{
  auto xml = getXmlFromBinary(data, size);
  if(!xml || !xml->hasTagName(m_parameters.state.getType()))
    return;
  auto state = juce::ValueTree::fromXml(*xml);
#if SIMPLE_SYNTH_OSCQUERY
  m_oscquery.restore_state(state); // ossia-juce
#endif
  m_parameters.replaceState(state);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
  return new SimpleSynthProcessor;
}
