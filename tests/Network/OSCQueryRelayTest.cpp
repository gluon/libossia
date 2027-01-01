// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// A bundle that a client writes stays a bundle for the others (spec/, R11):
// what the frames of spec/ do not see of it. How it is cut, a critical value
// in it, one value left for a client, the order with what the host sends, and
// two clients that write at once. The two servers. Loopback.
#include "ReproCommon.hpp"

#include "include_catch.hpp"

#include <map>
#include <string>
#include <vector>

using namespace repro;

namespace
{
std::string osc_bundle(const std::vector<std::string>& messages, unsigned char tag = 1)
{
  std::string b("#bundle\0\0\0\0\0\0\0\0", 15);
  b += char(tag);
  for(const auto& m : messages)
  {
    const uint32_t size = htonl(uint32_t(m.size()));
    b.append((const char*)&size, 4);
    b += m;
  }
  return b;
}

struct packet
{
  bool bundle{};
  std::size_t size{};
  std::vector<osc_message> messages;
};
std::string shown(const std::vector<packet>& all)
{
  std::string s;
  for(auto& p : all)
  {
    s += p.bundle ? "[" : "(";
    for(auto& m : p.messages)
      s += m.address + " " + std::to_string(m.value) + ", ";
    s += p.bundle ? "] " : ") ";
  }
  return s;
}

std::vector<packet> packets(ws_client& c)
{
  std::vector<packet> out;
  for(auto& f : c.take())
    if(!f.text)
    {
      packet p;
      p.bundle = f.data.compare(0, 7, "#bundle") == 0;
      p.size = f.data.size();
      if(p.bundle)
        CHECK(f.data.substr(8, 8) == std::string("\0\0\0\0\0\0\0\1", 8));
      decode_osc(f.data.data(), f.data.size(), p.messages);
      out.push_back(std::move(p));
    }
  return out;
}

struct classic : api_server
{
  using api_server::api_server;
  void start() { }
  ossia::net::device_base& device() { return *dev; }
};
struct asio : asio_server
{
  using asio_server::asio_server;
  ossia::net::device_base& device() { return *dev; }
};
}

