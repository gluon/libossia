// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

#if SIMPLE_SYNTH_OSCQUERY
#include <ossia_juce/ossia_juce.h> // ossia-juce: the module
#endif

#include "SimpleSynthVoice.h"

// A polyphonic synth: sawtooth or sine, envelope, resonant low-pass filter,
// gain. Its parameters live in an AudioProcessorValueTreeState.
//
// Built twice from these sources (CMakeLists.txt): SimpleSynth, JUCE only,
// and SimpleSynthOSCQuery, the same with SIMPLE_SYNTH_OSCQUERY=1 and the
// ossia-juce module. Every line that differs is marked "ossia-juce".
class SimpleSynthProcessor final : public juce::AudioProcessor
{
public:
  SimpleSynthProcessor();

  const juce::String getName() const override { return JucePlugin_Name; }
  bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
  void prepareToPlay(double sample_rate, int block_size) override;
  void releaseResources() override { }
  void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
  double getTailLengthSeconds() const override { return 0.; }
  bool acceptsMidi() const override { return true; }
  bool producesMidi() const override { return false; }

  juce::AudioProcessorEditor* createEditor() override;
  bool hasEditor() const override { return true; }

  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override { }
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String&) override { }

  void getStateInformation(juce::MemoryBlock& data) override;
  void setStateInformation(const void* data, int size) override;

private:
  juce::AudioProcessorValueTreeState m_parameters;
  std::atomic<float>& m_waveform;
  std::atomic<float>& m_attack;
  std::atomic<float>& m_decay;
  std::atomic<float>& m_sustain;
  std::atomic<float>& m_release;
  std::atomic<float>& m_cutoff;
  std::atomic<float>& m_resonance;
  std::atomic<float>& m_gain;

  juce::Synthesiser m_synth;
  juce::SmoothedValue<float> m_smoothed_gain;

#if SIMPLE_SYNTH_OSCQUERY
  // ossia-juce: the parameters published over OSCQuery, declared after them;
  // and a trigger /note [pitch, velocity], drained by processBlock
  ossia::juce::parameter_server m_oscquery{*this};
  ossia::juce::trigger<2>& m_note = m_oscquery.add_trigger<2>("note");
#endif

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SimpleSynthProcessor)
};
