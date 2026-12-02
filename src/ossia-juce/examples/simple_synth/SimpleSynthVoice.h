// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <cmath>

// The one sound of the synth: every note, every channel
struct SimpleSynthSound final : juce::SynthesiserSound
{
  bool appliesToNote(int) override { return true; }
  bool appliesToChannel(int) override { return true; }
};

// A voice: an oscillator (sawtooth or sine), a low-pass filter, an envelope
class SimpleSynthVoice final : public juce::SynthesiserVoice
{
public:
  struct settings
  {
    int waveform{};    // 0 sawtooth, 1 sine
    juce::ADSR::Parameters envelope;
    float cutoff{};    // Hz
    float resonance{}; // Q
  };

  void prepare(double sample_rate, int block_size)
  {
    m_envelope.setSampleRate(sample_rate);
    m_filter.prepare({sample_rate, juce::uint32(block_size), 1});
    m_filter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
  }

  // Once per block, before the voice renders
  void set(const settings& s)
  {
    m_waveform = s.waveform;
    m_envelope.setParameters(s.envelope);
    const double rate = getSampleRate();
    m_filter.setCutoffFrequency(rate > 0. ? juce::jmin(s.cutoff, float(rate * 0.45)) : s.cutoff);
    m_filter.setResonance(s.resonance);
  }

  bool canPlaySound(juce::SynthesiserSound* s) override
  {
    return dynamic_cast<SimpleSynthSound*>(s) != nullptr;
  }

  void startNote(int note, float velocity, juce::SynthesiserSound*, int) override
  {
    m_phase = 0.;
    m_step = juce::MidiMessage::getMidiNoteInHertz(note) / getSampleRate();
    m_level = velocity;
    m_filter.reset();
    m_envelope.noteOn();
  }

  void stopNote(float, bool allow_tail_off) override
  {
    if(allow_tail_off)
    {
      m_envelope.noteOff();
    }
    else
    {
      m_envelope.reset();
      clearCurrentNote();
    }
  }

  void pitchWheelMoved(int) override { }
  void controllerMoved(int, int) override { }

  void renderNextBlock(juce::AudioBuffer<float>& out, int start, int count) override
  {
    if(!isVoiceActive())
      return;
    for(int i = 0; i < count; i++)
    {
      const float s = m_filter.processSample(0, oscillator()) * m_envelope.getNextSample() * m_level;
      for(int c = 0; c < out.getNumChannels(); c++)
        out.addSample(c, start + i, s);
      if(!m_envelope.isActive())
      {
        clearCurrentNote();
        break;
      }
    }
  }

private:
  float oscillator()
  {
    const double t = m_phase;
    m_phase += m_step;
    if(m_phase >= 1.)
      m_phase -= 1.;
    if(m_waveform == 1)
      return float(std::sin(juce::MathConstants<double>::twoPi * t));
    // A sawtooth, its jump smoothed (PolyBLEP): fewer aliases than 2t - 1
    return float(2. * t - 1. - poly_blep(t, m_step));
  }

  static double poly_blep(double t, double dt)
  {
    if(t < dt)
    {
      t /= dt;
      return t + t - t * t - 1.;
    }
    if(t > 1. - dt)
    {
      t = (t - 1.) / dt;
      return t * t + t + t + 1.;
    }
    return 0.;
  }

  int m_waveform{};
  double m_phase{};
  double m_step{};
  float m_level{};
  juce::ADSR m_envelope;
  juce::dsp::StateVariableTPTFilter<float> m_filter;
};
