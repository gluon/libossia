// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
// The adapter of the frames runner (tests/Network/SpecFramesTest.cpp) for the
// ossia-juce module: a processor whose JUCE parameters are the tree of the
// frame, published by ossia::juce::parameter_server. A write-only number,
// which JUCE does not have, is a value node of the module. Included by that file
// when OSSIA_SPEC_FRAMES_JUCE is defined (tests/Juce/CMakeLists.txt).
//
// The host is JUCE: "host set" changes a parameter as a host does, from its
// own thread (setValueNotifyingHost), and "host expect" reads it. The module
// applies the writes of clients on the message thread, later: the adapter
// provides host.deferred_writes, by holding the message thread between
// "defer_writes" and "apply_writes", and host.interval, by
// options::send_interval_ms.
//
// On macOS the message thread of JUCE is the main thread: run_frame runs the
// message loop there, and the runner on a thread of its own.
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <juce_events/juce_events.h>
#include <ossia_juce/ossia_juce.h>

#include <condition_variable>
#include <map>

namespace spec
{
struct juce_frame_processor final : juce::AudioProcessor
{
  ossia::juce::parameter_server oscquery;
  // The write-only numbers, by address
  std::map<std::string, ossia::juce::value_node*> write_only;

  explicit juce_frame_processor(const json& tree)
      : oscquery{*this, {.name = "spec-server", .start_when_used = false}}
  {
    using namespace juce;
    for(auto& m : tree.GetObject())
    {
      const std::string address = m.name.GetString();
      const json& leaf = m.value;
      const std::string id = address.substr(1), type = str(leaf, "TYPE");
      const json* first = nullptr;
      if(auto it = leaf.FindMember("VALUE"); it != leaf.MemberEnd() && it->value.IsArray() && it->value.Size() > 0)
        first = &it->value[0];
      const json& range = leaf["RANGE"][0];
      if(num(leaf, "ACCESS", 3) == 2)
      {
        ossia::juce::node_info info;
        info.min = float(range["MIN"].GetDouble());
        info.max = float(range["MAX"].GetDouble());
        ossia::juce::value initial;
        if(type == "f")
          initial = first ? float(first->GetDouble()) : 0.f;
        else
          initial = first ? int(first->GetDouble()) : 0;
        write_only[address]
            = &oscquery.add_value(id, initial, ossia::juce::access::write, {}, std::move(info));
      }
      else if(type == "f")
      {
        auto attributes = AudioParameterFloatAttributes{};
        if(num(leaf, "ACCESS", 3) == 1)
          attributes = attributes.withCategory(AudioProcessorParameter::outputMeter);
        addParameter(new AudioParameterFloat(
            ParameterID{id, 1}, id,
            NormalisableRange<float>{float(range["MIN"].GetDouble()), float(range["MAX"].GetDouble())},
            first ? float(first->GetDouble()) : 0.f, attributes));
      }
      else if(type == "i")
        addParameter(new AudioParameterInt(
            ParameterID{id, 1}, id, int(range["MIN"].GetDouble()), int(range["MAX"].GetDouble()),
            first ? int(first->GetDouble()) : 0));
      else
        addParameter(new AudioParameterBool(ParameterID{id, 1}, id, first ? first->GetBool() : false));
    }
  }

  // What this adapter cannot build: the frame is not applicable
  static std::optional<std::string> cannot_build(const json& tree)
  {
    for(auto& m : tree.GetObject())
    {
      const json& leaf = m.value;
      const std::string type = str(leaf, "TYPE");
      const int access = num(leaf, "ACCESS", 3);
      if(server_adapter::is_function(leaf))
        return std::string{"a function, a trigger of the module, which this adapter does not make"};
      if(type == "I")
        return std::string{"an impulse that is not write-only: a trigger of the module is"};
      if(type != "f" && type != "i" && type != "T" && type != "F")
        return "a parameter of TYPE " + type + ", which JUCE does not have";
      if(access == 2 && type != "f" && type != "i")
        return std::string{"a write-only node other than a number"};
      if(access == 1 && type != "f")
        return std::string{"a read-only parameter other than a float meter"};
      if((type == "f" || type == "i")
         && !(leaf.HasMember("RANGE") && leaf["RANGE"].IsArray() && leaf["RANGE"].Size() > 0
              && leaf["RANGE"][0].HasMember("MIN") && leaf["RANGE"][0].HasMember("MAX")))
        return std::string{"a number with no RANGE"};
    }
    return std::nullopt;
  }

  juce::RangedAudioParameter* at(const std::string& address)
  {
    for(auto* p : getParameters())
      if(auto* r = dynamic_cast<juce::RangedAudioParameter*>(p); r && "/" + r->getParameterID().toStdString() == address)
        return r;
    return nullptr;
  }

