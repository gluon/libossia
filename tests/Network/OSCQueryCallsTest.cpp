// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The calls of functions (spec/, R20): what the frames of spec/ do not see. A
// device that does not echo, calls in a bundle, a judge that answers at once,
// a function removed while its call waits, an author that left, a client too
// slow. The two servers. Loopback.
#include "ReproCommon.hpp"

#include "include_catch.hpp"

#include <ossia/network/base/bundle.hpp>

#include <oscpack/osc/OscOutboundPacketStream.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

using namespace repro;

namespace
{
struct classic : api_server
{
  using api_server::api_server;
  void start() { }
  auto& protocol() { return static_cast<ossia::oscquery::oscquery_server_protocol&>(dev->get_protocol()); }
};
struct asio : asio_server
{
  using asio_server::asio_server;
  auto& protocol() { return *server; }
};

std::string osc_bundle(const std::vector<std::string>& messages)
{
  std::string b("#bundle\0\0\0\0\0\0\0\0\1", 16);
  for(const auto& m : messages)
  {
    const uint32_t size = htonl(uint32_t(m.size()));
    b.append((const char*)&size, 4);
    b += m;
  }
  return b;
}

// The messages received, in order, whatever the frames: "/hit 1"
std::vector<std::string> received(ws_client& c)
{
  std::vector<std::string> out;
  for(auto& f : c.take())
    if(!f.text)
    {
      std::vector<osc_message> messages;
      decode_osc(f.data.data(), f.data.size(), messages);
      for(auto& m : messages)
        out.push_back(m.address + " " + std::to_string(int(m.value)));
    }
  return out;
}
using list = std::vector<std::string>;

ossia::net::parameter_base*
add_function(ossia::net::node_base& root, const std::string& path, bool listened)
{
  auto* p = add_float(root, path, 0.f);
  p->set_access(ossia::access_mode::SET);
  ossia::net::set_listen_calls(p->get_node(), listened);
  return p;
}
}

