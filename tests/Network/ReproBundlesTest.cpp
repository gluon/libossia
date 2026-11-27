// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// OSC bundles on the way out of an OSCQuery client (mirror) and of an
// OSCQuery server exposed through a multiplex, as ossia.device does.
// The server below gives its UDP port to a sink: what a mirror sends over UDP
// is read datagram by datagram. Build with OSSIA_DNSSD=OFF to keep the asio
// server off mDNS. Loopback.
#include "ReproCommon.hpp"

#include <ossia/network/base/bundle.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/oscquery/detail/json_writer.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include "include_catch.hpp"

#include <span>

using namespace repro;

namespace
{
// An asio OSCQuery server under a multiplex, with `leaves` float parameters
// /load/p<i>; its OSC port is the port of `sink`.
struct sink_server
{
  ossia::net::network_context_ptr ctx = ossia::net::create_network_context();
  ossia::net::multiplex_protocol* multiplex{};
  std::unique_ptr<ossia::net::generic_device> dev;
  uint16_t osc = free_port(false);
  uint16_t ws = free_port(true);
  udp_sink sink{osc};
  std::thread net;

  explicit sink_server(int leaves)
  {
    auto mp = std::make_unique<ossia::net::multiplex_protocol>();
    multiplex = mp.get();
    dev = std::make_unique<ossia::net::generic_device>(std::move(mp), "bundles");
    for(int i = 0; i < leaves; i++)
    {
      auto& n = ossia::net::create_node(dev->get_root_node(), "/load/p" + std::to_string(i));
      ossia::try_setup_parameter("float", n)->set_domain(ossia::make_domain(0.f, 1000000.f));
    }
    multiplex->expose_to(std::make_unique<ossia::oscquery_asio::oscquery_server_protocol_base>(
        ctx,
        std::vector<ossia::net::osc_server_configuration>{
            ossia::net::udp_server_configuration{{{"0.0.0.0"}, osc}}},
        ws, false));
    net = std::thread([this] { ctx->run(); });
    std::this_thread::sleep_for(200ms);
  }
  ~sink_server()
  {
    ossia::net::stop_network_context(*ctx);
    net.join();
  }
  std::string url() const { return "ws://127.0.0.1:" + std::to_string(ws); }
  ossia::net::parameter_base* param(int i)
  {
    return ossia::net::find_node(dev->get_root_node(), "/load/p" + std::to_string(i))->get_parameter();
  }
};

// A mirror sends its values over UDP from the moment it has read the HOST_INFO
// of the server, over the WebSocket before: a case that reads the UDP port of
// the server waits for it
void wait_host_info(ossia::net::generic_device& client)
{
  auto& m = static_cast<ossia::oscquery::oscquery_mirror_protocol&>(client.get_protocol());
  for(int t = 0; t < 3000 && !m.get_host_info().osc_port; t += 10)
    std::this_thread::sleep_for(10ms);
  std::this_thread::sleep_for(100ms); // its sender comes right after
}
}

// The mirror's push_bundle sends the values of many parameters in OSC
// bundles: over UDP, no datagram above 1400 bytes.
TEST_CASE("Mirror: push_bundle sends the values", "[mirror-push-bundle]")
{
  const int n = 3000;
  sink_server server{n};
  auto client = std::make_shared<ossia::net::generic_device>(
      std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(server.url(), free_port(false)), "bundles");
  REQUIRE(client->get_protocol().update(client->get_root_node()));
  wait_host_info(*client);
  std::vector<const ossia::net::parameter_base*> params;
  for(int i = 0; i < n; i++)
  {
    auto* p = ossia::net::find_node(client->get_root_node(), "/load/p" + std::to_string(i))->get_parameter();
    p->set_value(ossia::value(float(i)));
    params.push_back(p);
  }
  server.sink.clear();
  const bool sent = client->get_protocol().push_bundle(params);
  const bool all = server.sink.wait_messages(n, 3000);
  std::lock_guard lock{server.sink.mutex};
  std::size_t largest = 0;
  for(auto size : server.sink.datagrams)
    largest = std::max(largest, size);
  // Every datagram leaves from the port the client declared to the server
  // (LOCAL_SERVER_PORT of START_OSC_STREAMING, OSC_PORT of ?PEERS)
  int declared = 0;
  {
    const auto peers = http_get(server.ws, "/?PEERS").body;
    if(const auto at = peers.find("\"OSC_PORT\":"); at != std::string::npos)
      declared = std::atoi(peers.c_str() + at + 11);
  }
  std::size_t elsewhere = 0;
  for(auto port : server.sink.sources)
    if(port != declared)
      elsewhere++;
  std::printf("mirror-push-bundle: push_bundle returned %d; %zu message(s) in %zu datagram(s), largest %zu bytes; "
              "%zu datagram(s) from another port than %d, the one declared\n",
              int(sent), server.sink.messages.size(), server.sink.datagrams.size(), largest, elsewhere, declared);
  CHECK(sent);
  CHECK(all);
  CHECK(largest <= 1400);
  CHECK(declared > 0);
  CHECK(elsewhere == 0);
}