  const juce::String getName() const override { return "spec-server"; }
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

struct juce_adapter final : server_adapter
{
  std::unique_ptr<juce_frame_processor> processor;
  std::mutex hold_mutex;
  std::condition_variable hold_cv;
  bool holding{};

  juce_adapter() { provides = {"host.deferred_writes", "host.interval"}; }

  ossia::net::generic_device& device() override { throw step_failed("ossia-juce has no ossia device to give"); }

  std::optional<std::string> cannot_build(const json& tree) override
  {
    return juce_frame_processor::cannot_build(tree);
  }

  uint16_t start(const json& tree) override
  {
    uint16_t port{};
    std::tuple<juce_adapter*, const json*, uint16_t*> args{this, &tree, &port};
    juce::MessageManager::getInstance()->callFunctionOnMessageThread(
        [](void* a) -> void* {
          auto& [self, t, out] = *static_cast<std::tuple<juce_adapter*, const json*, uint16_t*>*>(a);
          self->processor = std::make_unique<juce_frame_processor>(*t);
          self->processor->oscquery.start();
          *out = self->processor->oscquery.ws_port();
          return nullptr;
        },
        &args);
    return port;
  }

  void stop() override
  {
    apply_writes();
    juce::MessageManager::getInstance()->callFunctionOnMessageThread(
        [](void* self) -> void* {
          static_cast<juce_adapter*>(self)->processor.reset();
          return nullptr;
        },
        this);
  }

  void set(const std::string& address, const values& v) override
  {
    if(processor && !v.empty())
      if(auto it = processor->write_only.find(address); it != processor->write_only.end())
        return it->second->set(float(v[0].number));
    auto* p = processor ? processor->at(address) : nullptr;
    if(!p || v.empty())
      throw step_failed("no parameter at " + address);
    const float x = v[0].kind == 'b' ? (v[0].number != 0 ? 1.f : 0.f) : float(v[0].number);
    p->setValueNotifyingHost(dynamic_cast<juce::AudioParameterBool*>(p) ? x : p->convertTo0to1(x));
  }

  std::optional<values> get(const std::string& address) override
  {
    if(processor)
    {
      if(auto it = processor->write_only.find(address); it != processor->write_only.end())
      {
        const auto v = it->second->get();
        if(auto* f = std::get_if<float>(&v))
          return values{{'n', double(*f), {}}};
        if(auto* i = std::get_if<int>(&v))
          return values{{'n', double(*i), {}}};
        return values{};
      }
    }
    auto* p = processor ? processor->at(address) : nullptr;
    if(!p)
      return std::nullopt;
    if(auto* f = dynamic_cast<juce::AudioParameterFloat*>(p))
      return values{{'n', double(f->get()), {}}};
    if(auto* i = dynamic_cast<juce::AudioParameterInt*>(p))
      return values{{'n', double(i->get()), {}}};
    if(auto* b = dynamic_cast<juce::AudioParameterBool*>(p))
      return values{{'b', b->get() ? 1. : 0., {}}};
    return values{};
  }

  void interval(int ms) override
  {
    if(!processor)
      throw step_failed("no server to set");
    std::pair<juce_adapter*, int> args{this, ms};
    juce::MessageManager::getInstance()->callFunctionOnMessageThread(
        [](void* a) -> void* {
          auto& [self, interval_ms] = *static_cast<std::pair<juce_adapter*, int>*>(a);
          auto o = self->processor->oscquery.get_options();
          o.send_interval_ms = interval_ms;
          self->processor->oscquery.set_options(o);
          return nullptr;
        },
        &args);
  }

  // The message thread waits until apply_writes: the module applies nothing
  void defer_writes() override
  {
    {
      std::lock_guard lock{hold_mutex};
      holding = true;
    }
    juce::MessageManager::callAsync([this] {
      std::unique_lock lock{hold_mutex};
      hold_cv.wait(lock, [this] { return !holding; });
    });
  }
  void apply_writes() override
  {
    {
      std::lock_guard lock{hold_mutex};
      holding = false;
    }
    hold_cv.notify_all();
  }
};

// Replays a server frame against ossia-juce: the message loop of JUCE on this
// thread, the runner on another one
inline void run_juce_frame(const json& frame, const std::function<void(outcome)>& report)
{
  juce::ScopedJuceInitialiser_GUI init;
  std::atomic_bool done{};
  std::thread runner{[&] {
    {
      juce_adapter a;
      replay_server(frame, a, report);
    }
    done = true;
  }};
  while(!done)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
  runner.join();
}
}