TEMPLATE_TEST_CASE("the calls of a function", "[calls]", classic, asio)
{
  TestType s{"calls"};
  auto* hit = add_function(s.root(), "/hit", true);
  auto* quiet = add_function(s.root(), "/quiet", false);
  add_float(s.root(), "/f", 0.f);
  // Only written, and not a function: a setting
  auto* secret = add_float(s.root(), "/secret", 0.f);
  secret->set_access(ossia::access_mode::SET);
  std::atomic_int applied{};
  hit->add_callback([&](const ossia::value&) { applied++; });
  s.start();
  auto& server = s.protocol();
  ws_client a{s.ws}, b{s.ws};
  REQUIRE(a.connected());
  REQUIRE(b.connected());
  for(auto address : {"/hit", "/quiet", "/f", "/secret"})
  {
    a.command("LISTEN", address);
    b.command("LISTEN", address);
  }
  std::this_thread::sleep_for(300ms);
  a.take();
  b.take();
  auto settle = [] { std::this_thread::sleep_for(300ms); };

  SECTION("a device that does not echo sends the calls on all the same")
  {
    a.send_binary(osc_float("/hit", 1.f));
    a.send_binary(osc_float("/hit", 1.f));
    a.send_binary(osc_float("/quiet", 2.f));
    a.send_binary(osc_float("/secret", 3.f));
    a.send_binary(osc_float("/f", 4.f));
    settle();
    CHECK(received(b) == list{"/hit 1", "/hit 1"});
    CHECK(received(a).empty());
    CHECK(applied == 2);
  }

  SECTION("one that echoes sends them once, those of a bundle in their place")
  {
    s.dev->set_echo(true);
    a.send_binary(osc_bundle(
        {osc_float("/hit", 1.f), osc_float("/f", 2.f), osc_float("/hit", 1.f), osc_float("/secret", 3.f)}));
    settle();
    CHECK(received(b) == list{"/hit 1", "/f 2", "/hit 1"});
    CHECK(received(a).empty());
  }

  SECTION("without set_apply_access, a function still holds no value")
  {
    server.set_apply_access(false);
    s.dev->set_echo(true);
    a.send_binary(osc_float("/hit", 1.f));
    settle();
    CHECK(received(b) == list{"/hit 1"});
    const auto tree = http_get(s.ws, "/hit").body;
    CHECK(tree.find("LISTEN_CALLS") != std::string::npos);
    CHECK(tree.find("\"VALUE\"") == std::string::npos);
  }

  SECTION("the host calls: by push_value, and in a bundle")
  {
    hit->push_value(5.f);
    hit->push_value(5.f);
    std::vector<ossia::bundle_element> tick{{hit, 6.f}, {hit, 6.f}, {secret, 7.f}};
    if constexpr(std::is_same_v<TestType, asio>)
      server.push_bundle(std::span<ossia::bundle_element>{tick});
    else
      s.dev->get_protocol().push_bundle(std::span<ossia::bundle_element>{tick});
    settle();
    CHECK(received(a) == list{"/hit 5", "/hit 5", "/hit 6", "/hit 6"});
    CHECK(received(b) == list{"/hit 5", "/hit 5", "/hit 6", "/hit 6"});
  }

  SECTION("a judge that answers from its own call")
  {
    server.set_call_judge([&](const auto& call) {
      const auto id = call.id;
      const auto& v = call.arguments;
      if(ossia::convert<float>(v) < 3.f)
        server.accept_call(id);
      else
        server.refuse_call(id);
    });
    a.send_binary(osc_bundle({osc_float("/f", 1.f), osc_float("/hit", 1.f), osc_float("/hit", 9.f)}));
    a.send_binary(osc_float("/hit", 2.f));
    settle();
    CHECK(received(b) == list{"/hit 1", "/hit 2"});
    CHECK(applied == 2);
    CHECK(server.calls_refused() == 1);
  }

  SECTION("the judge gets the arguments as written; without one they are clipped")
  {
    hit->set_domain(ossia::make_domain(0.f, 10.f));
    hit->set_bounding(ossia::bounding_mode::CLIP);
    a.send_binary(osc_float("/hit", 20.f));
    settle();
    CHECK(received(b) == list{"/hit 10"});
    std::atomic<float> given{};
    server.set_call_judge([&](const auto& call) {
      const auto id = call.id;
      const auto& v = call.arguments;
      given = ossia::convert<float>(v);
      server.refuse_call(id);
    });
    a.send_binary(osc_float("/hit", 20.f));
    settle();
    CHECK(given == 20.f);
    CHECK(received(b).empty());
  }

  SECTION("a call that waits: applied once accepted, answered once, refused after 5 s")
  {
    std::mutex mutex;
    std::vector<uint64_t> ids;
    server.set_call_judge([&](const auto& call) {
      std::lock_guard lock{mutex};
      ids.push_back(call.id);
    });
    for(float v : {1.f, 2.f, 3.f, 4.f})
      a.send_binary(osc_float("/hit", v));
    a.send_binary(osc_float("/quiet", 5.f));
    settle();
    REQUIRE(ids.size() == 5);
    CHECK(applied == 0);
    CHECK(received(b).empty());
    CHECK(server.accept_call(ids[1]));
    CHECK(!server.accept_call(ids[1]));
    CHECK(!server.refuse_call(ids[1]));
    CHECK(server.accept_call(ids[4]));
    CHECK(applied == 1);
    CHECK(server.refuse_call(ids[2]));
    CHECK(server.calls_refused() == 1);
    std::this_thread::sleep_for(5000ms);
    CHECK(server.calls_refused() == 3);
    CHECK(!server.accept_call(ids[0]));
    settle();
    CHECK(received(b) == list{"/hit 2"});
    CHECK(applied == 1);

    // Its function is gone when it is accepted
    a.send_binary(osc_float("/hit", 6.f));
    settle();
    REQUIRE(ids.size() == 6);
    s.root().remove_child("hit");
    CHECK(!server.accept_call(ids[5]));
    CHECK(server.calls_refused() == 4);
  }

  SECTION("the judge knows the client and the time; it judges the functions it chose")
  {
    std::mutex mutex;
    std::vector<uintptr_t> clients;
    std::vector<std::chrono::steady_clock::time_point> times;
    server.set_call_judge(
        [&](const auto& call) {
      std::lock_guard lock{mutex};
      clients.push_back(call.client);
      times.push_back(call.arrived);
        },
        [&](const ossia::net::parameter_base& p) { return &p == hit; });
    const auto before = std::chrono::steady_clock::now();
    a.send_binary(osc_float("/hit", 1.f));
    settle();
    b.send_binary(osc_float("/hit", 2.f));
    settle();
    a.send_binary(osc_float("/quiet", 5.f)); // not judged: applied
    settle();
    CHECK(applied == 0);
    CHECK(ossia::convert<float>(quiet->value()) == 5.f);
    std::lock_guard lock{mutex};
    REQUIRE(clients.size() == 2);
    CHECK(clients[0] != clients[1]);
    CHECK(before <= times[0]);
    CHECK(times[0] < times[1]);
    const auto x = server.client_endpoint(clients[0]), y = server.client_endpoint(clients[1]);
    CHECK(x.starts_with("127.0.0.1:"));
    CHECK(y.starts_with("127.0.0.1:"));
    CHECK(x != y);
    CHECK(server.client_endpoint(0).empty());
  }

  SECTION("the author left before its call is accepted: it goes to all that listen")
  {
    std::atomic<uint64_t> id{};
    server.set_call_judge([&](const auto& call) { id = call.id; });
    {
      ws_client gone{s.ws};
      REQUIRE(gone.connected());
      gone.send_binary(osc_float("/hit", 1.f));
      settle();
    }
    settle();
    REQUIRE(id != 0);
    ws_client next{s.ws};
    REQUIRE(next.connected());
    next.command("LISTEN", "/hit");
    settle();
    CHECK(server.accept_call(id));
    settle();
    CHECK(received(next) == list{"/hit 1"});
    CHECK(received(b) == list{"/hit 1"});
  }

  SECTION("a client too slow: its calls are left out and counted, it stays connected")
  {
    server.set_calls_queue_limit(0);
    hit->push_value(1.f);
    hit->push_value(2.f);
    s.root().find_child("f")->get_parameter()->push_value(3.f);
    settle();
    CHECK(received(b) == list{"/f 3"});
    CHECK(server.calls_lost() == 4);
    CHECK(http_get(s.ws, "/?PEERS").body.find("\"CALLS_LOST\":2") != std::string::npos);
    server.set_calls_queue_limit(1024);
    hit->push_value(4.f);
    settle();
    CHECK(received(b) == list{"/hit 4"});
    CHECK(server.calls_lost() == 4);
  }
}