// A server exposed through a multiplex (ossia.device) sends a bundle of
// values as one OSC bundle to a client, not one datagram per value.
TEST_CASE("Multiplex: push_bundle reaches the exposed server", "[multiplex-push-bundle]")
{
  const int n = 40;
  sink_server server{n};
  udp_sink client_sink{free_port(false)};
  ws_client client{server.ws};
  REQUIRE(client.connected());
  auto stream = ossia::oscquery::json_writer::start_osc_streaming(client_sink.port(), 0);
  client.send_text(std::string(stream.GetString(), stream.GetSize()));
  for(int i = 0; i < n; i++)
    client.command("LISTEN", "/load/p" + std::to_string(i));
  std::this_thread::sleep_for(500ms);

  std::vector<const ossia::net::parameter_base*> params;
  for(int i = 0; i < n; i++)
  {
    server.param(i)->set_value(ossia::value(float(i)));
    params.push_back(server.param(i));
  }
  client_sink.clear();
  server.dev->get_protocol().push_bundle(params);
  const bool all = client_sink.wait_messages(n, 3000);
  std::lock_guard lock{client_sink.mutex};
  std::printf("multiplex-push-bundle: %zu message(s) in %zu datagram(s)\n", client_sink.messages.size(),
              client_sink.datagrams.size());
  CHECK(all);
  CHECK(client_sink.datagrams.size() == 1);
}

// Three values of one parameter in one push_bundle of bundle_element: one
// bundle, the three messages in order.
TEST_CASE("Mirror: values of one parameter in one bundle", "[repeated-parameter-bundle]")
{
  sink_server server{1};
  auto client = std::make_shared<ossia::net::generic_device>(
      std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(server.url(), free_port(false)), "bundles");
  REQUIRE(client->get_protocol().update(client->get_root_node()));
  wait_host_info(*client);
  auto* p0 = ossia::net::find_node(client->get_root_node(), "/load/p0")->get_parameter();
  std::vector<ossia::bundle_element> elements{{p0, 1.f}, {p0, 2.f}, {p0, 3.f}};
  server.sink.clear();
  const bool sent = client->get_protocol().push_bundle(std::span<ossia::bundle_element>(elements));
  server.sink.wait_messages(3, 3000);
  std::this_thread::sleep_for(200ms);
  std::lock_guard lock{server.sink.mutex};
  std::string order;
  for(auto& m : server.sink.messages)
    order += std::to_string(int(m.value)) + " ";
  std::printf("repeated-parameter-bundle: push_bundle returned %d; %zu message(s) (%s) in %zu datagram(s)\n",
              int(sent), server.sink.messages.size(), order.c_str(), server.sink.datagrams.size());
  CHECK(server.sink.messages.size() == 3);
  CHECK(order == "1 2 3 ");
  CHECK(server.sink.datagrams.size() == 1);
}

