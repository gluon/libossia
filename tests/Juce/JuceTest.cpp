// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The ossia-juce module without a host: a processor with one parameter of each
// kind, its server, and OSCQuery clients on the loopback. The message thread is
// the thread of the test, which runs the message loop.
#include "JuceTestCommon.hpp"

#include <catch2/catch_all.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace ojt;

namespace
{
rapidjson::Document tree_of(uint16_t port)
{
  rapidjson::Document d;
  const auto r = http_get(port, "/");
  if(r.status == 200)
    d.Parse(r.body.c_str());
  else
    d.SetNull();
  return d;
}

float as_float(const ossia::value& v)
{
  return ossia::convert<float>(v);
}

// A float of a parameter in its unit, as JUCE keeps it: through its
// normalised value and back, -3 dB is -2.9999962
bool near(float a, float b)
{
  return std::abs(a - b) < 1e-3f;
}
}

TEST_CASE("The tree: a node per parameter, its type, range, access and description", "[tree]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  p.oscquery.start();
  REQUIRE(p.oscquery.running());
  const auto d = tree_of(p.oscquery.ws_port());
  REQUIRE(d.IsObject());

  auto gain = node_at(d, "/gain");
  REQUIRE(gain);
  CHECK(str_at(*gain, "TYPE") == "f");
  CHECK(int_at(*gain, "ACCESS") == 3);
  CHECK(str_at(*gain, "DESCRIPTION") == "Gain");
  auto gain_range = range_of(*gain);
  REQUIRE(gain_range);
  CHECK((*gain_range)["MIN"].GetDouble() == -60.);
  CHECK((*gain_range)["MAX"].GetDouble() == 12.);
  REQUIRE(gain->HasMember("UNIT"));
  REQUIRE((*gain)["UNIT"].IsArray());
  REQUIRE((*gain)["UNIT"].Size() > 0);
  REQUIRE((*gain)["UNIT"][0].IsString());
  std::printf("tree: UNIT of /gain: %s\n", (*gain)["UNIT"][0].GetString());
  CHECK(juce::String{(*gain)["UNIT"][0].GetString()}.containsIgnoreCase("db"));

  auto steps = node_at(d, "/steps");
  REQUIRE(steps);
  CHECK(str_at(*steps, "TYPE") == "i");
  auto steps_range = range_of(*steps);
  REQUIRE(steps_range);
  CHECK(int_at(*steps_range, "MIN") == 0);
  CHECK(int_at(*steps_range, "MAX") == 10);
  auto steps_value = value_of(*steps);
  REQUIRE(steps_value);
  REQUIRE(steps_value->IsInt());
  CHECK(steps_value->GetInt() == 5);

  auto mute = node_at(d, "/mute");
  REQUIRE(mute);
  const std::string mute_type = str_at(*mute, "TYPE");
  CHECK((mute_type == "F" || mute_type == "T"));
  auto mute_value = value_of(*mute);
  REQUIRE(mute_value);
  CHECK(mute_value->IsBool());

  auto mode = node_at(d, "/mode");
  REQUIRE(mode);
  CHECK(str_at(*mode, "TYPE") == "s");
  auto mode_value = value_of(*mode);
  REQUIRE(mode_value);
  REQUIRE(mode_value->IsString());
  CHECK(std::string{mode_value->GetString()} == "a");
  auto mode_range = range_of(*mode);
  REQUIRE(mode_range);
  REQUIRE(mode_range->HasMember("VALS"));
  const auto& vals = (*mode_range)["VALS"];
  REQUIRE(vals.Size() == 3);
  CHECK(std::string{vals[2].GetString()} == "c");

  auto level = node_at(d, "/level");
  REQUIRE(level);
  CHECK(int_at(*level, "ACCESS") == 1);

  // An ID with characters an OSC address cannot hold, and a parameter with no ID
  CHECK(node_at(d, "/odd_id_"));
  auto custom = node_at(d, "/param_7");
  REQUIRE(custom);
  CHECK(str_at(*custom, "TYPE") == "f");
  auto custom_value = value_of(*custom);
  REQUIRE(custom_value);
  REQUIRE(custom_value->IsNumber());
  CHECK(custom_value->GetDouble() == Catch::Approx(0.25));
}