namespace
{
// A host that judges writes: it takes the echo of each, as ossia-juce does
struct echo_taker final : ossia::net::protocol_base
{
  std::mutex mutex;
  std::vector<std::pair<float, float>> kept_and_written;
  std::vector<ossia::value> written;
  echo_taker()
      : protocol_base{flags{SupportsMultiplex}}
  {
  }
  bool echo_incoming_message(
      const ossia::net::message_origin_identifier& id, const ossia::net::parameter_base&,
      const ossia::value& v) override
  {
    std::lock_guard lock{mutex};
    written.push_back(id.written ? *id.written : ossia::value{});
    kept_and_written.push_back(
        {ossia::convert<float>(v), id.written ? ossia::convert<float>(*id.written) : -1.f});
    return true;
  }
  bool pull(ossia::net::parameter_base&) override { return false; }
  bool push(const ossia::net::parameter_base&, const ossia::value&) override { return false; }
  bool push_raw(const ossia::net::full_parameter_data&) override { return false; }
  bool observe(ossia::net::parameter_base&, bool) override { return false; }
  bool update(ossia::net::node_base&) override { return false; }
};
}

TEST_CASE("a value reaches the host as the client wrote it", "[written]")
{
  asio s{"written"};
  auto* f = add_float(s.root(), "/f", 0.f);
  f->set_domain(ossia::make_domain(0.f, 1.f));
  f->set_bounding(ossia::bounding_mode::CLIP);
  auto taker = std::make_unique<echo_taker>();
  auto& seen = *taker;
  s.multiplex->expose_to(std::move(taker));
  s.dev->set_echo(true);
  s.start();
  ws_client a{s.ws};
  REQUIRE(a.connected());
  a.send_binary(osc_float("/f", 20.f));
  a.send_binary(osc_float("/f", 0.5f));
  std::this_thread::sleep_for(300ms);
  // As JSON, clipped as over OSC
  a.send_text(R"({"/f": 30.0})");
  std::this_thread::sleep_for(300ms);
  CHECK(ossia::convert<float>(f->value()) == 1.f);
  std::lock_guard lock{seen.mutex};
  REQUIRE(seen.kept_and_written.size() == 3);
  CHECK(seen.kept_and_written[2] == std::pair{1.f, 30.f});
  CHECK(seen.kept_and_written[0] == std::pair{1.f, 20.f});
  CHECK(seen.kept_and_written[1] == std::pair{0.5f, 0.5f});
}

