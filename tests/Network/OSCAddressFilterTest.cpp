// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// set_osc_address_filter of the asio OSCQuery server: the addresses of an OSC
// packet a client sends, over UDP or in a binary WebSocket frame, are checked
// before any value of it is applied, and one refused address drops the whole
// packet. Loopback.
#include "ReproCommon.hpp"

#include <ossia/network/common/path.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include "include_catch.hpp"

#include <initializer_list>

using namespace repro;

namespace
{
// An OSC bundle, to be applied at once, of the given messages
std::string osc_bundle(std::initializer_list<std::string> messages)
{
  std::string b("#bundle\0", 8);
  const char immediately[8] = {0, 0, 0, 0, 0, 0, 0, 1};
  b.append(immediately, 8);
  for(const auto& m : messages)
  {
    const uint32_t size = htonl(uint32_t(m.size()));
    b.append((const char*)&size, 4);
    b += m;
  }
  return b;
}

struct udp_sender
{
  int fd = int(::socket(AF_INET, SOCK_DGRAM, 0));
  sockaddr_in to{};
  explicit udp_sender(uint16_t port)
  {
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    to.sin_port = htons(port);
  }
  ~udp_sender() { close_socket(fd); }
  void send(const std::string& packet)
  {
    ::sendto(fd, packet.data(), int(packet.size()), 0, (const sockaddr*)&to, sizeof(to));
  }
};

float value_of(ossia::net::parameter_base* p)
{
  return ossia::convert<float>(p->value());
}

// Waits until p holds v, 3 s at most
bool reaches(ossia::net::parameter_base* p, float v)
{
  for(int t = 0; t < 3000; t += 5)
  {
    if(value_of(p) == v)
      return true;
    std::this_thread::sleep_for(5ms);
  }
  return false;
}
}

TEST_CASE("OSC address filter: a packet with a refused address is dropped whole", "[osc-address-filter]")
{
  asio_server s{"filter"};
  auto* a = add_float(s.root(), "/a", 0.f);
  auto* b = add_float(s.root(), "/b", 0.f);
  s.start();
  udp_sender udp{s.osc};

  // Without a filter, as in ossia: a pattern writes every address it matches
  udp.send(osc_float("/*", 5.f));
  REQUIRE(reaches(a, 5.f));
  REQUIRE(reaches(b, 5.f));
  CHECK(s.server->osc_packets_refused() == 0);

  s.server->set_osc_address_filter(
      [](std::string_view address) { return !ossia::traversal::is_pattern(address); });

  // Each packet refused is followed by one accepted on the same way: once the
  // second is applied, the first was read, the server reading a way in order.
  udp.send(osc_float("/a", 1.f));
  REQUIRE(reaches(a, 1.f));
  CHECK(s.server->osc_packets_refused() == 0);

  udp.send(osc_float("/*", 2.f));
  udp.send(osc_float("/a", 11.f));
  REQUIRE(reaches(a, 11.f));
  CHECK(value_of(b) == 5.f);
  CHECK(s.server->osc_packets_refused() == 1);

  // A bundle with one pattern: none of its messages applied, the address
  // before the pattern included
  udp.send(osc_bundle({osc_float("/b", 3.f), osc_float("/a*", 4.f)}));
  udp.send(osc_float("/a", 12.f));
  REQUIRE(reaches(a, 12.f));
  CHECK(value_of(b) == 5.f);
  CHECK(s.server->osc_packets_refused() == 2);

  // A pattern in a bundle within the bundle
  udp.send(osc_bundle({osc_float("/b", 6.f), osc_bundle({osc_float("/{a,b}", 7.f)})}));
  udp.send(osc_float("/a", 13.f));
  REQUIRE(reaches(a, 13.f));
  CHECK(value_of(b) == 5.f);
  CHECK(s.server->osc_packets_refused() == 3);

  // A bundle of addresses: applied whole
  udp.send(osc_bundle({osc_float("/a", 8.f), osc_float("/b", 9.f)}));
  REQUIRE(reaches(a, 8.f));
  REQUIRE(reaches(b, 9.f));
  CHECK(s.server->osc_packets_refused() == 3);

  // A packet whose addresses cannot be read
  udp.send(std::string("/a\0\0,f\0\0\1", 9));
  udp.send(osc_float("/a", 14.f));
  REQUIRE(reaches(a, 14.f));
  CHECK(s.server->osc_packets_refused() == 4);

  // The binary frames of the WebSocket
  {
    ws_client ws{s.ws};
    REQUIRE(ws.connected());
    ws.send_binary(osc_float("/b*", 10.f));
    ws.send_binary(osc_float("/a", 15.f));
    REQUIRE(reaches(a, 15.f));
    CHECK(value_of(b) == 9.f);
    CHECK(s.server->osc_packets_refused() == 5);
    ws.send_binary(osc_bundle({osc_float("/a", 16.f), osc_float("/b", 17.f)}));
    REQUIRE(reaches(a, 16.f));
    REQUIRE(reaches(b, 17.f));
  }

  // The filter taken away: patterns again
  s.server->set_osc_address_filter({});
  udp.send(osc_float("/*", 18.f));
  REQUIRE(reaches(a, 18.f));
  REQUIRE(reaches(b, 18.f));
  CHECK(s.server->osc_packets_refused() == 5);
}

// The filter changed while packets come: what each packet is checked with is
// one filter or the other, never a filter half set. Under ThreadSanitizer,
// the race this case looks for is reported.
TEST_CASE("OSC address filter: changed while packets come", "[osc-address-filter]")
{
  asio_server s{"filter"};
  auto* a = add_float(s.root(), "/a", 0.f);
  s.start();
  udp_sender udp{s.osc};
  std::atomic_bool done{};
  std::thread setter([&] {
    for(int i = 0; !done; i++)
    {
      if(i % 2)
        s.server->set_osc_address_filter([](std::string_view) { return true; });
      else
        s.server->set_osc_address_filter({});
      std::this_thread::sleep_for(1ms);
    }
  });
  for(int i = 1; i <= 300; i++)
  {
    udp.send(osc_float("/a", float(i)));
    if(i % 10 == 0)
      std::this_thread::sleep_for(1ms); // no datagram lost to a full buffer
  }
  const bool last = reaches(a, 300.f);
  done = true;
  setter.join();
  CHECK(last);
  CHECK(s.server->osc_packets_refused() == 0);
}
