// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#include "GainProcessor.h"

namespace
{
juce::AudioProcessorValueTreeState::ParameterLayout layout()
{
  using namespace juce;
  AudioProcessorValueTreeState::ParameterLayout l;
  l.add(std::make_unique<AudioParameterFloat>(
      ParameterID{"gain", 1}, "Gain", NormalisableRange<float>{-60.f, 12.f, 0.f, 2.f}, 0.f,
      AudioParameterFloatAttributes{}.withLabel("dB")));
  l.add(std::make_unique<AudioParameterBool>(ParameterID{"mute", 1}, "Mute", false));
  l.add(std::make_unique<AudioParameterChoice>(
      ParameterID{"channels", 1}, "Channels", StringArray{"stereo", "left", "right"}, 0));
  // A meter: read-only for clients, written by the audio thread
  l.add(std::make_unique<AudioParameterFloat>(
      ParameterID{"level", 1}, "Level", NormalisableRange<float>{0.f, 1.f}, 0.f,
      AudioParameterFloatAttributes{}.withCategory(AudioProcessorParameter::outputMeter)
          .withAutomatable(false)));
  return l;
}
}

GainProcessor::GainProcessor()
    : AudioProcessor{BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)}
    , m_state{*this, nullptr, "OssiaJuceGain", layout()}
    , m_gain{*m_state.getRawParameterValue("gain")}
    , m_mute{*m_state.getRawParameterValue("mute")}
    , m_channels{*m_state.getRawParameterValue("channels")}
    , m_level{*static_cast<juce::AudioParameterFloat*>(m_state.getParameter("level"))}
{
}

void GainProcessor::prepareToPlay(double sampleRate, int)
{
  m_smoothed.reset(sampleRate, 0.02);
  m_smoothed.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(m_gain.load()));
}

void GainProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
  juce::ScopedNoDenormals noDenormals;
  const float target = m_mute.load() >= 0.5f ? 0.f : juce::Decibels::decibelsToGain(m_gain.load());
  m_smoothed.setTargetValue(target);
  const int channels = int(m_channels.load() + 0.5f);
  const int n = buffer.getNumSamples();
  for(int i = 0; i < n; i++)
  {
    const float g = m_smoothed.getNextValue();
    for(int c = 0; c < buffer.getNumChannels(); c++)
    {
      const bool on = channels == 0 || channels - 1 == c;
      buffer.getWritePointer(c)[i] *= on ? g : 0.f;
    }
  }
  float peak = 0.f;
  for(int c = 0; c < buffer.getNumChannels(); c++)
    peak = std::max(peak, buffer.getMagnitude(c, 0, n));
  // The meter: an atomic store, as the parameters of JUCE keep their value.
  // setValue is public on AudioProcessorParameter, the way a host calls it
  static_cast<juce::AudioProcessorParameter&>(m_level).setValue(std::min(peak, 1.f));
}

juce::AudioProcessorEditor* GainProcessor::createEditor()
{
  return new juce::GenericAudioProcessorEditor{*this};
}

// The state: the parameters, and the name and the ports of the server, so
// that a session reopened finds the same server name (D-0082: clients find a
// server by its NAME)
void GainProcessor::getStateInformation(juce::MemoryBlock& destData)
{
  auto state = m_state.copyState();
  const auto& o = oscquery.get_options();
  state.setProperty("oscqueryName", juce::String{o.name}, nullptr);
  state.setProperty("oscqueryOscPort", int(o.osc_port), nullptr);
  state.setProperty("oscqueryWsPort", int(o.ws_port), nullptr);
  if(auto xml = state.createXml())
    copyXmlToBinary(*xml, destData);
}

void GainProcessor::setStateInformation(const void* data, int sizeInBytes)
{
  auto xml = getXmlFromBinary(data, sizeInBytes);
  if(!xml || !xml->hasTagName(m_state.state.getType()))
    return;
  auto state = juce::ValueTree::fromXml(*xml);
  auto o = oscquery.get_options();
  o.name = state.getProperty("oscqueryName").toString().toStdString();
  o.osc_port = uint16_t(int(state.getProperty("oscqueryOscPort", 0)));
  o.ws_port = uint16_t(int(state.getProperty("oscqueryWsPort", 0)));
  oscquery.set_options(o);
  m_state.replaceState(state);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
  return new GainProcessor;
}