// The same through a server, as the C API and ossia.device send the values of
// a tick:
// three values of one parameter in one push_bundle of bundle_element reach a
// client that listens to it in one bundle, in order, and none reaches a
// client that does not.
TEST_CASE("Server: values of one parameter in one bundle", "[server-values-bundle]")
{
  sink_server server{1};
  udp_sink listening{free_port(false)}, quiet{free_port(false)};
  ws_client listener{server.ws}, other{server.ws};
  REQUIRE(listener.connected());
  REQUIRE(other.connected());
  auto stream = [](ws_client& c, udp_sink& s) {
    auto text = ossia::oscquery::json_writer::start_osc_streaming(s.port(), 0);
    c.send_text(std::string(text.GetString(), text.GetSize()));
  };
  stream(listener, listening);
  stream(other, quiet);
  listener.command("LISTEN", "/load/p0");
  std::this_thread::sleep_for(500ms);

  std::vector<ossia::bundle_element> elements{
      {server.param(0), 1.f}, {server.param(0), 2.f}, {server.param(0), 3.f}};
  listening.clear();
  quiet.clear();
  ossia::net::protocol_base* asio{};
  server.multiplex->for_each_protocol([&](ossia::net::protocol_base& p) {
    if(dynamic_cast<ossia::oscquery_asio::oscquery_server_protocol_base*>(&p))
      asio = &p;
  });
  REQUIRE(asio);
  const bool sent = asio->push_bundle(std::span<ossia::bundle_element>(elements));
  listening.wait_messages(3, 3000);
  std::this_thread::sleep_for(200ms);
  std::lock_guard lock{listening.mutex};
  std::lock_guard lock_quiet{quiet.mutex};
  std::string order;
  for(auto& m : listening.messages)
    order += std::to_string(int(m.value)) + " ";
  std::printf("server-values-bundle: push_bundle returned %d; the listening client got %zu message(s) (%s) in %zu datagram(s), the other %zu\n",
              int(sent), listening.messages.size(), order.c_str(), listening.datagrams.size(),
              quiet.messages.size());
  CHECK(sent);
  CHECK(order == "1 2 3 ");
  CHECK(listening.datagrams.size() == 1);
  CHECK(quiet.messages.empty());
}

namespace
{
// Either server with `leaves` float parameters /load/p<i>, and a client that
// streams to `sink` and listens to them all.
struct bundle_server
{
  std::unique_ptr<api_server> api;
  std::unique_ptr<asio_server> asio;
  udp_sink sink{0};
  std::unique_ptr<ws_client> client;

  bundle_server(bool use_asio, int leaves)
  {
    auto build = [&](ossia::net::node_base& root) {
      for(int i = 0; i < leaves; i++)
        add_float(root, "/load/p" + std::to_string(i), 0.f);
    };
    if(use_asio)
    {
      asio = std::make_unique<asio_server>("bundles");
      build(asio->root());
      asio->start();
    }
    else
    {
      api = std::make_unique<api_server>("bundles");
      build(api->root());
    }
    client = std::make_unique<ws_client>(ws());
    auto stream = ossia::oscquery::json_writer::start_osc_streaming(sink.port(), 0);
    client->send_text(std::string(stream.GetString(), stream.GetSize()));
    for(int i = 0; i < leaves; i++)
      client->command("LISTEN", "/load/p" + std::to_string(i));
    std::this_thread::sleep_for(500ms);
    sink.clear();
  }
  uint16_t ws() const { return api ? api->ws : asio->ws; }
  ossia::net::generic_device& dev() { return api ? *api->dev : *asio->dev; }
  // The OSCQuery server itself, not the multiplex that holds the asio one
  ossia::net::protocol_base& server()
  {
    if(api)
      return api->dev->get_protocol();
    return *asio->server;
  }
  ossia::net::parameter_base* param(int i)
  {
    return ossia::net::find_node(dev().get_root_node(), "/load/p" + std::to_string(i))
        ->get_parameter();
  }
  const char* name() const { return api ? "C API server" : "asio server"; }
};
}

// The four ways a server is given a bundle send it, on both servers: the
// server of the C API returned true for two of them and sent nothing, and
// sent the two others one value per datagram.
TEST_CASE("Server: every push of a bundle sends one bundle, on both servers", "[server-bundles]")
{
  const bool use_asio = GENERATE(false, true);
  const int n = 40;
  bundle_server s{use_asio, n};
  REQUIRE(s.client->connected());

  std::vector<const ossia::net::parameter_base*> params;
  std::vector<ossia::net::full_parameter_data> raw;
  for(int i = 0; i < n; i++)
  {
    s.param(i)->set_value(ossia::value(float(i)));
    params.push_back(s.param(i));
    ossia::net::full_parameter_data d{"/load/p" + std::to_string(i)};
    d.set_value(float(i));
    raw.push_back(d);
  }
  auto sent = [&](const char* what, int expected) {
    const bool all = s.sink.wait_messages(expected, 2000);
    std::this_thread::sleep_for(100ms);
    std::lock_guard lock{s.sink.mutex};
    const auto messages = s.sink.messages.size(), datagrams = s.sink.datagrams.size();
    std::printf("server-bundles: %s: %s: %zu message(s) in %zu datagram(s)\n", s.name(), what,
                messages, datagrams);
    CHECK(all);
    CHECK(messages == std::size_t(expected));
    CHECK(datagrams == 1);
  };

  CHECK(s.server().push_bundle(params));
  sent("push_bundle of parameters", n);
  s.sink.clear();

  CHECK(s.server().push_raw_bundle(raw));
  sent("push_raw_bundle", n);
  s.sink.clear();

  std::vector<ossia::bundle_element> elements{
      {s.param(0), 1.f}, {s.param(0), 2.f}, {s.param(0), 3.f}};
  CHECK(s.server().push_bundle(std::span<ossia::bundle_element>(elements)));
  sent("push_bundle of values", 3);
  s.sink.clear();

  CHECK(s.server().push_bundle_bounded(std::span<ossia::bundle_element>(elements)));
  sent("push_bundle_bounded", 3);
}

