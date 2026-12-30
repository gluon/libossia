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
#include <exception>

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

// The page of another site reads nothing and writes nothing of `gain`, that a
// server publishes at `path`; a program and a page of this machine do both
void check_web_pages(uint16_t port, const std::string& path, juce::AudioParameterFloat& gain)
{
  const std::string foreign = "Origin: http://attacker.example\r\n";
  const std::string local = "Origin: http://localhost:8000\r\n";
  const std::string null = "Origin: null\r\n";

  // Over HTTP: refused, the tree as one value, and nothing of it in the answer
  for(const auto& target : {std::string{"/"}, path, path + "?VALUE", std::string{"/?HOST_INFO"}})
  {
    INFO(target);
    const auto r = http_get(port, target, 3000, foreign);
    CHECK(r.status == 403);
    CHECK(r.body.find("FULL_PATH") == std::string::npos);
    CHECK(r.body.find("VALUE") == std::string::npos);
    CHECK(http_get(port, target).status == 200);
    CHECK(http_get(port, target, 3000, local).status == 200);
    CHECK(http_get(port, target, 3000, null).status == 200);
  }

  // Over the WebSocket: refused; where it opens, its value is written
  for(const auto& headers : {foreign, null})
  {
    INFO(headers);
    const float before = gain.get();
    ws_client page;
    CHECK(!page.connect(port, headers));
    CHECK(page.status == 403);
    if(page.open)
      page.write(path, before - 10.f);
    run_for(300);
    CHECK(near(gain.get(), before));
  }

  // The server goes on: a page of this machine writes, then a program
  ws_client page, program;
  REQUIRE(page.connect(port, local));
  page.write(path, -12.f);
  CHECK(run_until({&page}, [&] { return near(gain.get(), -12.f); }));
  REQUIRE(program.connect(port));
  program.write(path, -24.f);
  CHECK(run_until({&page, &program}, [&] { return near(gain.get(), -24.f); }));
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

TEST_CASE("A port in use: the host is told which one, and nothing runs", "[port-in-use]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  const uint16_t port = free_tcp_port();
  test_processor first{{.name = "first", .ws_port = port}};
  first.oscquery.start();
  REQUIRE(first.oscquery.ws_port() == port);

  // A message a host can show: one short line, the port, what is wrong
  const auto readable = [&](const std::string& what) {
    std::printf("port in use: %s\n", what.c_str());
    CHECK(what.find(std::to_string(port)) != std::string::npos);
    CHECK(what.find("in use") != std::string::npos);
    CHECK(what.size() < 130);
    CHECK(juce::CharPointer_UTF8::isValidString(what.c_str(), int(what.size())));
  };
  const auto told = [&](const std::function<void()>& start) {
    std::string what = "<no error>";
    try
    {
      start();
    }
    catch(const std::exception& e)
    {
      what = e.what();
    }
    readable(what);
  };

  SECTION("start() of a plugin throws")
  {
    test_processor p{{.name = "second", .ws_port = port}};
    told([&] { p.oscquery.start(); });
    CHECK_FALSE(p.oscquery.running());
    CHECK(p.oscquery.name().empty());
    CHECK(p.oscquery.ws_port() == 0);
  }
  SECTION("start() of a plugin throws, for the OSC port")
  {
    test_processor p{{.name = "second", .osc_port = first.oscquery.osc_port()}};
    std::string what = "<no error>";
    try
    {
      p.oscquery.start();
    }
    catch(const std::exception& e)
    {
      what = e.what();
    }
    std::printf("port in use: %s\n", what.c_str());
    CHECK(what == "port " + std::to_string(first.oscquery.osc_port()) + " (OSC) is in use by another server or program");
    CHECK_FALSE(p.oscquery.running());
  }
  SECTION("start() of a host throws")
  {
    ossia::juce::graph_server s{{.name = "second", .ws_port = port}};
    told([&] { s.start(); });
    CHECK_FALSE(s.running());
    CHECK(s.ws_port() == 0);
  }
  SECTION("a server that starts when the plugin is used writes it to the log")
  {
    struct logger final : juce::Logger
    {
      std::string text;
      void logMessage(const juce::String& m) override { text += m.toStdString(); }
    } log;
    juce::Logger::setCurrentLogger(&log);
    {
      test_processor p{{.name = "second", .ws_port = port}};
      p.setRateAndBufferSizeDetails(48000., 256);
      p.prepareToPlay(48000., 256);
      run_until([&] { return !log.text.empty() || p.oscquery.running(); });
      CHECK_FALSE(p.oscquery.running());
    }
    juce::Logger::setCurrentLogger(nullptr);
    readable(log.text);
  }

  // The first server still has its clients
  const auto r = http_get(port, "/?HOST_INFO");
  rapidjson::Document d;
  d.Parse(r.body.c_str());
  CHECK(str_at(d, "NAME") == "first");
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

TEST_CASE("Web pages: that of another site neither reads nor writes a plugin", "[origin]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  p.oscquery.start();
  REQUIRE(p.oscquery.running());
  check_web_pages(p.oscquery.ws_port(), "/gain", *p.gain);
}

TEST_CASE("Web pages: that of another site neither reads nor writes a host", "[origin]")
{
  juce::ScopedJuceInitialiser_GUI juce;
  test_processor p;
  ossia::juce::options o;
  o.name = "origin test";
  ossia::juce::graph_server server{o};
  REQUIRE(server.add(p, "bol") == "/bol");
  server.start();
  REQUIRE(server.running());
  check_web_pages(server.ws_port(), "/bol/gain", *p.gain);
  server.remove(p);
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

// R17 of spec/rules.md (D-0153 of PRISM): a client's write drops the value of
// the host the cap holds, and does not restart the interval. The next value of
// the host waits for the end of the interval opened by the last one that left.
// An interval of 1 s makes the wait plain; it is given at construction, or set
// once the server runs.
TEST_CASE("R17: a client's write does not restart the interval", "[r17]")
{
  using clock = std::chrono::steady_clock;
  const auto ms = [](clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
  const bool set_later = GENERATE(false, true);
  juce::ScopedJuceInitialiser_GUI juce;
  ossia::juce::options o;
  if(!set_later)
    o.send_interval_ms = 1000;
  test_processor p{o};
  p.oscquery.start();
  if(set_later)
  {
    auto later = p.oscquery.get_options();
    later.send_interval_ms = 1000;
    p.oscquery.set_options(later);
  }
  ws_client a, b;
  REQUIRE(a.connect(p.oscquery.ws_port()));
  REQUIRE(b.connect(p.oscquery.ws_port()));
  a.listen("/gain");
  b.listen("/gain");
  run_until({&a, &b}, [] { return false; }, 100);
  const auto last_is = [&](float v) {
    auto m = a.last_for("/gain");
    return m && near(as_float(*m), v);
  };
  const auto host_to = [&](float v) { std::thread{[&] { host_set(*p.gain, p.gain->convertTo0to1(v)); }}.join(); };

  // The value held when a client writes never leaves. The host's value
  // leaves at once and opens the interval; its next one is held; b writes:
  // the plugin takes it, a gets it (R1). Past the end of the interval,
  // nothing more has come.
  const auto t0 = clock::now();
  host_to(-10.f);
  REQUIRE(run_until({&a, &b}, [&] { return last_is(-10.f); }));
  host_to(-15.f);
  run_until({&a, &b}, [] { return false; }, 50);
  b.write("/gain", -20.f);
  REQUIRE(run_until({&a, &b}, [&] { return last_is(-20.f) && near(p.gain->get(), -20.f); }));
  const auto after_write = a.messages_for("/gain").size();
  REQUIRE(ms(clock::now() - t0) < 800.);
  run_until({&a, &b}, [&] { return ms(clock::now() - t0) > 1400.; }, 3000);
  const auto came = a.messages_for("/gain").size() - after_write;

  // The interval goes on after a write. The host's value leaves at once and
  // opens a new interval; b writes; the host's next value waits for the end
  // of the interval opened at t1.
  const auto t1 = clock::now();
  host_to(-25.f);
  REQUIRE(run_until({&a, &b}, [&] { return last_is(-25.f); }));
  b.write("/gain", -35.f);
  REQUIRE(run_until({&a, &b}, [&] { return last_is(-35.f) && near(p.gain->get(), -35.f); }));
  host_to(-45.f);
  const auto t2 = clock::now();
  REQUIRE(run_until({&a, &b}, [&] { return last_is(-45.f); }, 3000));
  const auto t3 = clock::now();
  run_until({&a, &b}, [] { return false; }, 100);

  std::printf("r17: interval %s; after the write, %zu value(s) came in 1.4 s; the next value of the host left %.0f ms after it was set, %.0f ms after the one before the write (written %.0f ms after it)\n",
              set_later ? "set once running" : "at construction", came, ms(t3 - t2), ms(t3 - t1), ms(t2 - t1));
  CHECK(came == 0);
  // Under 800 ms, a value that left at once could not be taken for one that
  // waited
  REQUIRE(ms(t2 - t1) < 800.);
  CHECK(ms(t3 - t1) >= 995.);
  auto vb = b.last_for("/gain");
  CHECK((vb && near(as_float(*vb), -45.f)));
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