TEST_CASE("Start: nothing until the processor is prepared, then the server", "[start]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  SECTION("start_when_used")
  {
    test_processor p;
    run_for(400);
    CHECK(!p.oscquery.running());
    CHECK(p.oscquery.ws_port() == 0);
    p.setRateAndBufferSizeDetails(48000., 256);
    p.prepareToPlay(48000., 256);
    REQUIRE(run_until([&] { return p.oscquery.running(); }, 2000));
    const uint16_t ws = p.oscquery.ws_port();
    CHECK(ws > 0);
    CHECK(p.oscquery.osc_port() > 0);
    const auto r = http_get(ws, "/?HOST_INFO");
    REQUIRE(r.status == 200);
    rapidjson::Document d;
    d.Parse(r.body.c_str());
    CHECK(str_at(d, "NAME") == "ossia-juce test");
    CHECK(int_at(d, "WS_PORT") == ws);
    CHECK(int_at(d, "OSC_PORT") == p.oscquery.osc_port());
  }
  SECTION("start() only")
  {
    test_processor p{{.start_when_used = false}};
    p.setRateAndBufferSizeDetails(48000., 256);
    p.prepareToPlay(48000., 256);
    run_for(400);
    CHECK(!p.oscquery.running());
    p.oscquery.start();
    CHECK(p.oscquery.running());
    p.oscquery.stop();
    CHECK(!p.oscquery.running());
    CHECK(p.oscquery.ws_port() == 0);
  }
}

TEST_CASE("A fixed port", "[fixed]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  const uint16_t port = free_tcp_port();
  test_processor p{{.name = "fixed", .ws_port = port}};
  p.oscquery.start();
  CHECK(p.oscquery.ws_port() == port);
  const auto r = http_get(port, "/?HOST_INFO");
  REQUIRE(r.status == 200);
  rapidjson::Document d;
  d.Parse(r.body.c_str());
  CHECK(str_at(d, "NAME") == "fixed");
  CHECK(int_at(d, "WS_PORT") == port);
}

TEST_CASE("Names: the instances of a binary are numbered", "[names]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  auto a = std::make_unique<test_processor>();
  test_processor b;
  a->oscquery.start();
  b.oscquery.start();
  CHECK(a->oscquery.name() == "ossia-juce test");
  CHECK(b.oscquery.name() == "ossia-juce test 2");
  CHECK(a->oscquery.ws_port() != b.oscquery.ws_port());
  a.reset();
  test_processor c;
  c.oscquery.start();
  CHECK(c.oscquery.name() == "ossia-juce test");
}

TEST_CASE("A local change reaches the clients that listen", "[local]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  p.oscquery.start();
  ws_client c;
  REQUIRE(c.connect(p.oscquery.ws_port()));
  c.listen("/gain");
  c.listen("/mode");
  run_until({&c}, [] { return false; }, 100);

  // From the message thread, as an editor does
  p.gain->setValueNotifyingHost(p.gain->convertTo0to1(-6.f));
  CHECK(run_until({&c}, [&] {
    auto v = c.last_for("/gain");
    return v && near(as_float(*v), -6.f);
  }));

  // From another thread, as the host's automation does on the audio thread
  std::thread{[&] { host_set(*p.gain, p.gain->convertTo0to1(-3.f)); }}.join();
  CHECK(run_until({&c}, [&] {
    auto v = c.last_for("/gain");
    return v && near(as_float(*v), -3.f);
  }));

  // A choice leaves as its name
  p.mode->setValueNotifyingHost(p.mode->convertTo0to1(1.f));
  CHECK(run_until({&c}, [&] {
    auto v = c.last_for("/mode");
    return v && ossia::convert<std::string>(*v) == "b";
  }));
}