TEMPLATE_TEST_CASE("a client's bundle is relayed in one bundle", "[relay]", classic, asio)
{
  TestType s{"relay"};
  s.device().set_echo(true);
  std::vector<ossia::net::parameter_base*> p;
  for(int i = 0; i < 100; i++)
    p.push_back(add_float(s.root(), "/p" + std::to_string(i), 0.f));
  ossia::try_setup_parameter("impulse", ossia::net::create_node(s.root(), "/go"));
  auto address = [](int i) { return "/p" + std::to_string(i); };
  s.start();
  ws_client writer{s.ws}, all{s.ws}, one{s.ws};
  REQUIRE(writer.connected());
  REQUIRE(all.connected());
  REQUIRE(one.connected());
  for(int i = 0; i < 100; i++)
  {
    all.command("LISTEN", address(i));
    writer.command("LISTEN", address(i));
  }
  one.command("LISTEN", address(1));
  all.command("LISTEN", "/go");
  std::this_thread::sleep_for(300ms);
  auto clear = [&] { writer.take(); all.take(); one.take(); };
  clear();

  SECTION("whole, its time tag not relayed, one value alone without a bundle")
  {
    writer.send_binary(osc_bundle({osc_float("/p0", 1.f), osc_float("/p1", 2.f), osc_float("/p2", 3.f)}, 9));
    std::this_thread::sleep_for(300ms);
    auto got = packets(all);
    INFO(shown(got));
    REQUIRE(got.size() == 1);
    CHECK(got[0].bundle);
    REQUIRE(got[0].messages.size() == 3);
    CHECK(got[0].messages[0].address == "/p0");
    CHECK(got[0].messages[2].value == 3.f);
    auto alone = packets(one);
    REQUIRE(alone.size() == 1);
    CHECK(!alone[0].bundle);
    CHECK(alone[0].messages[0].value == 2.f);
    CHECK(packets(writer).empty());
  }

  SECTION("an impulse keeps the form it has when it is relayed alone: no type tag")
  {
    const std::string alone{"/go\0,\0\0\0", 8}, tagged{"/go\0,I\0\0", 8};
    writer.send_binary(tagged);
    std::this_thread::sleep_for(300ms);
    writer.send_binary(osc_bundle({tagged, osc_float("/p0", 1.f)}));
    std::this_thread::sleep_for(300ms);
    std::vector<std::string> got;
    for(auto& f : all.take())
      if(!f.text)
        got.push_back(f.data);
    REQUIRE(got.size() == 2);
    CHECK(got[0] == alone);
    CHECK(got[1] == osc_bundle({alone, osc_float("/p0", 1.f)}));
  }

  SECTION("a bundle in a bundle: one bundle, in order")
  {
    writer.send_binary(osc_bundle(
        {osc_float("/p0", 1.f), osc_bundle({osc_float("/p1", 2.f), osc_float("/p2", 3.f)}),
         osc_float("/p3", 4.f)}));
    std::this_thread::sleep_for(300ms);
    auto got = packets(all);
    INFO(shown(got));
    REQUIRE(got.size() == 1);
    REQUIRE(got[0].messages.size() == 4);
    for(int i = 0; i < 4; i++)
      CHECK(got[0].messages[i].value == float(i + 1));
  }

  SECTION("two values of one parameter: both, in order")
  {
    writer.send_binary(osc_bundle({osc_float("/p0", 1.f), osc_float("/p1", 2.f), osc_float("/p0", 3.f)}));
    std::this_thread::sleep_for(300ms);
    auto got = packets(all);
    INFO(shown(got));
    REQUIRE(got.size() == 1);
    REQUIRE(got[0].messages.size() == 3);
    CHECK(got[0].messages[0].value == 1.f);
    CHECK(got[0].messages[2].value == 3.f);
  }

  SECTION("a long one leaves in several of at most 1400 bytes, in order")
  {
    std::vector<std::string> m;
    for(int i = 0; i < 100; i++)
      m.push_back(osc_float(address(i), float(i)));
    writer.send_binary(osc_bundle(m));
    std::this_thread::sleep_for(500ms);
    auto got = packets(all);
    CHECK(got.size() == 2);
    int n = 0;
    for(auto& b : got)
    {
      CHECK(b.bundle);
      CHECK(b.size <= 1400);
      for(auto& v : b.messages)
        CHECK(v.value == float(n++));
    }
    CHECK(n == 100);
  }

  SECTION("what the host sends meanwhile leaves after what it follows")
  {
    // The host answers /p1 by setting /p0: the last value of /p0 is its own
    p[1]->add_callback([&](const ossia::value&) { p[0]->push_value(0.5f); });
    writer.send_binary(osc_bundle({osc_float("/p0", 1.f), osc_float("/p1", 2.f), osc_float("/p2", 3.f)}));
    std::this_thread::sleep_for(300ms);
    auto got = packets(all);
    INFO(shown(got));
    float last = -1.f;
    int n = 0;
    for(auto& b : got)
      for(auto& v : b.messages)
      {
        n++;
        if(v.address == "/p0")
          last = v.value;
      }
    CHECK(n == 4);
    CHECK(last == 0.5f);
    CHECK(ossia::convert<float>(p[0]->value()) == 0.5f);
  }

  SECTION("two clients that write at once: each listener ends on the value held")
  {
    ws_client other{s.ws};
    REQUIRE(other.connected());
    auto write = [&](ws_client& c, float from) {
      for(int i = 0; i < 300; i++)
        c.send_binary(osc_bundle({osc_float("/p0", from + i), osc_float("/p1", from + i), osc_float("/p2", from + i)}));
    };
    std::thread t{[&] { write(other, 1000.f); }};
    write(writer, 2000.f);
    t.join();
    std::this_thread::sleep_for(700ms);
    std::map<std::string, float> last;
    int n = 0;
    for(auto& b : packets(all))
      for(auto& v : b.messages)
      {
        last[v.address] = v.value;
        n++;
      }
    CHECK(n == 1800);
    for(int i = 0; i < 3; i++)
      CHECK(last[address(i)] == ossia::convert<float>(p[i]->value()));
  }
}

TEMPLATE_TEST_CASE("a client's bundle over UDP", "[relay]", classic, asio)
{
  TestType s{"relay"};
  s.device().set_echo(true);
  auto* a = add_float(s.root(), "/a", 0.f);
  auto* b = add_float(s.root(), "/b", 0.f);
  s.start();
  ws_client writer{s.ws}, streams{s.ws};
  REQUIRE(writer.connected());
  REQUIRE(streams.connected());
  const auto port = free_port(false);
  udp_sink sink{port};
  streams.send_text("{\"COMMAND\":\"START_OSC_STREAMING\",\"DATA\":{\"LOCAL_SERVER_PORT\":" + std::to_string(port)
                    + ",\"LOCAL_SENDER_PORT\":0}}");
  streams.command("LISTEN", "/a");
  streams.command("LISTEN", "/b");
  std::this_thread::sleep_for(300ms);
  streams.take();
  sink.clear();

  writer.send_binary(osc_bundle({osc_float("/a", 1.f), osc_float("/b", 2.f)}));
  REQUIRE(sink.wait_messages(2, 2000));
  CHECK(sink.datagrams.size() == 1);
  CHECK(packets(streams).empty());

  // One critical value: the whole bundle goes over the WebSocket, in order
  b->set_critical(true);
  sink.clear();
  writer.send_binary(osc_bundle({osc_float("/a", 3.f), osc_float("/b", 4.f)}));
  std::this_thread::sleep_for(300ms);
  auto got = packets(streams);
  INFO(shown(got));
  REQUIRE(got.size() == 1);
  CHECK(got[0].messages.size() == 2);
  CHECK(sink.datagrams.size() == 0);
  (void)a;
}
