// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
// What the tests of ossia-juce share: an OSCQuery client written on the sockets
// of JUCE, so that the tests run on Windows as on macOS (HTTP GET, a WebSocket
// client, OSC messages in binary frames), the message loop, and a processor
// with one parameter of each kind.
#include <oscpack/osc/OscOutboundPacketStream.h>
#include <oscpack/osc/OscReceivedElements.h>
#include <ossia/network/value/value.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <juce_events/juce_events.h>
#include <ossia_juce/ossia_juce.h>

#include <rapidjson/document.h>

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ojt
{
using namespace std::chrono_literals;

// Runs the message loop until pred() or the timeout; true if pred()
inline bool run_until(const std::function<bool()>& pred, int timeout_ms = 2000)
{
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds{timeout_ms};
  while(std::chrono::steady_clock::now() < end)
  {
    if(pred())
      return true;
    juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
  }
  return pred();
}

inline void run_for(int ms)
{
  run_until([] { return false; }, ms);
}

// A free TCP port of the loopback, chosen by the system
inline uint16_t free_tcp_port()
{
  juce::StreamingSocket s;
  s.createListener(0, "127.0.0.1");
  const int p = s.getBoundPort();
  s.close();
  return uint16_t(p);
}

struct http_reply
{
  int status{-1};
  std::string body;
};

// GET target on the loopback, "Connection: close". headers: whole lines, each
// with its CRLF
inline http_reply http_get(
    uint16_t port, const std::string& target, int timeout_ms = 3000,
    const std::string& headers = {})
{
  http_reply r;
  juce::StreamingSocket s;
  if(!s.connect("127.0.0.1", port, timeout_ms))
    return r;
  const std::string req = "GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port)
                          + "\r\n" + headers + "Connection: close\r\n\r\n";
  s.write(req.data(), int(req.size()));
  std::string raw;
  char buf[8192];
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds{timeout_ms};
  std::size_t expected = std::string::npos;
  while(std::chrono::steady_clock::now() < end)
  {
    if(s.waitUntilReady(true, 50) != 1)
      continue;
    const int n = s.read(buf, sizeof(buf), false);
    if(n <= 0)
      break;
    raw.append(buf, std::size_t(n));
    const auto head_end = raw.find("\r\n\r\n");
    if(head_end != std::string::npos && expected == std::string::npos)
    {
      std::string head = raw.substr(0, head_end);
      for(auto& c : head)
        c = char(std::tolower((unsigned char)c));
      const auto cl = head.find("content-length:");
      if(cl != std::string::npos)
        expected = head_end + 4 + std::stoul(head.substr(cl + 15));
    }
    if(expected != std::string::npos && raw.size() >= expected)
      break;
  }
  if(raw.size() < 12)
  {
    r.status = -2;
    return r;
  }
  r.status = std::atoi(raw.c_str() + 9);
  if(const auto head_end = raw.find("\r\n\r\n"); head_end != std::string::npos)
    r.body = raw.substr(head_end + 4);
  return r;
}

// A received OSC message: its address and its first argument
struct osc_message
{
  std::string address;
  ossia::value value;
};

inline void decode_osc(const char* data, std::size_t size, std::vector<osc_message>& out)
{
  try
  {
    oscpack::ReceivedPacket packet{data, oscpack::osc_bundle_element_size_t(size)};
    if(packet.IsBundle())
    {
      oscpack::ReceivedBundle b{packet};
      for(auto it = b.ElementsBegin(); it != b.ElementsEnd(); ++it)
        decode_osc(it->Contents(), std::size_t(it->Size()), out);
      return;
    }
    oscpack::ReceivedMessage m{packet};
    osc_message msg{m.AddressPattern(), {}};
    if(m.ArgumentCount() > 0)
    {
      auto a = m.ArgumentsBegin();
      if(a->IsFloat())
        msg.value = a->AsFloatUnchecked();
      else if(a->IsInt32())
        msg.value = int(a->AsInt32Unchecked());
      else if(a->IsBool())
        msg.value = a->AsBoolUnchecked();
      else if(a->IsString())
        msg.value = std::string{a->AsStringUnchecked()};
    }
    out.push_back(std::move(msg));
  }
  catch(...)
  {
  }
}

template <typename T>
std::string osc_encode(const std::string& address, const T& v)
{
  char buf[1024];
  oscpack::OutboundPacketStream p{buf, sizeof(buf)};
  p << oscpack::BeginMessage(address.c_str()) << v << oscpack::EndMessage();
  return std::string{p.Data(), p.Size()};
}

// A message of floats: [x, y, v]; none for an impulse
inline std::string osc_encode_floats(const std::string& address, std::initializer_list<float> v)
{
  char buf[1024];
  oscpack::OutboundPacketStream p{buf, sizeof(buf)};
  p << oscpack::BeginMessage(address.c_str());
  for(float x : v)
    p << x;
  p << oscpack::EndMessage();
  return std::string{p.Data(), p.Size()};
}

// A WebSocket client of the loopback: LISTEN, writes in binary frames, and the
// OSC messages the server sends
struct ws_client
{
  juce::StreamingSocket s;
  std::vector<osc_message> received;
  bool open{};
  int status{-1}; // of the answer to the handshake, 101 when it opens

  // headers: whole lines, each with its CRLF
  bool connect(uint16_t port, const std::string& headers = {})
  {
    if(!s.connect("127.0.0.1", port, 2000))
      return false;
    const std::string req = "GET / HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port)
                            + "\r\n" + headers
                            + "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                              "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                              "Sec-WebSocket-Version: 13\r\n\r\n";
    s.write(req.data(), int(req.size()));
    std::string head;
    char c;
    while(head.find("\r\n\r\n") == std::string::npos)
    {
      if(s.waitUntilReady(true, 2000) != 1 || s.read(&c, 1, true) != 1)
        return false;
      head.push_back(c);
    }
    status = head.size() < 12 ? -2 : std::atoi(head.c_str() + 9);
    open = head.rfind("HTTP/1.1 101", 0) == 0;
    return open;
  }

  void send_frame(int opcode, const std::string& payload)
  {
    std::string f;
    f.push_back(char(0x80 | opcode));
    const auto n = payload.size();
    if(n < 126)
      f.push_back(char(0x80 | n));
    else
    {
      f.push_back(char(0x80 | 126));
      f.push_back(char((n >> 8) & 0xff));
      f.push_back(char(n & 0xff));
    }
    const unsigned char mask[4] = {0x12, 0x34, 0x56, 0x78};
    f.append((const char*)mask, 4);
    for(std::size_t i = 0; i < n; i++)
      f.push_back(char(payload[i] ^ mask[i % 4]));
    s.write(f.data(), int(f.size()));
  }

  void listen(const std::string& path)
  {
    send_frame(1, R"({"COMMAND":"LISTEN","DATA":")" + path + R"("})");
  }

  template <typename T>
  void write(const std::string& path, const T& v)
  {
    send_frame(2, osc_encode(path, v));
  }

  void write_floats(const std::string& path, std::initializer_list<float> v)
  {
    send_frame(2, osc_encode_floats(path, v));
  }

  // Reads the frames that arrived, without waiting for more
  void poll()
  {
    while(open && s.waitUntilReady(true, 0) == 1)
    {
      unsigned char h[2];
      if(s.read(h, 2, true) != 2)
      {
        open = false;
        return;
      }
      const int opcode = h[0] & 0x0f;
      uint64_t n = h[1] & 0x7f;
      if(n == 126)
      {
        unsigned char e[2];
        s.read(e, 2, true);
        n = (uint64_t(e[0]) << 8) | e[1];
      }
      else if(n == 127)
      {
        unsigned char e[8];
        s.read(e, 8, true);
        n = 0;
        for(int i = 0; i < 8; i++)
          n = (n << 8) | e[i];
      }
      std::string payload(std::size_t(n), '\0');
      if(n > 0 && s.read(payload.data(), int(n), true) != int(n))
      {
        open = false;
        return;
      }
      if(opcode == 2)
        decode_osc(payload.data(), payload.size(), received);
      else if(opcode == 8)
        open = false;
      else if(opcode == 9)
        send_frame(10, payload);
    }
  }

  std::vector<osc_message> messages_for(const std::string& path) const
  {
    std::vector<osc_message> r;
    for(auto& m : received)
      if(m.address == path)
        r.push_back(m);
    return r;
  }
  std::optional<ossia::value> last_for(const std::string& path) const
  {
    std::optional<ossia::value> v;
    for(auto& m : received)
      if(m.address == path)
        v = m.value;
    return v;
  }
};

// Runs the message loop and reads the clients until pred() or the timeout
inline bool
run_until(std::vector<ws_client*> clients, const std::function<bool()>& pred, int timeout_ms = 2000)
{
  return run_until(
      [&] {
        for(auto* c : clients)
          c->poll();
        return pred();
      },
      timeout_ms);
}

// A value set as a host sets it, from its own thread (the audio thread for
// automation): setValue is public on AudioProcessorParameter only
inline void host_set(juce::AudioProcessorParameter& p, float normalised)
{
  p.setValue(normalised);
}

// A parameter that is not one of JUCE's classes and has no ID: published
// normalised, at a path made from its index
struct custom_parameter final : juce::AudioProcessorParameter
{
  std::atomic<float> v{0.25f};
  float getValue() const override { return v; }
  void setValue(float x) override { v = x; }
  float getDefaultValue() const override { return 0.25f; }
  juce::String getName(int) const override { return "Custom"; }
  juce::String getLabel() const override { return {}; }
  float getValueForText(const juce::String& t) const override { return t.getFloatValue(); }
};

// A processor with a parameter of each kind, and the server of the module
struct test_processor final
    : juce::AudioProcessor
    , juce::AudioProcessorListener
{
  juce::AudioParameterFloat* gain{};
  juce::AudioParameterFloat* step{};
  juce::AudioParameterInt* steps{};
  juce::AudioParameterBool* mute{};
  juce::AudioParameterChoice* mode{};
  juce::AudioParameterFloat* level{};
  juce::AudioParameterFloat* odd{};
  custom_parameter* custom{};

  // What the host would see: gestures and changes, by parameter index
  struct event
  {
    char what; // 'b' begin, 'c' changed, 'e' end
    int index;
    float value;
  };
  std::mutex events_mutex;
  std::vector<event> events;

  ossia::juce::parameter_server oscquery;

  explicit test_processor(ossia::juce::options o = {})
      : oscquery{*this, std::move(o)}
  {
    using namespace juce;
    addParameter(gain = new AudioParameterFloat(
                     ParameterID{"gain", 1}, "Gain", NormalisableRange<float>{-60.f, 12.f}, 0.f,
                     AudioParameterFloatAttributes{}.withLabel("dB")));
    addParameter(step = new AudioParameterFloat(
                     ParameterID{"step", 1}, "Step", NormalisableRange<float>{0.f, 10.f, 0.5f}, 0.f));
    addParameter(steps = new AudioParameterInt(ParameterID{"steps", 1}, "Steps", 0, 10, 5));
    addParameter(mute = new AudioParameterBool(ParameterID{"mute", 1}, "Mute", false));
    addParameter(mode = new AudioParameterChoice(
                     ParameterID{"mode", 1}, "Mode", StringArray{"a", "b", "c"}, 0));
    addParameter(level = new AudioParameterFloat(
                     ParameterID{"level", 1}, "Level", NormalisableRange<float>{0.f, 1.f}, 0.f,
                     AudioParameterFloatAttributes{}.withCategory(
                         AudioProcessorParameter::outputMeter)));
    addParameter(odd = new AudioParameterFloat(
                     ParameterID{"odd id*", 1}, "Odd", NormalisableRange<float>{0.f, 1.f}, 0.f));
    addParameter(custom = new custom_parameter);
    addListener(this);
  }
  ~test_processor() override { removeListener(this); }

  const juce::String getName() const override { return "ossia-juce test"; }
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

  void audioProcessorParameterChanged(juce::AudioProcessor*, int index, float v) override
  {
    std::lock_guard lock{events_mutex};
    events.push_back({'c', index, v});
  }
  void audioProcessorChanged(juce::AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails&) override { }
  void audioProcessorParameterChangeGestureBegin(juce::AudioProcessor*, int index) override
  {
    std::lock_guard lock{events_mutex};
    events.push_back({'b', index, 0.f});
  }
  void audioProcessorParameterChangeGestureEnd(juce::AudioProcessor*, int index) override
  {
    std::lock_guard lock{events_mutex};
    events.push_back({'e', index, 0.f});
  }
  std::vector<event> events_of(int index)
  {
    std::lock_guard lock{events_mutex};
    std::vector<event> r;
    for(auto& e : events)
      if(e.index == index)
        r.push_back(e);
    return r;
  }
};

// A processor with the nodes a plugin declares: a float parameter, value
// nodes and triggers. What the audio thread drains and what clients wrote are
// recorded.
struct nodes_processor final : juce::AudioProcessor
{
  juce::AudioParameterFloat* gain{};

  struct write
  {
    ossia::juce::value v;
    bool on_message_thread;
  };
  std::mutex writes_mutex;
  std::vector<write> writes;

  ossia::juce::parameter_server oscquery;
  ossia::juce::value_node& hardness;
  ossia::juce::value_node& label;
  ossia::juce::value_node& pos;
  ossia::juce::trigger<3>& strike;
  ossia::juce::trigger<0>& bang;

  // The audio thread: what the triggers delivered
  std::vector<std::array<float, 3>> strikes;
  int bangs{};

  explicit nodes_processor(ossia::juce::options o = {}, int strike_capacity = 8)
      : oscquery{*this, std::move(o)}
      , hardness{oscquery.add_value(
            "solid/hardness", 0.5f, ossia::juce::access::read_write,
            [this](const ossia::juce::value& v) {
              std::lock_guard lock{writes_mutex};
              writes.push_back({v, juce::MessageManager::existsAndIsCurrentThread()});
            },
            {.min = 0.f, .max = 1.f, .values = {}, .description = "Hardness"})}
      , label{oscquery.add_value("label", std::string{"start"}, ossia::juce::access::read)}
      , pos{oscquery.add_value("pos", std::vector<float>{0.f, 0.f})}
      , strike{oscquery.add_trigger<3>("solid/strike", strike_capacity)}
      , bang{oscquery.add_trigger<0>("bang", 4)}
  {
    addParameter(gain = new juce::AudioParameterFloat(
                     juce::ParameterID{"gain", 1}, "Gain", juce::NormalisableRange<float>{-60.f, 12.f},
                     0.f, juce::AudioParameterFloatAttributes{}.withLabel("dB")));
    strikes.reserve(64);
  }

  std::vector<write> writes_copy()
  {
    std::lock_guard lock{writes_mutex};
    return writes;
  }

  void drain_audio()
  {
    strike.drain([this](const std::array<float, 3>& s) { strikes.push_back(s); });
    bang.drain([this](const std::array<float, 0>&) { bangs++; });
  }

  const juce::String getName() const override { return "ossia-juce nodes"; }
  void prepareToPlay(double, int) override { }
  void releaseResources() override { }
  void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override { drain_audio(); }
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

// VALUE as a server writes it: one value, or an array of one; nullptr if
// absent
inline const rapidjson::Value* value_of(const rapidjson::Value& node)
{
  if(!node.IsObject() || !node.HasMember("VALUE"))
    return nullptr;
  const auto& v = node["VALUE"];
  if(v.IsArray())
    return v.Size() > 0 ? &v[0] : nullptr;
  return &v;
}

// A string or an int member, or a value no test expects when it is absent or
// of another type: a failed check, never a crash
inline std::string str_at(const rapidjson::Value& o, const char* key)
{
  return o.IsObject() && o.HasMember(key) && o[key].IsString() ? std::string{o[key].GetString()}
                                                                : std::string{"<absent>"};
}
inline int int_at(const rapidjson::Value& o, const char* key)
{
  return o.IsObject() && o.HasMember(key) && o[key].IsInt() ? o[key].GetInt() : -999999;
}

// The first object of RANGE, or nullptr
inline const rapidjson::Value* range_of(const rapidjson::Value& node)
{
  if(!node.IsObject() || !node.HasMember("RANGE") || !node["RANGE"].IsArray() || node["RANGE"].Size() == 0)
    return nullptr;
  return &node["RANGE"][0];
}

// The node at a path of a tree, or nullptr
inline const rapidjson::Value* node_at(const rapidjson::Value& root, const std::string& path)
{
  const rapidjson::Value* n = &root;
  std::size_t start = 1;
  while(start <= path.size())
  {
    const auto end = path.find('/', start);
    const auto name = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if(name.empty())
      break;
    if(!n->IsObject() || !n->HasMember("CONTENTS") || !(*n)["CONTENTS"].HasMember(name.c_str()))
      return nullptr;
    n = &(*n)["CONTENTS"][name.c_str()];
    if(end == std::string::npos)
      break;
    start = end + 1;
  }
  return n;
}
}
