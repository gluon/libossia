// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The address the UDP socket of an OSCQuery client (oscquery_mirror_protocol)
// listens on: every address of the machine by default, one address when the
// caller gives it. A client applies any OSC message that reaches its socket:
// bound to 127.0.0.1, it takes none from another machine. Needs an interface
// other than the loopback for the datagram sent to another address.
#include "ReproCommon.hpp"

#include <ossia/network/exceptions.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include "include_catch.hpp"

#include <ifaddrs.h>
#include <net/if.h>

using namespace repro;

namespace
{
// An IPv4 address of this machine that is not the loopback; empty if none
std::string other_address()
{
  std::string found;
  ifaddrs* addrs{};
  if(::getifaddrs(&addrs) != 0)
    return found;
  for(auto a = addrs; a; a = a->ifa_next)
  {
    if(!a->ifa_addr || a->ifa_addr->sa_family != AF_INET)
      continue;
    if((a->ifa_flags & IFF_LOOPBACK) || !(a->ifa_flags & IFF_UP)
       || !(a->ifa_flags & IFF_RUNNING))
      continue;
    char buf[INET_ADDRSTRLEN];
    ::inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr, buf, sizeof(buf));
    found = buf;
    break;
  }
  ::freeifaddrs(addrs);
  return found;
}

void send_float(const std::string& ip, uint16_t port, const std::string& address, float v)
{
  int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(port);
  ::inet_pton(AF_INET, ip.c_str(), &to.sin_addr);
  const auto m = osc_float(address, v);
  ::sendto(fd, m.data(), m.size(), 0, (sockaddr*)&to, sizeof(to));
  ::close(fd);
}

struct listening_client
{
  asio_server server{"listen_address"};
  std::unique_ptr<ossia::net::generic_device> dev;
  ossia::oscquery::oscquery_mirror_protocol* mirror{};
  ossia::net::parameter_base* served{};
  std::atomic<float> last{-1.f};

  explicit listening_client(const std::string& address)
  {
    served = add_float(server.root(), "/f", 0.f);
    server.start();
    auto proto = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
        "ws://127.0.0.1:" + std::to_string(server.ws), free_port(false), address);
    mirror = proto.get();
    dev = std::make_unique<ossia::net::generic_device>(std::move(proto), "listen_address_client");
  }
  bool follow()
  {
    if(!mirror->update(dev->get_root_node()))
      return false;
    for(int t = 0; t < 3000 && !mirror->get_host_info().osc_port; t += 10)
      std::this_thread::sleep_for(10ms);
    auto* node = ossia::net::find_node(dev->get_root_node(), "/f");
    if(!node || !node->get_parameter())
      return false;
    node->get_parameter()->add_callback(
        [this](const ossia::value& v) { last = ossia::convert<float>(v); });
    std::this_thread::sleep_for(500ms);
    return true;
  }
  // Whether the client gets `v` within `ms` after `send`
  template <typename Send>
  bool gets(float v, int ms, Send&& send)
  {
    send();
    for(int t = 0; t < ms / 10 && last != v; t++)
      std::this_thread::sleep_for(10ms);
    return last == v;
  }
};
}

// Bound to 127.0.0.1: the connection to a server of this machine works, the
// values followed arrive, a datagram sent to the loopback arrives, and a
// datagram sent to another address of the machine does not. By default (no
// address given), that last datagram arrives: the socket listens everywhere.
TEST_CASE("Mirror: the address its UDP socket listens on", "[mirror-listen-address]")
{
  const std::string other = other_address();

  bool everywhere_other = false;
  {
    listening_client c{""};
    REQUIRE(c.follow());
    const uint16_t port = uint16_t(c.mirror->get_local_osc_port());
    REQUIRE(port != 0);
    CHECK(c.gets(0.25f, 2000, [&] { c.served->push_value(0.25f); }));
    CHECK(c.gets(0.5f, 2000, [&] { send_float("127.0.0.1", port, "/f", 0.5f); }));
    if(!other.empty())
      everywhere_other = c.gets(0.75f, 2000, [&] { send_float(other, port, "/f", 0.75f); });
  }

  listening_client c{"127.0.0.1"};
  REQUIRE(c.follow());
  const uint16_t port = uint16_t(c.mirror->get_local_osc_port());
  REQUIRE(port != 0);
  const bool from_server = c.gets(0.25f, 2000, [&] { c.served->push_value(0.25f); });
  const bool to_loopback
      = c.gets(0.5f, 2000, [&] { send_float("127.0.0.1", port, "/f", 0.5f); });
  bool to_other = false;
  if(!other.empty())
    to_other = c.gets(0.75f, 1000, [&] { send_float(other, port, "/f", 0.75f); });
  // The client still writes to the server from that socket
  auto* p = ossia::net::find_node(c.dev->get_root_node(), "/f")->get_parameter();
  p->push_value(0.9f);
  for(int t = 0; t < 200 && ossia::convert<float>(c.served->value()) != 0.9f; t++)
    std::this_thread::sleep_for(10ms);
  const float written = ossia::convert<float>(c.served->value());

  std::printf(
      "mirror-listen-address: bound to 127.0.0.1, port %d: value of the server %s, datagram to "
      "127.0.0.1 %s, datagram to %s %s, write to the server %g; bound to every address: "
      "datagram to %s %s\n",
      int(port), from_server ? "received" : "not received",
      to_loopback ? "received" : "not received", other.empty() ? "(no other address)" : other.c_str(),
      to_other ? "received" : "not received", written,
      other.empty() ? "(no other address)" : other.c_str(),
      everywhere_other ? "received" : "not received");
  CHECK(from_server);
  CHECK(to_loopback);
  CHECK(written == 0.9f);
  if(other.empty())
    SKIP("no interface other than the loopback: the datagram to another address was not sent");
  if(!everywhere_other)
    SKIP("a datagram to " << other << " does not reach a socket bound to every address here: "
                             "nothing to compare with");
  CHECK(!to_other);
}

// An address this machine does not have: connect() fails, at once.
TEST_CASE("Mirror: an address it cannot listen on", "[mirror-listen-address-unknown]")
{
  asio_server server{"listen_unknown"};
  add_float(server.root(), "/f", 0.f);
  server.start();
  const auto t0 = std::chrono::steady_clock::now();
  bool threw = false;
  std::string what;
  try
  {
    // 203.0.113.0/24 is reserved for documentation: no interface has it
    ossia::net::generic_device client{
        std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
            "ws://127.0.0.1:" + std::to_string(server.ws), free_port(false), "203.0.113.7"),
        "listen_unknown_client"};
    client.get_protocol().update(client.get_root_node());
  }
  catch(const std::exception& e)
  {
    threw = true;
    what = e.what();
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::printf("mirror-listen-address-unknown: 203.0.113.7: %s after %lld ms: %s\n",
              threw ? "an exception" : "no exception", (long long)ms, what.c_str());
  CHECK(threw);
  CHECK(ms < 2000);
}
