// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#include "GainProcessor.h"
#include "GainEditor.h"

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
  m_rate = sampleRate > 0. ? sampleRate : 48000.;
  m_smoothed.reset(sampleRate, 0.02);
  m_smoothed.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(m_gain.load()));
}

void GainProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
  juce::ScopedNoDenormals noDenormals;
  const int n = buffer.getNumSamples();

  // The strikes received since the last block: the last one sets the click.
  // No allocation, no lock.
  m_strike.drain([this](const std::array<float, 3>& s) {
    m_click_pan = juce::jlimit(0.f, 1.f, s[0]);
    const float pitch = 200.f + 1800.f * juce::jlimit(0.f, 1.f, s[1]);
    m_click_step = float(juce::MathConstants<double>::twoPi * pitch / m_rate);
    m_click_level = juce::jlimit(0.f, 1.f, s[2]);
    m_click_phase = 0.f;
  });
  if(m_click_level > 1e-4f)
  {
    // A sine that dies in about 30 ms
    const float decay = float(std::exp(-1. / (0.03 * m_rate)));
    const int channel_count = buffer.getNumChannels();
    for(int i = 0; i < n; i++)
    {
      const float s = m_click_level * std::sin(m_click_phase);
      m_click_phase += m_click_step;
      m_click_level *= decay;
      for(int c = 0; c < channel_count; c++)
      {
        const float pan = channel_count < 2 ? 1.f : c == 0 ? 1.f - m_click_pan : m_click_pan;
        buffer.getWritePointer(c)[i] += s * pan;
      }
    }
  }

  const float target = m_mute.load() >= 0.5f ? 0.f : juce::Decibels::decibelsToGain(m_gain.load());
  m_smoothed.setTargetValue(target);
  const int channels = int(m_channels.load() + 0.5f);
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
  return new GainEditor{*this};
}

// The state: the parameters, and the state of the module (publish mode,
// instance ID, name and ports), so that a session reopened finds the same
// instance and the same server name (D-0082: clients find a server by its
// NAME)
void GainProcessor::getStateInformation(juce::MemoryBlock& destData)
{
  auto state = m_state.copyState();
  oscquery.save_state(state);
  if(auto xml = state.createXml())
    copyXmlToBinary(*xml, destData);
}

void GainProcessor::setStateInformation(const void* data, int sizeInBytes)
{
  auto xml = getXmlFromBinary(data, sizeInBytes);
  if(!xml || !xml->hasTagName(m_state.state.getType()))
    return;
  auto state = juce::ValueTree::fromXml(*xml);
  oscquery.restore_state(state);
  m_state.replaceState(state);
}

#if JucePlugin_Build_VST3 || JucePlugin_Build_AU || JucePlugin_Build_Standalone
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
  return new GainProcessor;
}
#endif
