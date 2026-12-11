// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
#include <JuceHeader.h>

#ifndef JucePlugin_Name
#define JucePlugin_Name "ossia-juce Gain"
#endif

// A gain: its parameters are published over OSCQuery by one line, the member
// oscquery. Next to them, a trigger /strike [x, y, v]: each one plays a click,
// x its pan, y its pitch, v its level. Its state keeps the state of the
// module (publish mode, instance ID, name and ports) next to the parameters.
class GainProcessor final : public juce::AudioProcessor
{
public:
  GainProcessor();

  const juce::String getName() const override { return JucePlugin_Name; }
  void prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) override;
  void releaseResources() override { }
  void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
  double getTailLengthSeconds() const override { return 0.; }
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return false; }

  juce::AudioProcessorEditor* createEditor() override;
  bool hasEditor() const override { return true; }

  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override { }
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String&) override { }

  void getStateInformation(juce::MemoryBlock& destData) override;
  void setStateInformation(const void* data, int sizeInBytes) override;

  ossia::juce::parameter_server& server() noexcept { return oscquery; }
  std::uint64_t strikes_dropped() const noexcept { return m_strike.dropped(); }
  //! A strike the host plays itself (the hub of graph_host): false when the
  //! queue is full
  bool strike(const float* xyv, int n) noexcept { return m_strike.push(xyv, n); }

private:
  juce::AudioProcessorValueTreeState m_state;
  std::atomic<float>& m_gain;
  std::atomic<float>& m_mute;
  std::atomic<float>& m_channels;
  juce::AudioParameterFloat& m_level;
  juce::SmoothedValue<float> m_smoothed;

  // The one line of ossia-juce, after the parameters it publishes
  ossia::juce::parameter_server oscquery{*this};
  // A trigger, delivered to processBlock
  ossia::juce::trigger<3>& m_strike = oscquery.add_trigger<3>("strike");

  // The click of the last strike: the audio thread only
  double m_rate{48000.};
  float m_click_level{};
  float m_click_phase{};
  float m_click_step{};
  float m_click_pan{0.5f};

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GainProcessor)
};
