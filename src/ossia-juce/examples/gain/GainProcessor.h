// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
#include <JuceHeader.h>

// A gain: its parameters are published over OSCQuery by one line, the member
// oscquery. Its state keeps the name and the ports of the server, if set, next
// to the parameters.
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

private:
  juce::AudioProcessorValueTreeState m_state;
  std::atomic<float>& m_gain;
  std::atomic<float>& m_mute;
  std::atomic<float>& m_channels;
  juce::AudioParameterFloat& m_level;
  juce::SmoothedValue<float> m_smoothed;

  // The one line of ossia-juce
  ossia::juce::parameter_server oscquery{*this};

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GainProcessor)
};
