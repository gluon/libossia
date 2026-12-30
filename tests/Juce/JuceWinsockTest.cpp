// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// Windows. A standalone program built on ossia-juce, which never calls
// WSAStartup and uses no socket of JUCE, which would: the module leaves it to
// libossia. Winsock is not started before the server is; then the server
// opens and answers; and the program keeps Winsock once the server is gone.
#include "../Network/WinsockTools.hpp"

#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <juce_events/juce_events.h>
#include <ossia_juce/ossia_juce.h>

#include <cstdio>
#include <exception>

namespace
{
struct processor final : juce::AudioProcessor
{
  ossia::juce::parameter_server oscquery{*this, {.name = "winsock", .start_when_used = false}};

  processor()
  {
    addParameter(new juce::AudioParameterFloat(
        juce::ParameterID{"p", 1}, "P", juce::NormalisableRange<float>{0.f, 1.f}, 0.5f));
  }
  const juce::String getName() const override { return "winsock"; }
  void prepareToPlay(double, int) override { }
  void releaseResources() override { }
  void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override { }
  double getTailLengthSeconds() const override { return 0.; }
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return false; }
  juce::AudioProcessorEditor* createEditor() override { return nullptr; }
  bool hasEditor() const override { return false; }
  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override { }
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String&) override { }
  void getStateInformation(juce::MemoryBlock&) override { }
  void setStateInformation(const void*, int) override { }
};

int failures = 0;
void check(bool ok, const char* what)
{
  std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
  failures += !ok;
}
}

int main()
{
  juce::ScopedJuceInitialiser_GUI juce;
  check(!winsock_tools::started(), "Winsock not started by the program, before the server");
  // Twice: the threads the servers of a program share go with the last one
  for(int i = 0; i < 2; i++)
  {
    processor p;
    try
    {
      p.oscquery.start();
      check(p.oscquery.running() && p.oscquery.ws_port() != 0, "the server opens");
      check(winsock_tools::answers(p.oscquery.ws_port()), "the server answers");
    }
    catch(const std::exception& e)
    {
      std::printf("start: %s\n", e.what());
      check(false, "the server opens");
    }
  }
  check(winsock_tools::started(), "Winsock still there once the servers are gone");
  return failures ? 1 : 0;
}
