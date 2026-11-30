// This is an open source non-commercial project. Dear PVS-Studio, please check it.
// PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
// set_apply_access on the two OSCQuery servers: with it, what a client writes
// to a read-only parameter is ignored, and the value of a write-only parameter
// is read by no client; without it, clients write and read every parameter.
#include "ReproCommon.hpp"
#include "include_catch.hpp"

#include <ossia/network/value/value_conversion.hpp>

#include <boost/asio/ip/udp.hpp>

#include <functional>

using namespace ossia;
using namespace ossia::net;
using namespace std::chrono_literals;

namespace
{
void send_udp(uint16_t port, const std::string& data)
{
  boost::asio::io_context ctx;
  boost::asio::ip::udp::socket sock{ctx, boost::asio::ip::udp::v4()};
  sock.send_to(
      boost::asio::buffer(data),
      {boost::asio::ip::make_address("127.0.0.1"), (unsigned short)port});
}

bool wait_for(const std::function<bool()>& f, std::chrono::milliseconds d = 2000ms)
{
  for(auto end = std::chrono::steady_clock::now() + d;
      std::chrono::steady_clock::now() < end; std::this_thread::sleep_for(10ms))
    if(f())
      return true;
  return f();
}

float value_of(parameter_base& p)
{
  return ossia::convert<float>(p.value());
}

struct parameters
{
  parameter_base* ro{};
  parameter_base* rw{};
  parameter_base* so{};
};

// /ro is read-only, /so write-only, /rw both
parameters make_parameters(node_base& root)
{
  parameters p;
  p.ro = repro::add_float(root, "/ro", 0.5f);
  p.rw = repro::add_float(root, "/rw", 0.f);
  p.so = repro::add_float(root, "/so", 0.25f);
  p.ro->set_access(access_mode::GET);
  p.so->set_access(access_mode::SET);
  return p;
}

// Each way in is checked by writing /ro then /rw the same way: once /rw has
// its value, /ro had its chance.
void access(const parameters& p, uint16_t osc_port, uint16_t ws_port, bool applied)
{
  repro::ws_client c{ws_port};
  REQUIRE(c.connected());

  int n = 1;
  auto written = [&](const std::function<void(const std::string&, float)>& write) {
    const float value = 10.f * n++;
    write("/ro", value + 1.f);
    write("/rw", value);
    REQUIRE(wait_for([&] { return value_of(*p.rw) == value; }));
    std::this_thread::sleep_for(50ms);
    if(applied)
      CHECK(value_of(*p.ro) == 0.5f);
    else
      CHECK(value_of(*p.ro) == value + 1.f);
  };
  // OSC over UDP, OSC over WebSocket, JSON over WebSocket
  written([&](auto& a, float f) { send_udp(osc_port, repro::osc_float(a, f)); });
  written([&](auto& a, float f) { c.send_binary(repro::osc_float(a, f)); });
  written([&](auto& a, float f) {
    c.send_text("{\"" + a + "\":" + std::to_string(f) + "}");
  });

  // A write-only parameter can be written; its value is read, by a query or
  // in the tree, only without the option
  send_udp(osc_port, repro::osc_float("/so", 3.f));
  REQUIRE(wait_for([&] { return value_of(*p.so) == 3.f; }));
  auto query = repro::http_get(ws_port, "/so?VALUE");
  auto tree = repro::http_get(ws_port, "/so");
  INFO(query.body);
  INFO(tree.body);
  if(applied)
  {
    CHECK(query.body.find("VALUE") == std::string::npos);
    CHECK(tree.body.find("\"VALUE\"") == std::string::npos);
  }
  else
  {
    CHECK(query.body.find("VALUE") != std::string::npos);
    CHECK(tree.body.find("\"VALUE\"") != std::string::npos);
  }
  CHECK(repro::http_get(ws_port, "/ro?VALUE").body.find("VALUE") != std::string::npos);
}

void oscquery_server(bool applied)
{
  repro::api_server s{"access"};
  auto& proto
      = static_cast<ossia::oscquery::oscquery_server_protocol&>(s.dev->get_protocol());
  // On by default in this fork
  CHECK(proto.get_apply_access());
  auto p = make_parameters(s.root());
  proto.set_apply_access(applied);
  access(p, s.osc, s.ws, applied);
}

void asio_server(bool applied)
{
  repro::asio_server s{"access_asio"};
  auto p = make_parameters(s.root());
  s.start();
  CHECK(s.server->get_apply_access());
  s.server->set_apply_access(applied);
  access(p, s.osc, s.ws, applied);
}
}

TEST_CASE("test_oscquery_access_off", "[oscquery]")
{
  // As in ossia: every client writes and reads every parameter
  oscquery_server(false);
  asio_server(false);
}

TEST_CASE("test_oscquery_access_applied", "[oscquery]")
{
  oscquery_server(true);
  asio_server(true);
}