TEST_CASE("the type a client wrote reaches the host too", "[written]")
{
  asio s{"written types"};
  auto* f = add_float(s.root(), "/f", 0.25f);
  auto taker = std::make_unique<echo_taker>();
  auto& seen = *taker;
  s.multiplex->expose_to(std::move(taker));
  s.dev->set_echo(true);
  s.start();
  ws_client a{s.ws};
  REQUIRE(a.connected());
  auto message = [](auto... v) {
    char buffer[256];
    oscpack::OutboundPacketStream p{buffer, sizeof(buffer)};
    p << oscpack::BeginMessage("/f");
    ((p << v), ...);
    p << oscpack::EndMessage();
    return std::string{p.Data(), p.Size()};
  };
  a.send_binary(message(int32_t{1}));
  a.send_binary(message(std::string_view{"loud"}));
  a.send_binary(message(0.5f, std::string_view{"b"}));
  a.send_binary(message());
  std::this_thread::sleep_for(300ms);
  a.send_text(R"({"/f": 1})");
  a.send_text(R"({"/f": "2"})");
  std::this_thread::sleep_for(300ms);
  std::lock_guard lock{seen.mutex};
  REQUIRE(seen.written.size() == 6);
  CHECK(seen.written[0] == ossia::value{1});
  CHECK(seen.written[0].get_type() == ossia::val_type::INT);
  CHECK(seen.written[1] == ossia::value{std::string{"loud"}});
  CHECK(seen.written[2]
        == ossia::value{std::vector<ossia::value>{0.5f, std::string{"b"}}});
  CHECK(seen.written[3].get_type() == ossia::val_type::IMPULSE);
  CHECK(seen.written[4] == ossia::value{1.f});
  CHECK(seen.written[5] == ossia::value{std::string{"2"}});
  CHECK(f->get_value_type() == ossia::val_type::FLOAT);
}

// The network thread applies what clients write while the host describes the
// same nodes on another thread, as ossia-juce does when it mounts a plugin
TEMPLATE_TEST_CASE("the host writes the attributes of a node while clients write to it", "[calls][attributes]", classic, asio)
{
  TestType s{"attributes"};
  auto* hit = add_function(s.root(), "/hit", true);
  auto* f = add_float(s.root(), "/f", 0.f);
  s.dev->set_echo(true);
  s.start();
  ws_client a{s.ws}, b{s.ws};
  REQUIRE(a.connected());
  REQUIRE(b.connected());
  b.command("LISTEN", "/hit");
  b.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  b.take();

  std::atomic_bool stop{};
  std::thread host{[&] {
    // On the attributes themselves: no message to the clients
    auto& x = static_cast<ossia::extended_attributes&>(hit->get_node());
    auto& y = static_cast<ossia::extended_attributes&>(f->get_node());
    while(!stop)
    {
      for(auto* e : {&x, &y})
        for(int i = 0; i < 40; i++)
          ossia::set_attribute(*e, "k" + std::to_string(i), i);
      for(auto* e : {&x, &y})
        for(int i = 0; i < 40; i++)
          ossia::unset_attribute(*e, "k" + std::to_string(i));
    }
  }};
  const auto both = osc_bundle({osc_float("/f", 1.f), osc_float("/hit", 1.f)});
  for(int i = 0; i < 3000; i++)
    a.send_binary(both);
  const auto end = std::chrono::steady_clock::now() + 10s;
  std::size_t calls = 0;
  while(calls < 3000 && std::chrono::steady_clock::now() < end)
  {
    std::this_thread::sleep_for(20ms);
    for(auto& m : received(b))
      calls += m == "/hit 1";
  }
  stop = true;
  host.join();
  CHECK(calls == 3000);

  // What the network thread reads follows what the host sets
  auto& node = hit->get_node();
  CHECK(node.listen_calls() == true);
  ossia::net::set_listen_calls(node, false);
  CHECK(node.listen_calls() == false);
  ossia::net::set_listen_calls(node, std::nullopt);
  CHECK(!node.listen_calls());
}