TEST_CASE("A value written by a client is applied as a gesture", "[write]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  p.oscquery.start();
  ws_client c;
  REQUIRE(c.connect(p.oscquery.ws_port()));
  c.write("/gain", -12.f);
  REQUIRE(run_until({&c}, [&] { return near(p.gain->get(), -12.f); }));
  run_for(50);
  const auto ev = p.events_of(p.gain->getParameterIndex());
  REQUIRE(ev.size() >= 3);
  CHECK(ev[0].what == 'b');
  CHECK(ev[1].what == 'c');
  CHECK(ev[1].value == Catch::Approx(p.gain->convertTo0to1(-12.f)));
  CHECK(ev.back().what == 'e');

  // An int, a bool, a choice by its name; an unknown name changes nothing
  c.write("/steps", int32_t(8));
  c.write("/mute", true);
  c.write("/mode", "c");
  CHECK(run_until({&c}, [&] {
    return p.steps->get() == 8 && p.mute->get() && p.mode->getIndex() == 2;
  }));
  c.write("/mode", "zzz");
  run_until({&c}, [] { return false; }, 300);
  CHECK(p.mode->getIndex() == 2);
}

TEST_CASE("Values written before the message thread runs: the last one, in one gesture", "[burst]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  p.oscquery.start();
  ws_client c;
  REQUIRE(c.connect(p.oscquery.ws_port()));
  for(float v : {-10.f, -20.f, -30.f})
    c.write("/gain", v);
  // The network thread receives them; nothing is applied until the message
  // loop runs
  std::this_thread::sleep_for(300ms);
  CHECK(near(p.gain->get(), 0.f));
  REQUIRE(run_until({&c}, [&] { return near(p.gain->get(), -30.f); }));
  run_for(100);
  CHECK(near(p.gain->get(), -30.f));
  const auto ev = p.events_of(p.gain->getParameterIndex());
  CHECK(std::count_if(ev.begin(), ev.end(), [](const auto& e) { return e.what == 'b'; }) == 1);
}

TEST_CASE("R1: a value written goes to the other clients, not back to its writer", "[r1]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  p.oscquery.start();
  ws_client a, b;
  REQUIRE(a.connect(p.oscquery.ws_port()));
  REQUIRE(b.connect(p.oscquery.ws_port()));
  a.listen("/gain");
  b.listen("/gain");
  run_until({&a, &b}, [] { return false; }, 100);
  a.write("/gain", -24.f);
  REQUIRE(run_until({&a, &b}, [&] {
    auto v = b.last_for("/gain");
    return v && near(as_float(*v), -24.f) && near(p.gain->get(), -24.f);
  }));
  run_until({&a, &b}, [] { return false; }, 300);
  CHECK(a.messages_for("/gain").empty());
  CHECK(b.messages_for("/gain").size() == 1);
}

TEST_CASE("R2: a value the parameter does not take comes back as the one it took", "[r2]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  p.oscquery.start();
  ws_client a, b;
  REQUIRE(a.connect(p.oscquery.ws_port()));
  REQUIRE(b.connect(p.oscquery.ws_port()));
  a.listen("/step");
  b.listen("/step");
  run_until({&a, &b}, [] { return false; }, 100);
  // The parameter moves by 0.5: 3.3 is taken as 3.5
  a.write("/step", 3.3f);
  REQUIRE(run_until({&a, &b}, [&] {
    auto va = a.last_for("/step");
    auto vb = b.last_for("/step");
    return va && vb && as_float(*va) == 3.5f && as_float(*vb) == 3.5f;
  }));
  CHECK(p.step->get() == 3.5f);
}

TEST_CASE("ACCESS: a meter is not written by clients", "[access]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  p.oscquery.start();
  ws_client c;
  REQUIRE(c.connect(p.oscquery.ws_port()));
  c.write("/level", 0.9f);
  run_until({&c}, [] { return false; }, 400);
  CHECK(p.level->get() == 0.f);
  CHECK(p.events_of(p.level->getParameterIndex()).empty());

  // It is read: a value the processor writes reaches the clients
  c.listen("/level");
  run_until({&c}, [] { return false; }, 100);
  std::thread{[&] { host_set(*p.level, 0.5f); }}.join();
  CHECK(run_until({&c}, [&] {
    auto v = c.last_for("/level");
    return v && as_float(*v) == 0.5f;
  }));
}