// A bundle of many parameters leaves in datagrams of at most 1400 bytes,
// whichever way the server is given it: one datagram of all of them is cut
// by the network, or refused by the system past 65507 bytes.
TEST_CASE("Server: a large bundle of parameters is split under an Ethernet MTU", "[server-bundle-split]")
{
  const bool use_asio = GENERATE(false, true);
  const int n = 400;
  bundle_server s{use_asio, n};
  REQUIRE(s.client->connected());
  std::vector<const ossia::net::parameter_base*> params;
  std::vector<ossia::net::full_parameter_data> raw;
  for(int i = 0; i < n; i++)
  {
    s.param(i)->set_value(ossia::value(float(i)));
    params.push_back(s.param(i));
    ossia::net::full_parameter_data d{"/load/p" + std::to_string(i)};
    d.set_value(float(i));
    raw.push_back(d);
  }
  auto sent = [&](const char* what) {
    const bool all = s.sink.wait_messages(n, 3000);
    std::this_thread::sleep_for(100ms);
    std::lock_guard lock{s.sink.mutex};
    std::size_t largest = 0;
    for(auto d : s.sink.datagrams)
      largest = std::max(largest, d);
    std::printf("server-bundle-split: %s: %s: %zu message(s) in %zu datagram(s), the largest of %zu bytes\n",
                s.name(), what, s.sink.messages.size(), s.sink.datagrams.size(), largest);
    CHECK(all);
    CHECK(s.sink.messages.size() == std::size_t(n));
    CHECK(largest <= 1400);
    CHECK(largest > 1000); // and not one value per datagram
  };
  s.server().push_bundle(params);
  sent("push_bundle of parameters");
  s.sink.clear();
  s.server().push_raw_bundle(raw);
  sent("push_raw_bundle");
}

// A server that does not arbitrate (its crossing window is off). The
// application sets a value and sends it in a bundle at the end of its tick;
// in between a value of the server is applied. The two crossed, though the
// client had written nothing when the server's value came: the client reads
// the value again, and both end on the same one.
TEST_CASE("Mirror: a value sent in a bundle after the server's crossed it", "[bundle-crossing]")
{
  asio_server s{"bundle_crossing"};
  auto* sp = add_float(s.root(), "/f", 0.f);
  s.start();
  s.server->set_crossing_window(0ms);
  auto client = std::make_shared<ossia::net::generic_device>(
      std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
          "ws://127.0.0.1:" + std::to_string(s.ws), 0, "127.0.0.1"),
      "bundle_crossing");
  REQUIRE(client->get_protocol().update(client->get_root_node()));
  wait_host_info(*client);
  auto* cp = ossia::net::find_node(client->get_root_node(), "/f")->get_parameter();
  cp->add_callback([](const ossia::value&) {});
  std::this_thread::sleep_for(1500ms); // the reads that follow the LISTEN are over

  int diverged = 0;
  for(int i = 0; i < 5; i++)
  {
    const float mine = 100.f + i, theirs = 200.f + i;
    cp->set_value_quiet(mine);  // the application sets its value
    sp->push_value(theirs);     // the server's arrives before the tick ends
    for(int t = 0; t < 400 && ossia::convert<float>(cp->value()) != theirs; t++)
      std::this_thread::sleep_for(5ms);
    std::vector<ossia::bundle_element> elements{{cp, mine}};
    client->get_protocol().push_bundle(std::span<ossia::bundle_element>(elements));
    std::this_thread::sleep_for(700ms);
    const float c = ossia::convert<float>(cp->value()), v = ossia::convert<float>(sp->value());
    std::printf("bundle-crossing: client set %g, server sent %g, bundle left: client holds %g, server %g\n",
                mine, theirs, c, v);
    if(c != v)
      diverged++;
  }
  CHECK(diverged == 0);
}