TEST_CASE("The cap: a burst leaves at most one value per 10 ms, the last one always", "[cap]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  p.oscquery.start();
  ws_client c;
  REQUIRE(c.connect(p.oscquery.ws_port()));
  c.listen("/gain");
  run_until({&c}, [] { return false; }, 100);
  const auto t0 = std::chrono::steady_clock::now();
  for(int i = 0; i < 50; i++)
  {
    p.gain->setValueNotifyingHost(p.gain->convertTo0to1(-50.f + float(i)));
    std::this_thread::sleep_for(2ms);
    c.poll();
  }
  const double ms
      = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  REQUIRE(run_until({&c}, [&] {
    auto v = c.last_for("/gain");
    return v && near(as_float(*v), -1.f);
  }));
  run_until({&c}, [] { return false; }, 100);
  const auto n = c.messages_for("/gain").size();
  std::printf("cap: 50 values in %.0f ms, %zu sent\n", ms, n);
  CHECK(n >= 2);
  CHECK(double(n) <= ms / 10. + 3.);
}

// D-0133: the send thread reads the parameters while the host writes them from
// its own threads. Under ThreadSanitizer this case is where a read that is not
// atomic shows: the parameters of JUCE keep their value in a std::atomic<float>.
TEST_CASE("Threads: the host writes from its threads while the server reads and clients write", "[threads]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  p.oscquery.start();
  ws_client c;
  REQUIRE(c.connect(p.oscquery.ws_port()));
  for(auto path : {"/gain", "/step", "/steps", "/mute", "/mode", "/level", "/param_7"})
    c.listen(path);
  run_until({&c}, [] { return false; }, 100);

  std::atomic_bool done{};
  std::thread audio{[&] {
    juce::AudioProcessorParameter* params[]
        = {p.gain, p.step, p.steps, p.mute, p.mode, p.level, p.custom};
    // For 600 ms, as automation would, while the client writes
    const auto end = std::chrono::steady_clock::now() + 600ms;
    for(int i = 0; std::chrono::steady_clock::now() < end; i++)
    {
      auto* q = params[i % 7];
      q->setValue(float((i * 37) % 101) / 100.f);
      if(i % 64 == 0)
        std::this_thread::yield();
    }
    done = true;
  }};
  int written = 0;
  while(!done)
  {
    c.write("/steps", int32_t(written % 11));
    written++;
    run_until({&c}, [] { return false; }, 2);
  }
  audio.join();

  // Last values, from the audio thread: they arrive
  std::thread{[&] {
    host_set(*p.gain, p.gain->convertTo0to1(-7.f));
    host_set(*p.mode, p.mode->convertTo0to1(2.f));
  }}.join();
  CHECK(run_until({&c}, [&] {
    auto g = c.last_for("/gain");
    auto m = c.last_for("/mode");
    return g && m && near(as_float(*g), -7.f) && ossia::convert<std::string>(*m) == "c";
  }));
  std::printf("threads: %d values written by the client\n", written);
}

TEST_CASE("Stop and destruction while clients write", "[stop]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  uint16_t port{};
  {
    test_processor p;
    p.oscquery.start();
    port = p.oscquery.ws_port();
    ws_client a, b;
    REQUIRE(a.connect(port));
    REQUIRE(b.connect(port));
    a.listen("/gain");
    for(int i = 0; i < 100; i++)
    {
      a.write("/gain", float(-i % 60));
      b.write("/steps", int32_t(i % 10));
    }
    run_for(20);
  }
  run_for(50);
  juce::StreamingSocket s;
  CHECK(!s.connect("127.0.0.1", port, 500));
}
