// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// What the OSCQuery servers send and accept over the WebSocket. Both servers
// where it applies: the one of the C API (oscquery::oscquery_server_protocol,
// zeroconf disabled) and the one of an ossia.device in Max
// (oscquery_asio::oscquery_server_protocol under a multiplex; build with
// OSSIA_DNSSD=OFF to keep it off mDNS). Loopback.
#include "ReproCommon.hpp"

#include <ossia/detail/json.hpp>
#include <ossia/network/base/node_attributes.hpp>
#include <ossia/network/exceptions.hpp>
#include <ossia/network/oscquery/detail/json_parser.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/sockets/websocket_server_beast.hpp>
#include <ossia/network/value/value_conversion.hpp>
// After value_conversion.hpp: the template calls ossia::convert
#include <ossia/network/common/device_parameter_t.hpp>

#include "include_catch.hpp"

#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>

using namespace repro;

namespace
{
struct server_under_test
{
  std::unique_ptr<api_server> api;
  std::unique_ptr<asio_server> asio;

  server_under_test(bool use_asio, const std::function<void(ossia::net::node_base&)>& build)
  {
    if(use_asio)
    {
      asio = std::make_unique<asio_server>();
      build(asio->root());
      asio->start();
    }
    else
    {
      api = std::make_unique<api_server>();
      build(api->root());
    }
  }
  uint16_t ws() const { return api ? api->ws : asio->ws; }
  ossia::net::generic_device& dev() { return api ? *api->dev : *asio->dev; }
  ossia::net::parameter_base* param(const std::string& path)
  {
    return ossia::net::find_node(dev().get_root_node(), path)->get_parameter();
  }
  const char* name() const { return api ? "C API server" : "asio server"; }
};

float as_float(const ossia::value& v)
{
  return ossia::convert<float>(v);
}
}

// Proposal, lines 149-154: a client receives the values of what it LISTENs
// to, and stops receiving them after IGNORE.
TEST_CASE("WebSocket: LISTEN and IGNORE decide what a client receives", "[listen-ignore]")
{
  const bool use_asio = GENERATE(false, true);
  server_under_test s{use_asio, [](auto& root) { add_float(root, "/f", 0.f); }};
  ws_client quiet{s.ws()}, follower{s.ws()};
  REQUIRE(quiet.connected());
  REQUIRE(follower.connected());
  follower.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  quiet.take(), follower.take();

  s.param("/f")->push_value(1.f);
  std::this_thread::sleep_for(300ms);
  const auto to_quiet = ws_client::messages(quiet.take(), "/f").size();
  const auto to_follower = ws_client::messages(follower.take(), "/f").size();

  follower.command("IGNORE", "/f");
  std::this_thread::sleep_for(300ms);
  follower.take();
  s.param("/f")->push_value(2.f);
  std::this_thread::sleep_for(300ms);
  const auto after_ignore = ws_client::messages(follower.take(), "/f").size();

  std::printf("listen-ignore: %s: client without LISTEN got %zu, client with LISTEN got %zu, after IGNORE %zu\n",
              s.name(), to_quiet, to_follower, after_ignore);
  CHECK(to_follower == 1);
  CHECK(to_quiet == 0);
  CHECK(after_ignore == 0);
}

// Proposal, line 212: a write to a read-only parameter is ignored. Line 101:
// a write-only parameter has no value to give.
TEST_CASE("WebSocket: ACCESS is applied to network writes and reads", "[access]")
{
  const bool use_asio = GENERATE(false, true);
  server_under_test s{use_asio, [](auto& root) {
    add_float(root, "/getonly", 2.5f)->set_access(ossia::access_mode::GET);
    add_float(root, "/setonly", 1.5f)->set_access(ossia::access_mode::SET);
  }};
  ws_client c{s.ws()};
  REQUIRE(c.connected());
  c.send_binary(osc_float("/getonly", 99.f));
  std::this_thread::sleep_for(300ms);
  const float after = as_float(s.param("/getonly")->value());
  const auto read = http_get(s.ws(), "/setonly?VALUE");
  std::printf("access: %s: read-only parameter after a network write of 99: %g; GET /setonly?VALUE -> %d %s\n",
              s.name(), after, read.status, read.body.c_str());
  CHECK(after == 2.5f);
  CHECK(read.status == 204);
}

// The value of a parameter that can only be written is read by no client:
// not in the tree, not in the node, and not by listening to it, whether the
// server changes it or another client writes it.
TEST_CASE("WebSocket: the value of a write-only parameter is not read", "[access-write-only]")
{
  const bool use_asio = GENERATE(false, true);
  server_under_test s{use_asio, [](auto& root) {
    add_float(root, "/so", 1.5f)->set_access(ossia::access_mode::SET);
    add_float(root, "/f", 2.5f);
  }};
  s.dev().set_echo(true);
  const auto node = http_get(s.ws(), "/so");
  const auto tree = http_get(s.ws(), "/");
  rapidjson::Document dn, dt;
  dn.Parse(node.body.c_str());
  dt.Parse(tree.body.c_str());
  REQUIRE(dn.IsObject());
  REQUIRE((dt.IsObject() && dt.HasMember("CONTENTS")));
  const auto& contents = dt["CONTENTS"];
  REQUIRE((contents.HasMember("so") && contents.HasMember("f")));

  ws_client listener{s.ws()}, writer{s.ws()};
  REQUIRE(listener.connected());
  REQUIRE(writer.connected());
  listener.command("LISTEN", "/so");
  listener.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  listener.take();
  s.param("/so")->push_value(7.f);              // the server changes it
  s.param("/f")->push_value(3.5f);
  std::this_thread::sleep_for(200ms);
  writer.send_binary(osc_float("/so", 8.f));    // another client writes it
  std::this_thread::sleep_for(300ms);
  const auto frames = listener.take();
  const auto so = ws_client::messages(frames, "/so").size();
  const auto f = ws_client::messages(frames, "/f").size();
  std::printf("access-write-only: %s: VALUE in the node %d, in the tree %d; listener got %zu of /so, %zu of /f; server holds %g\n",
              s.name(), int(dn.HasMember("VALUE")), int(contents["so"].HasMember("VALUE")), so, f,
              as_float(s.param("/so")->value()));
  CHECK(!dn.HasMember("VALUE"));
  CHECK(!contents["so"].HasMember("VALUE"));
  CHECK(contents["f"].HasMember("VALUE"));
  CHECK(so == 0);
  CHECK(f == 1);
  CHECK(as_float(s.param("/so")->value()) == 8.f);
}

// With the device's echo on, a value written by a client goes to the other
// clients that listen, not back to the client that wrote it.
static void check_echo_spares_sender(bool use_asio)
{
  server_under_test s{use_asio, [](auto& root) { add_float(root, "/f", 0.f); }};
  s.dev().set_echo(true);
  ws_client writer{s.ws()}, other{s.ws()};
  REQUIRE(writer.connected());
  REQUIRE(other.connected());
  writer.command("LISTEN", "/f");
  other.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  writer.take(), other.take();
  for(int i = 0; i < 20; i++)
  {
    writer.send_binary(osc_float("/f", float(i)));
    std::this_thread::sleep_for(20ms);
  }
  std::this_thread::sleep_for(500ms);
  const auto back = ws_client::messages(writer.take(), "/f").size();
  const auto forwarded = ws_client::messages(other.take(), "/f").size();
  std::printf("echo-sender: %s, echo on: 20 writes; %zu came back to the writer, %zu reached the other client\n",
              s.name(), back, forwarded);
  CHECK(forwarded == 20);
  CHECK(back == 0);
}

TEST_CASE("WebSocket: a client's write is not sent back to it, asio server", "[echo-sender]")
{
  check_echo_spares_sender(true);
}

TEST_CASE(
    "WebSocket: a client's write is not sent back to it, C API server",
    "[echo-sender]")
{
  check_echo_spares_sender(false);
}

// A value written as JSON in a text frame, {"/f": 1}, goes the way of an OSC
// message: applied, not sent back to its writer, and sent to the other
// clients only when the device echoes.
TEST_CASE("WebSocket: a value written as JSON is not sent back to its writer", "[json-write]")
{
  const bool use_asio = GENERATE(false, true);
  const bool echo = GENERATE(true, false);
  server_under_test s{use_asio, [](auto& root) {
    add_float(root, "/f", 0.f);
    add_float(root, "/getonly", 2.5f)->set_access(ossia::access_mode::GET);
  }};
  s.dev().set_echo(echo);
  ws_client writer{s.ws()}, other{s.ws()};
  REQUIRE(writer.connected());
  REQUIRE(other.connected());
  writer.command("LISTEN", "/f");
  other.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  writer.take(), other.take();
  for(int i = 1; i <= 20; i++)
  {
    writer.send_text("{\"/f\":" + std::to_string(i) + "}");
    std::this_thread::sleep_for(20ms);
  }
  writer.send_text(R"({"/getonly":99})");
  std::this_thread::sleep_for(500ms);
  const auto back = ws_client::messages(writer.take(), "/f").size();
  const auto forwarded = ws_client::messages(other.take(), "/f").size();
  const float applied = as_float(s.param("/f")->value());
  std::printf("json-write: %s, echo %d: 20 writes; applied %g, %zu came back to the writer, %zu reached the other client\n",
              s.name(), int(echo), applied, back, forwarded);
  CHECK(applied == 20.f);
  CHECK(back == 0);
  CHECK(forwarded == (echo ? 20 : 0));
  CHECK(as_float(s.param("/getonly")->value()) == 2.5f);
}

// The server sets a value while a client writes another one to the same
// parameter. Without arbitration each gets the other's value, and they keep
// different values. The proposal says nothing about this case: the server
// makes the decision, and sends its final value back to the client whose
// write crossed one of its values (set_crossing_window).
static void check_crossing_converges(bool use_asio)
{
  server_under_test s{use_asio, [](auto& root) { add_float(root, "/f", 0.f); }};
  ws_client c{s.ws()};
  REQUIRE(c.connected());
  c.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  c.take();
  int diverged = 0;
  for(int i = 0; i < 20; i++)
  {
    const float mine = 100.f + i, theirs = 200.f + i;
    s.param("/f")->push_value(mine);     // the server sets a value
    c.send_binary(osc_float("/f", theirs)); // the client writes before it reads
    std::this_thread::sleep_for(300ms);
    float client = theirs;
    for(auto& m : ws_client::messages(c.take(), "/f"))
      client = m.value; // the client applies what it receives after its write
    const float server = as_float(s.param("/f")->value());
    if(client != server)
      diverged++;
  }
  std::printf("crossing: %s: %d of 20 crossing writes end with different values\n", s.name(), diverged);
  CHECK(diverged == 0);
}

TEST_CASE("WebSocket: crossing writes end on the same value, asio server", "[crossing]")
{
  check_crossing_converges(true);
}

TEST_CASE(
    "WebSocket: crossing writes end on the same value, C API server",
    "[crossing]")
{
  check_crossing_converges(false);
}

// Two writes of a client cross one value of the server, with the echo on.
// The first is answered; forwarding it to the other clients must not make the
// server forget what the writer itself was sent, or the second gets no answer
// and the writer is left on its first value while the server holds the second.
static void check_crossing_burst_converges(bool use_asio)
{
  server_under_test s{use_asio, [](auto& root) { add_float(root, "/f", 0.f); }};
  s.dev().set_echo(true);
  ws_client c{s.ws()}, other{s.ws()};
  REQUIRE(c.connected());
  REQUIRE(other.connected());
  c.command("LISTEN", "/f");
  other.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  c.take();
  int diverged = 0, answers = 0;
  for(int i = 0; i < 20; i++)
  {
    const float mine = 100.f + i, first = 200.f + i, second = 300.f + i;
    s.param("/f")->push_value(mine);          // the server sets a value
    c.send_binary(osc_float("/f", first));    // the client writes twice
    c.send_binary(osc_float("/f", second));   // before it reads
    std::this_thread::sleep_for(300ms);
    float client = second;
    for(auto& m : ws_client::messages(c.take(), "/f"))
    {
      client = m.value; // the client applies what it receives after its writes
      answers++;
    }
    const float server = as_float(s.param("/f")->value());
    if(client != server)
      diverged++;
  }
  std::printf("crossing-burst: %s: %d of 20 bursts end with different values (%d messages to the writer)\n",
              s.name(), diverged, answers);
  CHECK(diverged == 0);
}

TEST_CASE("WebSocket: a burst of crossing writes ends on the same value, asio server", "[crossing-burst]")
{
  check_crossing_burst_converges(true);
}

TEST_CASE("WebSocket: a burst of crossing writes ends on the same value, C API server", "[crossing-burst]")
{
  check_crossing_burst_converges(false);
}

// ATTRIBUTES_CHANGED is not in the proposal, nor declared in EXTENSIONS. It
// should not come twice for one new parameter, nor after the node is removed.
TEST_CASE("WebSocket: ATTRIBUTES_CHANGED once on add, none on removal", "[attributes-changed]")
{
  const bool use_asio = GENERATE(false, true);
  server_under_test s{use_asio, [](auto& root) { add_float(root, "/f", 0.f); }};
  ws_client c{s.ws()};
  REQUIRE(c.connected());
  std::this_thread::sleep_for(300ms);
  c.take();
  add_float(s.dev().get_root_node(), "/added", 0.25f);
  std::this_thread::sleep_for(500ms);
  auto on_add = c.take();
  s.dev().get_root_node().remove_child("added");
  std::this_thread::sleep_for(500ms);
  auto on_remove = c.take();
  for(auto& f : on_add)
    if(f.text)
      std::printf("attributes-changed: %s: on add: %s\n", s.name(), f.data.c_str());
  for(auto& f : on_remove)
    if(f.text)
      std::printf("attributes-changed: %s: on removal: %s\n", s.name(), f.data.c_str());
  const int added = ws_client::count_text(on_add, "ATTRIBUTES_CHANGED");
  const int removed = ws_client::count_text(on_remove, "ATTRIBUTES_CHANGED");
  std::printf("attributes-changed: %s: %d ATTRIBUTES_CHANGED on add, %d after PATH_REMOVED\n", s.name(), added, removed);
  CHECK(added <= 1);
  CHECK(removed == 0);
}

// The client side: a mirror that follows a parameter added on the server gets
// its value once, not once per notification.
TEST_CASE("Mirror: the value of an added parameter arrives once", "[mirror-added-value]")
{
  const float initial = GENERATE(0.5f, 0.f);
  asio_server s;
  add_float(s.root(), "/node/first", 0.f);
  s.start();
  auto client = std::make_shared<ossia::net::generic_device>(
      std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
          "ws://127.0.0.1:" + std::to_string(s.ws), free_port(false)),
      "mirror");
  REQUIRE(client->get_protocol().update(client->get_root_node()));
  auto* mirror = dynamic_cast<ossia::oscquery::oscquery_mirror_protocol*>(&client->get_protocol());
  REQUIRE(mirror);

  std::mutex m;
  std::vector<ossia::value> received;
  struct follower
  {
    std::mutex* m;
    std::vector<ossia::value>* received;
    void on_created(const ossia::net::parameter_base& p)
    {
      auto* mm = m;
      auto* r = received;
      const_cast<ossia::net::parameter_base&>(p).add_callback([mm, r](const ossia::value& v) {
        std::lock_guard l{*mm};
        r->push_back(v);
      });
    }
  } f{&m, &received};
  client->on_parameter_created.connect<&follower::on_created>(f);
  auto poll = [&](int ms) {
    for(int t = 0; t < ms; t += 5)
    {
      mirror->run_commands();
      std::this_thread::sleep_for(5ms);
    }
  };

  add_float(s.root(), "/node/late", initial);
  poll(1000);
  std::size_t when_added;
  {
    std::lock_guard l{m};
    when_added = received.size();
    received.clear();
  }
  ossia::net::find_node(s.root(), "/node/late")->get_parameter()->push_value(0.75f);
  poll(1000);
  std::size_t after_change;
  {
    std::lock_guard l{m};
    after_change = received.size();
  }
  client->on_parameter_created.disconnect<&follower::on_created>(f);
  client.reset();
  std::printf("mirror-added-value: initial %g: %zu value(s) when added, %zu after one change\n", initial,
              when_added, after_change);
  CHECK(when_added == 1);
  CHECK(after_change == 1);
}

namespace
{
// An OSCQuery server written by hand, as another implementation may be: it
// signals a change of its tree by PATH_CHANGED, which the servers of this
// library do not send. Its tree: /f and the nodes the test sets, each a
// float.
struct changing_server
{
  ossia::net::network_context_ptr ctx = ossia::net::create_network_context();
  ossia::net::websocket_server_beast ws{ctx};
  uint16_t port = free_port(true);
  uint16_t osc = free_port(false);
  std::mutex mutex;
  std::vector<ossia::net::ws_connection_handle> clients;
  std::map<std::string, float> nodes{{"f", 0.5f}};
  // What a test changes: the answer to HOST_INFO when not empty, attributes
  // added to every node (each starts with a comma)
  std::string host_info, node_extra;
  // Answers 204 to the reading of the tree
  bool no_tree{};
  // Called before a value read (/name?VALUE) is answered, with its path
  std::function<void(const std::string&)> before_value;
  // A value read is answered with an array, as the proposal writes VALUE
  bool value_as_array{};
  // Every text received: the requests and the commands of the clients
  std::vector<std::string> received;
  std::thread thread;

  changing_server()
  {
    ws.set_open_handler([this](ossia::net::ws_connection_handle hdl) {
      std::lock_guard lock{mutex};
      clients.push_back(hdl);
    });
    ws.set_close_handler([](ossia::net::ws_connection_handle) {});
    ws.set_message_handler(
        [this](const ossia::net::ws_connection_handle&, ossia::net::ws_opcode,
               const std::string& text) { return answer(text); });
    ws.listen(port);
    thread = std::thread([this] { ws.run(); });
    std::this_thread::sleep_for(100ms);
  }
  ~changing_server()
  {
    ws.stop();
    ossia::net::stop_network_context(*ctx);
    thread.join();
  }
  std::string url() const { return "ws://127.0.0.1:" + std::to_string(port); }

  std::string node_json(const std::string& name, float v) const
  {
    return "{\"FULL_PATH\":\"/" + name + "\",\"TYPE\":\"f\",\"ACCESS\":3,\"VALUE\":"
           + std::to_string(v) + node_extra + "}";
  }
  ossia::net::server_reply answer(const std::string& text)
  {
    ossia::net::server_reply reply;
    reply.type = ossia::net::server_reply::data_type::json;
    std::lock_guard lock{mutex};
    received.push_back(text);
    if(text.empty() || text[0] != '/')
      return reply; // a command: LISTEN, START_OSC_STREAMING
    if(text.find("HOST_INFO") != std::string::npos)
    {
      reply.data = !host_info.empty()
                       ? host_info
                       : "{\"NAME\":\"changing\",\"OSC_PORT\":" + std::to_string(osc)
                             + ",\"OSC_TRANSPORT\":\"UDP\",\"EXTENSIONS\":{\"LISTEN\":true,"
                               "\"PATH_CHANGED\":true,\"VALUE\":true}}";
      return reply;
    }
    const auto query = text.find('?');
    const std::string path = text.substr(0, query);
    if(path == "/" && no_tree)
    {
      reply.type = ossia::net::server_reply::data_type::no_content;
      return reply;
    }
    if(path == "/")
    {
      std::string contents;
      for(auto& [name, v] : nodes)
        contents += (contents.empty() ? "\"" : ",\"") + name + "\":" + node_json(name, v);
      reply.data = "{\"FULL_PATH\":\"/\",\"ACCESS\":0,\"CONTENTS\":{" + contents + "}}";
      return reply;
    }
    auto it = nodes.find(path.substr(1));
    if(it == nodes.end())
      throw ossia::node_not_found_error{path};
    const float asked_value = it->second;
    if(query != std::string::npos && before_value)
    {
      mutex.unlock();
      before_value(path);
      mutex.lock();
      reply.data = "{\"VALUE\":" + std::to_string(asked_value) + "}";
      return reply;
    }
    reply.data = query == std::string::npos
                     ? node_json(it->first, it->second)
                     : value_as_array ? "{\"VALUE\":[" + std::to_string(it->second) + "]}"
                                      : "{\"VALUE\":" + std::to_string(it->second) + "}";
    return reply;
  }
  void set(const std::string& name, float v)
  {
    std::lock_guard lock{mutex};
    nodes[name] = v;
  }
  void remove(const std::string& name)
  {
    std::lock_guard lock{mutex};
    nodes.erase(name);
  }
  void send_text(const std::string& text)
  {
    std::vector<ossia::net::ws_connection_handle> to;
    {
      std::lock_guard lock{mutex};
      to = clients;
    }
    for(auto& c : to)
      ws.send_message(c, text);
  }
  void send_value(const std::string& path, float v)
  {
    std::vector<ossia::net::ws_connection_handle> to;
    {
      std::lock_guard lock{mutex};
      to = clients;
    }
    for(auto& c : to)
      ws.send_binary_message(c, osc_float(path, v));
  }
  void path_changed(const std::string& path)
  {
    send_text("{\"COMMAND\":\"PATH_CHANGED\",\"DATA\":\"" + path + "\"}");
  }
  // How many of the texts received hold that one
  int count_received(const std::string& needle)
  {
    std::lock_guard lock{mutex};
    int n = 0;
    for(auto& t : received)
      if(t.find(needle) != std::string::npos)
        n++;
    return n;
  }
};

// The mirror of an ossia client (oscquery_mirror_protocol, which applies the
// tree on the thread that runs its commands)
struct mirror_under_test
{
  std::unique_ptr<ossia::net::generic_device> dev;
  ossia::oscquery::oscquery_mirror_protocol* mirror{};
  bool updated{};

  explicit mirror_under_test(const std::string& url)
  {
    auto p = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(url, free_port(false));
    mirror = p.get();
    dev = std::make_unique<ossia::net::generic_device>(std::move(p), "changing");
    updated = mirror->update(dev->get_root_node());
  }
  const char* name() const { return "mirror"; }
  bool wait(const std::function<bool()>& done, int ms = 3000)
  {
    for(int t = 0; t < ms; t += 10)
    {
      if(mirror)
        mirror->run_commands();
      if(done())
        return true;
      std::this_thread::sleep_for(10ms);
    }
    return false;
  }
  ossia::net::node_base* node(const std::string& path)
  {
    return ossia::net::find_node(dev->get_root_node(), path);
  }
  // A node that is there and not a zombie
  bool alive(const std::string& path)
  {
    auto* n = node(path);
    return n && !ossia::net::get_zombie(n->get_extended_attributes());
  }
  float value(const std::string& path)
  {
    auto* n = node(path);
    auto* p = n ? n->get_parameter() : nullptr;
    return p ? ossia::convert<float>(p->value()) : -1.f;
  }
};
}

// Proposal, line 158: PATH_CHANGED says the structure of an address changed,
// and the client asks for it: a node that appears, changes or goes, or the
// whole tree.
TEST_CASE("Mirror: PATH_CHANGED reads the address again", "[path-changed]")
{
  changing_server s;
  mirror_under_test m{s.url()};
  REQUIRE(m.updated);
  REQUIRE(m.wait([&] { return m.alive("/f"); }));
  std::this_thread::sleep_for(300ms); // the WebSocket is up

  s.set("new", 1.5f);
  s.path_changed("/new");
  const bool appeared = m.wait([&] { return m.alive("/new"); });
  const float first = m.value("/new");

  s.set("new", 2.5f);
  s.path_changed("/new");
  const bool changed = m.wait([&] { return m.value("/new") == 2.5f; });

  s.remove("new");
  s.path_changed("/new");
  const bool gone = m.wait([&] { return !m.alive("/new"); });

  s.set("late", 0.25f);
  s.path_changed("/");
  const bool whole = m.wait([&] { return m.alive("/late"); });

  std::printf("path-changed: %s: appeared %d (value %g), changed %d, gone %d, whole tree %d, /f kept %d\n",
              m.name(), int(appeared), first, int(changed), int(gone), int(whole),
              int(m.alive("/f")));
  CHECK(appeared);
  CHECK(first == 1.5f);
  CHECK(changed);
  CHECK(gone);
  CHECK(whole);
  CHECK(m.alive("/f"));
}

namespace
{
// The server of an ossia.device on every interface, as expose oscquery leaves
// it: a client may then reach it over IPv6, which the dual-stack listener of
// this base accepts.
struct open_asio_server
{
  ossia::net::network_context_ptr ctx = ossia::net::create_network_context();
  std::unique_ptr<ossia::net::generic_device> dev;
  ossia::net::multiplex_protocol* multiplex{};
  uint16_t osc = free_port(false);
  uint16_t ws = free_port(true);
  std::thread net;

  open_asio_server()
  {
    auto mp = std::make_unique<ossia::net::multiplex_protocol>();
    multiplex = mp.get();
    dev = std::make_unique<ossia::net::generic_device>(std::move(mp), "open");
    add_float(dev->get_root_node(), "/f", 0.f);
    multiplex->expose_to(std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
        ctx, osc, ws, false));
    net = std::thread([this] { ctx->run(); });
    std::this_thread::sleep_for(300ms);
  }
  ~open_asio_server()
  {
    ossia::net::stop_network_context(*ctx);
    if(net.joinable())
      net.join();
  }
  ossia::net::parameter_base* param()
  {
    return ossia::net::find_node(dev->get_root_node(), "/f")->get_parameter();
  }
};
}

// A client that reaches the server by a name, as ossia.client connect <name>
// does, resolves ::1 before 127.0.0.1. The OSC side of OSCQuery is IPv4 only
// (oscpack): a client that arrived over IPv6 would be streamed its values at
// an address it cannot receive on, and would get the tree and no value. The
// server listens on IPv4, so such a client falls back to 127.0.0.1, which the
// server sees, and the values reach it.
TEST_CASE("Mirror: a client that resolves ::1 first falls back to IPv4 and gets the values",
          "[mirror-ipv6]")
{
  const bool over_ipv6 = GENERATE(false, true);
  open_asio_server s;
  // localhost resolves to ::1 first, as the name an mDNS announcement gives does
  const std::string host = over_ipv6 ? "localhost" : "127.0.0.1";
  auto client = std::make_shared<ossia::net::generic_device>(
      std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
          "ws://" + host + ":" + std::to_string(s.ws), free_port(false)),
      "mirror");
  auto* mirror = dynamic_cast<ossia::oscquery::oscquery_mirror_protocol*>(&client->get_protocol());
  REQUIRE(mirror);
  REQUIRE(mirror->update(client->get_root_node()));

  auto* node = ossia::net::find_node(client->get_root_node(), "/f");
  REQUIRE(node);
  auto* p = node->get_parameter();
  REQUIRE(p);
  std::mutex m;
  std::vector<float> got;
  p->add_callback([&](const ossia::value& v) {
    std::lock_guard l{m};
    got.push_back(ossia::convert<float>(v));
  });
  // The LISTEN of the callback, and the client's own port, reach the server
  for(int t = 0; t < 100; t++)
  {
    mirror->run_commands();
    std::this_thread::sleep_for(10ms);
  }

  s.param()->push_value(0.75f);
  for(int t = 0; t < 200; t++)
  {
    mirror->run_commands();
    std::this_thread::sleep_for(10ms);
    std::lock_guard l{m};
    if(!got.empty())
      break;
  }
  // The address the server sees: a client that fell back is at 127.0.0.1
  const auto peers = http_get(s.ws, "/?PEERS");
  std::lock_guard l{m};
  std::printf("mirror-ipv6: client at %s: %zu value(s) after a push of 0.75: %s; the server sees %s\n",
              host.c_str(), got.size(), got.empty() ? "none" : std::to_string(got.back()).c_str(),
              peers.body.find("127.0.0.1") != std::string::npos ? "127.0.0.1"
                  : (peers.body.find("::1") != std::string::npos ? "::1" : "another address"));
  CHECK(!got.empty());
  if(!got.empty())
    CHECK(got.back() == 0.75f);
  CHECK(peers.body.find("127.0.0.1") != std::string::npos);
  CHECK(peers.body.find("::1") == std::string::npos);
}

// ws://[::1]:port: the address between brackets is the host, the port comes
// after them, for the WebSocket, the HTTP requests and the OSC sender. A
// server bound to ::1 only, the IPv6 loopback.
TEST_CASE("Mirror: a URL with an IPv6 address between brackets", "[mirror-ipv6-url]")
{
  auto ctx = ossia::net::create_network_context();
  const uint16_t osc = free_port(false), ws = free_port(true);
  auto mp = std::make_unique<ossia::net::multiplex_protocol>();
  auto* multiplex = mp.get();
  ossia::net::generic_device dev{std::move(mp), "v6"};
  auto* served = add_float(dev.get_root_node(), "/f", 0.3f);
  multiplex->expose_to(
      std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(ctx, osc, ws, false, "::1"));
  std::thread net{[&] { ctx->run(); }};
  std::this_thread::sleep_for(300ms);

  const std::string url = "ws://[::1]:" + std::to_string(ws);
  bool read = false;
  float got = -1.f, written = -1.f;
  try
  {
    ossia::net::generic_device client{
        std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(url, free_port(false)),
        "mirror"};
    auto* mirror
        = dynamic_cast<ossia::oscquery::oscquery_mirror_protocol*>(&client.get_protocol());
    read = mirror->update(client.get_root_node());
    auto* node = ossia::net::find_node(client.get_root_node(), "/f");
    if(read && node && node->get_parameter())
    {
      auto* p = node->get_parameter();
      std::atomic<float> last{-1.f};
      p->add_callback([&](const ossia::value& v) { last = ossia::convert<float>(v); });
      std::this_thread::sleep_for(300ms);
      // From the server to the client, then from the client to the server
      served->push_value(0.75f);
      for(int t = 0; t < 200 && last != 0.75f; t++)
        std::this_thread::sleep_for(10ms);
      got = last;
      p->push_value(0.5f);
      for(int t = 0; t < 200 && ossia::convert<float>(served->value()) != 0.5f; t++)
        std::this_thread::sleep_for(10ms);
      written = ossia::convert<float>(served->value());
    }
  }
  catch(const std::exception& e)
  {
    std::printf("mirror-ipv6-url: %s\n", e.what());
  }
  std::printf("mirror-ipv6-url: %s: tree read %d, value from the server %g, written to it %g\n",
              url.c_str(), int(read), got, written);
  ossia::net::stop_network_context(*ctx);
  net.join();
  CHECK(read);
  CHECK(got == 0.75f);
  CHECK(written == 0.5f);
}

// JSON that is no message of OSCQuery: a server reads it as text frames of a
// client, a client as text frames and answers of a server. None of it may be
// read without a look at its type, and what nests deeper than any tree is not
// parsed at all: the parser and the readers recurse once per level.
namespace
{
const std::string hostile_frames[] = {
    "42",
    "\"text\"",
    "[1]",
    "[[1]]",
    R"({"COMMAND":1})",
    R"({"COMMAND":"LISTEN","DATA":1})",
    R"({"COMMAND":"PATH_ADDED","DATA":"no-slash"})",
    R"({"COMMAND":"PATH_REMOVED","DATA":1})",
    R"({"COMMAND":"PATH_RENAMED","DATA":1})",
    R"({"COMMAND":"ATTRIBUTES_CHANGED","DATA":7})",
    R"({"COMMAND":"ATTRIBUTES_CHANGED","DATA":{"FULL_PATH":1}})",
    R"({"/v":[1,"a",2]})",
    std::string(1000000, '['),
    std::string(1000000, '[') + std::string(1000000, ']'),
    "{\"/f\":" + std::string(100000, '[') + std::string(100000, ']') + "}",
};

// OSSIA_TEST_HOSTILE_FRAME=<n> runs one frame alone: a frame that ends the
// process hides those after it
int only_frame()
{
  const char* e = std::getenv("OSSIA_TEST_HOSTILE_FRAME");
  return e ? std::atoi(e) : -1;
}

void check_server_ignores(bool use_asio, const std::string& frame)
{
  server_under_test s{use_asio, [](auto& root) {
    add_float(root, "/f", 0.5f);
    ossia::net::create_node(root, "/v")
        .create_parameter(ossia::val_type::VEC3F)
        ->set_value(ossia::vec3f{1.f, 2.f, 3.f});
  }};
  ws_client c{s.ws()};
  REQUIRE(c.connected());
  c.send_text(frame);
  std::this_thread::sleep_for(300ms);
  const auto info = http_get(s.ws(), "/?HOST_INFO");
  std::printf("hostile-json: %s: after %.40s (%zu bytes): HOST_INFO -> %d\n", s.name(),
              frame.c_str(), frame.size(), info.status);
  CHECK(info.status == 200);
  CHECK(as_float(s.param("/f")->value()) == 0.5f);
  CHECK(s.param("/v")->value() == ossia::value{ossia::vec3f{1.f, 2.f, 3.f}});
}
}

TEST_CASE("WebSocket: a server ignores JSON that is no message", "[hostile-json]")
{
  const bool use_asio = GENERATE(false, true);
  const int frame = GENERATE(range(0, int(std::size(hostile_frames))));
  if(only_frame() >= 0 && frame != only_frame())
    return;
  check_server_ignores(use_asio, hostile_frames[frame]);
}

TEST_CASE("Mirror: a client ignores JSON that is no message", "[hostile-json]")
{
  const int frame = GENERATE(range(0, int(std::size(hostile_frames))));
  if(only_frame() >= 0 && frame != only_frame())
    return;
  changing_server s;
  mirror_under_test m{s.url()};
  REQUIRE(m.updated);
  REQUIRE(m.wait([&] { return m.alive("/f"); }));
  std::this_thread::sleep_for(300ms); // the WebSocket is up

  s.send_text(hostile_frames[frame]);
  std::this_thread::sleep_for(100ms);
  // The client still follows its server
  s.set("after", 1.5f);
  s.path_changed("/after");
  const bool follows = m.wait([&] { return m.alive("/after"); });
  std::printf("hostile-json: mirror: after %.40s (%zu bytes): follows %d\n",
              hostile_frames[frame].c_str(), hostile_frames[frame].size(), int(follows));
  CHECK(follows);
  CHECK(m.value("/f") == 0.5f);
}

TEST_CASE("Mirror: a RANGE that bounds nothing is read", "[hostile-json]")
{
  changing_server s;
  s.node_extra = ",\"RANGE\":[]";
  mirror_under_test m{s.url()};
  CHECK(m.updated);
  CHECK(m.wait([&] { return m.alive("/f"); }));
  CHECK(m.value("/f") == 0.5f);
}

TEST_CASE("JSON: a text is parsed up to a depth, counted outside its strings", "[hostile-json]")
{
  using ossia::oscquery::json_parser;
  const int limit = 256;
  CHECK(json_parser::parse(std::string(limit, '[') + std::string(limit, ']'))->IsArray());
  CHECK(json_parser::parse(std::string(limit + 1, '[') + std::string(limit + 1, ']'))
            ->HasParseError());
  // Brackets in a string, and after an escaped quote or backslash, nest nothing
  CHECK(json_parser::parse("{\"a\":\"" + std::string(1000, '[') + "\"}")->IsObject());
  CHECK(json_parser::parse("[\"\\\"" + std::string(1000, '[') + "\"]")->IsArray());
  CHECK(json_parser::parse("[\"\\\\\"," + std::string(limit - 1, '[') + std::string(limit - 1, ']') + "]")
            ->IsArray());
  CHECK(json_parser::parse("[\"\\\\\"," + std::string(limit, '[') + std::string(limit, ']') + "]")
            ->HasParseError());
}

// HOST_INFO as the proposal writes it (line 83 on): asked without a value,
// and every member of its answer is optional. A client takes an answer that
// has no NAME, and one that names no OSC_TRANSPORT sends OSC over UDP.
TEST_CASE("Mirror: HOST_INFO is asked without a value", "[host-info-plain]")
{
  changing_server s;
  mirror_under_test m{s.url()};
  REQUIRE(m.updated);
  REQUIRE(m.wait([&] { return s.count_received("HOST_INFO") > 0; }));
  std::printf("host-info-plain: HOST_INFO asked %d time(s), with =1: %d\n",
              s.count_received("HOST_INFO"), s.count_received("HOST_INFO="));
  CHECK(s.count_received("/?HOST_INFO") == 1);
  CHECK(s.count_received("HOST_INFO=") == 0);
}

TEST_CASE("Mirror: a HOST_INFO without NAME is taken", "[host-info-no-name]")
{
  changing_server s;
  s.host_info = "{\"OSC_PORT\":" + std::to_string(s.osc)
                + ",\"OSC_TRANSPORT\":\"UDP\",\"EXTENSIONS\":{\"LISTEN\":true,"
                  "\"OSC_STREAMING\":true,\"CLIENT_NAME\":true,\"VALUE\":true}}";
  mirror_under_test m{s.url()};
  REQUIRE(m.updated);
  const bool streams = m.wait([&] { return s.count_received("START_OSC_STREAMING") > 0; }, 2000);
  const bool named = m.wait([&] { return s.count_received("CLIENT_NAME") > 0; }, 500);
  std::printf("host-info-no-name: START_OSC_STREAMING sent %d, CLIENT_NAME sent %d, OSC_PORT read %d\n",
              int(streams), int(named), m.mirror->get_host_info().osc_port.value_or(-1));
  CHECK(streams);
  CHECK(named);
  CHECK(m.mirror->get_host_info().osc_port.value_or(-1) == int(s.osc));
}

TEST_CASE("Mirror: a HOST_INFO without OSC_TRANSPORT means UDP", "[host-info-no-transport]")
{
  changing_server s;
  udp_sink sink{s.osc};
  s.host_info = "{\"NAME\":\"plain\",\"OSC_PORT\":" + std::to_string(s.osc)
                + ",\"EXTENSIONS\":{\"LISTEN\":true,\"OSC_STREAMING\":true,\"VALUE\":true}}";
  mirror_under_test m{s.url()};
  REQUIRE(m.updated);
  REQUIRE(m.wait([&] { return m.alive("/f"); }));
  const bool streams = m.wait([&] { return s.count_received("START_OSC_STREAMING") > 0; }, 2000);
  // The client's writes leave over UDP once those that wait on its WebSocket
  // have left, which may be a little after the server reads
  // START_OSC_STREAMING: a write made then goes over the WebSocket, in its
  // order. Written again until one comes over UDP, 2 s at most.
  bool over_udp = false;
  int writes = 0;
  while(writes < 20 && !over_udp)
  {
    m.node("/f")->get_parameter()->push_value(0.75f + 0.01f * float(writes));
    writes++;
    over_udp = sink.wait_messages(1, 100);
  }
  std::printf("host-info-no-transport: START_OSC_STREAMING sent %d, a write of the client came over UDP %d, after %d write(s)\n",
              int(streams), int(over_udp), writes);
  CHECK(streams);
  CHECK(over_udp);
}

// The HOST_INFO of the server is read by the application (get_host_info)
// while the answer is taken on a network thread. Under ThreadSanitizer.
TEST_CASE("Mirror: get_host_info while HOST_INFO is answered", "[host-info-race]")
{
  for(int round = 0; round < 10; round++)
  {
    changing_server s;
    auto p = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
        s.url(), 0, "127.0.0.1");
    auto* mirror = p.get();
    std::atomic_bool stop{false};
    std::atomic<int> seen{0};
    ossia::net::generic_device dev{std::move(p), "racing"};
    std::thread reader([&] {
      while(!stop)
      {
        auto info = mirror->get_host_info();
        if(!info.name.empty())
          seen++;
        for(auto& [name, on] : info.extensions)
          (void)on;
      }
    });
    for(int i = 0; i < 300 && seen == 0; i++)
      std::this_thread::sleep_for(1ms);
    std::this_thread::sleep_for(20ms);
    stop = true;
    reader.join();
    CHECK(seen > 0);
  }
}

// Proposal, line 167: PATH_ADDED gives the address of the new node and
// nothing else; the client asks for it. A server of this library goes on to
// describe the node, another one does not.
TEST_CASE("Mirror: a node named by PATH_ADDED alone is read", "[path-added]")
{
  changing_server s;
  mirror_under_test m{s.url()};
  REQUIRE(m.updated);
  REQUIRE(m.wait([&] { return m.alive("/f"); }));
  std::this_thread::sleep_for(300ms); // the WebSocket is up

  s.set("added", 1.5f);
  s.send_text(R"({"COMMAND":"PATH_ADDED","DATA":"/added"})");
  const bool appeared = m.wait([&] { return m.alive("/added"); });
  const bool read = m.wait([&] { return m.value("/added") == 1.5f; }, 2000);
  std::printf("path-added: node there %d, its parameter and value read %d (value %g); /added asked %d time(s)\n",
              int(appeared), int(read), m.value("/added"), s.count_received("/added"));
  CHECK(appeared);
  CHECK(read);
  CHECK(s.count_received("/added") == 1);
}

// A server of this library describes the node it adds: the client still gets
// its parameter and its value, and the group it is in.
TEST_CASE("Mirror: a node added by a server of this library gets its value", "[path-added]")
{
  asio_server s;
  add_float(s.root(), "/f", 0.5f);
  s.start();
  mirror_under_test m{"ws://127.0.0.1:" + std::to_string(s.ws)};
  REQUIRE(m.updated);
  REQUIRE(m.wait([&] { return m.alive("/f"); }));
  std::this_thread::sleep_for(300ms);
  add_float(s.root(), "/group/added", 1.5f);
  ossia::net::create_node(s.root(), "/empty");
  const bool read = m.wait([&] { return m.value("/group/added") == 1.5f; }, 3000);
  // Past the delay after which a node still empty is asked for
  m.wait([] { return false; }, 600);
  std::printf("path-added: with a server of this library: value read %d\n", int(read));
  CHECK(read);
  CHECK(m.alive("/group"));
  CHECK(m.alive("/empty"));
  CHECK(m.value("/group/added") == 1.5f);
}

// START_OSC_STREAMING with a port that is none: a port above 65535 was cut
// to 16 bits, and the values sent to the port left.
TEST_CASE("WebSocket: START_OSC_STREAMING with a port above 65535 opens no stream", "[streaming-port]")
{
  const bool use_asio = GENERATE(false, true);
  server_under_test s{use_asio, [](auto& root) { add_float(root, "/f", 0.f); }};
  udp_sink sink{0};
  const int cut = sink.port();
  ws_client c{s.ws()};
  REQUIRE(c.connected());
  c.send_text("{\"COMMAND\":\"START_OSC_STREAMING\",\"DATA\":{\"LOCAL_SERVER_PORT\":"
              + std::to_string(cut + 65536) + ",\"LOCAL_SENDER_PORT\":" + std::to_string(cut + 65536)
              + "}}");
  c.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  c.take();
  s.param("/f")->push_value(0.5f);
  const bool over_udp = sink.wait_messages(1, 500);
  std::this_thread::sleep_for(100ms);
  const auto over_ws = ws_client::messages(c.take(), "/f").size();
  const auto peers = http_get(s.ws(), "/?PEERS");
  std::printf("streaming-port: %s: port %d asked as %d: value over UDP at %d: %d, over the WebSocket: %zu; %s\n",
              s.name(), cut, cut + 65536, cut, int(over_udp), over_ws, peers.body.c_str());
  CHECK(!over_udp);
  CHECK(over_ws == 1);
  CHECK(peers.body.find("OSC_PORT") == std::string::npos);
}

// Proposal, line 64: 204 when the server has nothing to say. A client that
// gets it for the tree knows at once there is none, without waiting.
TEST_CASE("Mirror: 204 for the tree is an answer", "[no-content]")
{
  changing_server s;
  s.no_tree = true;
  const auto t0 = std::chrono::steady_clock::now();
  mirror_under_test m{s.url()};
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::printf("no-content: update() returned %d after %lld ms\n", int(m.updated), (long long)ms);
  CHECK(!m.updated);
  CHECK(ms < 1500);
}

// Proposal, line 165: PATH_RENAMED. A client that listens to a parameter of
// a container still receives it after the container is renamed, and renaming
// /foo leaves /foobar alone: on the server too, where a callback on /foobar
// still gets what a client writes there.
TEST_CASE("WebSocket: renaming a container keeps who listens under it", "[rename-listen]")
{
  const bool use_asio = GENERATE(false, true);
  server_under_test s{use_asio, [](auto& root) {
    add_float(root, "/foo/bar", 0.f);
    add_float(root, "/foobar", 0.f);
  }};
  std::atomic<int> called{0};
  s.param("/foobar")->add_callback([&](const ossia::value&) { called++; });
  ws_client c{s.ws()};
  REQUIRE(c.connected());
  c.command("LISTEN", "/foo/bar");
  c.command("LISTEN", "/foobar");
  std::this_thread::sleep_for(300ms);
  c.take();

  ossia::net::find_node(s.dev().get_root_node(), "/foo")->set_name("baz");
  std::this_thread::sleep_for(200ms);
  const auto renamed = ws_client::count_text(c.take(), "PATH_RENAMED");
  REQUIRE(ossia::net::find_node(s.dev().get_root_node(), "/baz/bar"));
  s.param("/baz/bar")->push_value(1.f);
  s.param("/foobar")->push_value(2.f);
  std::this_thread::sleep_for(300ms);
  const auto frames = c.take();
  const auto under = ws_client::messages(frames, "/baz/bar").size();
  const auto beside = ws_client::messages(frames, "/foobar").size();
  const int before = called;
  c.send_binary(osc_float("/foobar", 5.f));
  std::this_thread::sleep_for(300ms);
  std::printf("rename-listen: %s: PATH_RENAMED %d; after /foo became /baz: %zu value(s) of /baz/bar, %zu of /foobar; callback of /foobar on a client's write: %d\n",
              s.name(), int(renamed), under, beside, called - before);
  CHECK(renamed == 1);
  CHECK(under == 1);
  CHECK(beside == 1);
  CHECK(called - before == 1);
}

// A server that does not arbitrate: the client reads the value again after
// a crossing. The server answers the read with the value it had, then sends
// a newer one, which arrives first. The late answer must not bring the older
// value back.
TEST_CASE("Mirror: a late answer does not undo a newer value", "[late-answer]")
{
  changing_server s;
  mirror_under_test m{s.url()};
  REQUIRE(m.updated);
  REQUIRE(m.wait([&] { return m.alive("/f"); }));
  auto* p = m.node("/f")->get_parameter();
  p->add_callback([](const ossia::value&) {});
  // The reads that follow the LISTEN are over
  m.wait([] { return false; }, 2500);

  std::atomic<int> reads{0};
  s.before_value = [&](const std::string& path) {
    // The value the answer holds was read; a newer one leaves first
    reads++;
    s.send_value(path, 3.f);
    std::this_thread::sleep_for(150ms);
  };
  s.set("f", 2.f);
  p->push_value(1.f);       // the client writes 1
  s.send_value("/f", 2.f);  // and the server's 2 crosses it
  m.wait([&] { return reads > 0; }, 2000);
  m.wait([] { return false; }, 600);
  std::printf("late-answer: read again %d time(s); the client holds %g (the server sent 2, answered 2 late, sent 3 meanwhile)\n",
              reads.load(), m.value("/f"));
  CHECK(reads >= 1);
  CHECK(m.value("/f") == 3.f);
}

// Proposal, line 127: VALUE is an array, one element per OSC argument. A
// client applies the answer to a value read in that form as in the bare one
// this library writes.
TEST_CASE("Mirror: a value read answered with an array is applied", "[value-array]")
{
  const bool as_array = GENERATE(false, true);
  changing_server s;
  s.value_as_array = as_array;
  mirror_under_test m{s.url()};
  REQUIRE(m.updated);
  REQUIRE(m.wait([&] { return m.alive("/f"); }));
  s.set("f", 0.25f);
  const bool pulled = m.mirror->pull(*m.node("/f")->get_parameter());
  std::printf("value-array: VALUE as %s: pull %d, the client holds %g\n",
              as_array ? "an array" : "a bare value", int(pulled), m.value("/f"));
  CHECK(pulled);
  CHECK(m.value("/f") == 0.25f);
}

// A client writes a value while the host changes the same parameter, each
// before it has seen the other's. Whichever the server applies last, the
// writer ends on the value the server holds.
static void check_simultaneous_change_converges(bool use_asio)
{
  server_under_test s{use_asio, [](auto& root) { add_float(root, "/f", 0.f); }};
  ws_client c{s.ws()};
  REQUIRE(c.connected());
  c.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  c.take();
  int diverged = 0;
  const int rounds = 150;
  for(int i = 0; i < rounds; i++)
  {
    const float mine = 1000.f + i, theirs = 2000.f + i;
    c.send_binary(osc_float("/f", theirs));
    std::this_thread::sleep_for(std::chrono::microseconds(20 * (i % 25)));
    s.param("/f")->push_value(mine);
    // What the client holds: its write, then each value it receives. Given
    // the time to arrive: a machine under load delivers late.
    float client = theirs;
    for(int t = 0; t < 100; t++)
    {
      std::this_thread::sleep_for(t < 6 ? 10ms : 20ms);
      for(auto& m : ws_client::messages(c.take(), "/f"))
        client = m.value;
      if(t >= 5 && client == as_float(s.param("/f")->value()))
        break;
    }
    if(client != as_float(s.param("/f")->value()))
      diverged++;
  }
  std::printf("simultaneous: %s: %d of %d simultaneous changes end with different values\n",
              s.name(), diverged, rounds);
  CHECK(diverged == 0);
}

TEST_CASE("WebSocket: a write and a change of the host at once end on the same value, asio server", "[simultaneous]")
{
  check_simultaneous_change_converges(true);
}

TEST_CASE("WebSocket: a write and a change of the host at once end on the same value, C API server", "[simultaneous]")
{
  check_simultaneous_change_converges(false);
}

namespace
{
// A float parameter whose read can be held. Armed, the first read that finds
// `after`, on another thread than the one that armed it, waits with what it
// read until that thread says it is done, 500 ms at most: a thread preempted
// right after it read.
class held_read_parameter final : public ossia::net::device_parameter_t<float>
{
public:
  explicit held_read_parameter(ossia::net::node_base& node)
      : device_parameter_t{node}
  {
    set_repetition_filter(ossia::repetition_filter::OFF);
  }

  void arm(float after)
  {
    std::lock_guard lock{m_mutex};
    m_after = after;
    m_armed = true;
    m_holding = m_done = false;
    m_arming = std::this_thread::get_id();
  }
  // Whether a read is held, within timeout
  bool wait_held(std::chrono::milliseconds timeout)
  {
    std::unique_lock lock{m_mutex};
    return m_cv.wait_for(lock, timeout, [this] { return m_holding; });
  }
  void done()
  {
    std::lock_guard lock{m_mutex};
    m_done = true;
    m_cv.notify_all();
  }

  ossia::value value() const override
  {
    std::unique_lock lock{m_mutex};
    const float v = m_value;
    if(m_armed && v == m_after && std::this_thread::get_id() != m_arming)
    {
      m_armed = false;
      m_holding = true;
      m_cv.notify_all();
      m_cv.wait_for(lock, 500ms, [this] { return m_done; });
    }
    return v;
  }
  ossia::value set_value(const ossia::value& v) override
  {
    if(!v.valid())
      return {};
    {
      std::lock_guard lock{m_mutex};
      m_value = ossia::convert<float>(v);
    }
    send(v);
    return v;
  }
  ossia::value set_value(ossia::value&& v) override { return set_value(v); }
  ossia::access_mode get_access() const noexcept override
  {
    return ossia::access_mode::BI;
  }

private:
  mutable std::mutex m_mutex;
  mutable std::condition_variable m_cv;
  float m_value{};
  float m_after{};
  mutable bool m_armed{}, m_holding{};
  bool m_done{};
  std::thread::id m_arming;
};
}

// A client's write crossed a value the server had sent it: the server answers
// with the value its parameter holds, read, then sent. When the host gives the
// parameter a new value and sends it between that read and that send, the
// answer, older, leaves after it: the writer ends on its own value, the server
// on the host's. The parameter of this test holds the network thread right
// after the read while the host sets and sends its value; under load, it
// happened on its own, rarely ([simultaneous]).
static void check_crossing_answer_order(bool use_asio)
{
  held_read_parameter* p{};
  server_under_test s{use_asio, [&](auto& root) {
    auto& n = ossia::net::create_node(root, "/f");
    auto param = std::make_unique<held_read_parameter>(n);
    p = param.get();
    n.set_parameter(std::move(param));
  }};
  // Long enough for the write to be seen as crossing the first value
  if(use_asio)
    s.asio->server->set_crossing_window(2s);
  else
    static_cast<ossia::oscquery::oscquery_server_protocol&>(s.dev().get_protocol())
        .set_crossing_window(2s);
  ws_client c{s.ws()};
  REQUIRE(c.connected());
  c.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  c.take();

  const float first = 1.f, theirs = 2.f, mine = 3.f;
  p->push_value(first); // the server sends the client a value
  bool received = false;
  for(int t = 0; t < 200 && !received; t++)
  {
    std::this_thread::sleep_for(10ms);
    for(auto& m : ws_client::messages(c.take(), "/f"))
      received = received || m.value == first;
  }
  REQUIRE(received);

  p->arm(theirs);
  c.send_binary(osc_float("/f", theirs)); // the client writes: it crosses first
  const bool held = p->wait_held(2s);     // the answer has read theirs
  p->push_value(mine);                    // the host sets and sends its value
  p->done();
  std::this_thread::sleep_for(500ms);

  float client = theirs;
  std::string order;
  for(auto& m : ws_client::messages(c.take(), "/f"))
  {
    client = m.value; // the client applies what it receives after its write
    order += (order.empty() ? "" : " ") + std::to_string(int(m.value));
  }
  const float server = as_float(p->value());
  std::printf("crossing-answer-order: %s: read held %d; the writer received [%s], holds %g, the server %g\n",
              s.name(), int(held), order.c_str(), client, server);
  REQUIRE(held);
  CHECK(server == mine);
  CHECK(client == server);
}

TEST_CASE("WebSocket: the answer to a crossing write leaves before a later value of the host, asio server", "[crossing-answer-order]")
{
  check_crossing_answer_order(true);
}

TEST_CASE("WebSocket: the answer to a crossing write leaves before a later value of the host, C API server", "[crossing-answer-order]")
{
  check_crossing_answer_order(false);
}

// A client that opens its UDP stream while values sent to it still wait on
// its WebSocket: a value sent after them must not reach it before them. The
// server goes on over the WebSocket until what waits has left, then over UDP.
TEST_CASE("WebSocket: UDP starts once what waits on the WebSocket has left", "[stream-order]")
{
  const bool use_asio = GENERATE(false, true);
  server_under_test s{use_asio, [](auto& root) {
    add_float(root, "/f", 0.f);
    ossia::try_setup_parameter("string", ossia::net::create_node(root, "/text"));
  }};
  udp_sink sink{0};
  ws_client c{s.ws()};
  REQUIRE(c.connected());
  c.command("LISTEN", "/f");
  c.command("LISTEN", "/text");
  std::this_thread::sleep_for(300ms);
  c.take();

  // The client stops reading: 16 MiB wait for it, more than the system keeps
  c.pause_reading(true);
  const std::string chunk(1 << 16, 'x');
  for(int i = 0; i < 256; i++)
    s.param("/text")->push_value(chunk);
  c.send_text("{\"COMMAND\":\"START_OSC_STREAMING\",\"DATA\":{\"LOCAL_SERVER_PORT\":"
              + std::to_string(sink.port()) + ",\"LOCAL_SENDER_PORT\":0}}");
  std::this_thread::sleep_for(300ms);
  s.param("/f")->push_value(1.f); // sent after all of them
  const bool overtook = sink.wait_messages(1, 500);

  c.pause_reading(false);
  bool arrived = false;
  std::size_t texts = 0;
  for(int i = 0; i < 500 && !arrived; i++)
  {
    std::this_thread::sleep_for(10ms);
    for(auto& f : c.take())
    {
      if(f.text)
        continue;
      if(f.data.size() > 60000)
        texts++;
      else if(!ws_client::messages({f}, "/f").empty())
        arrived = texts == 256; // on the WebSocket, behind all that waited
    }
    std::lock_guard lock{sink.mutex};
    if(!sink.messages.empty())
      break;
  }
  // Once nothing waits, the values go over UDP
  std::this_thread::sleep_for(200ms);
  sink.clear();
  s.param("/f")->push_value(2.f);
  const bool streams = sink.wait_messages(1, 1000);
  std::printf("stream-order: %s: the value sent last came over UDP before the %zu that waited: %d; behind them on the WebSocket: %d; UDP once nothing waits: %d\n",
              s.name(), texts, int(overtook), int(arrived), int(streams));
  CHECK(!overtook);
  CHECK(arrived);
  CHECK(streams);
}

// A node is removed and another one added at the same address. Who listened
// to the first does not listen to the second: the server forgets the listen
// with the node, and a client that follows the address asks again when
// PATH_ADDED says it is back.
TEST_CASE("WebSocket: a removed node loses who listened to it", "[removed-listen]")
{
  const bool use_asio = GENERATE(false, true);
  server_under_test s{use_asio, [](auto& root) {
    add_float(root, "/group/f", 0.5f);
    add_float(root, "/keep", 0.5f);
  }};
  ws_client c{s.ws()};
  REQUIRE(c.connected());
  c.command("LISTEN", "/group/f");
  c.command("LISTEN", "/keep");
  std::this_thread::sleep_for(300ms);
  auto& root = s.dev().get_root_node();
  root.remove_child("group");
  std::this_thread::sleep_for(300ms);
  add_float(root, "/group/f", 0.5f);
  std::this_thread::sleep_for(300ms);
  c.take();
  s.param("/group/f")->push_value(0.75f);
  s.param("/keep")->push_value(0.75f);
  std::this_thread::sleep_for(400ms);
  auto frames = c.take();
  const auto inherited = ws_client::messages(frames, "/group/f").size();
  const auto kept = ws_client::messages(frames, "/keep").size();
  c.command("LISTEN", "/group/f");
  std::this_thread::sleep_for(300ms);
  s.param("/group/f")->push_value(0.25f);
  std::this_thread::sleep_for(400ms);
  const auto asked = ws_client::messages(c.take(), "/group/f").size();
  std::printf("removed-listen: %s: after /group was removed and added again: %zu value(s) of /group/f without a new LISTEN, %zu of /keep; after a new LISTEN: %zu\n",
              s.name(), inherited, kept, asked);
  CHECK(inherited == 0);
  CHECK(kept == 1);
  CHECK(asked == 1);
}

TEST_CASE("Mirror: a client asks again for what it follows when the node comes back", "[listen-again]")
{
  SECTION("against a server written by hand: LISTEN is sent again after PATH_ADDED")
  {
    changing_server s;
    mirror_under_test m{s.url()};
    REQUIRE(m.updated);
    REQUIRE(m.wait([&] { return m.alive("/f"); }));
    m.node("/f")->get_parameter()->add_callback([](const ossia::value&) {});
    REQUIRE(m.wait([&] { return s.count_received("\"LISTEN\"") == 1; }));
    s.send_text(R"({"COMMAND":"PATH_REMOVED","DATA":"/f"})");
    m.wait([] { return false; }, 300);
    s.send_text(R"({"COMMAND":"PATH_ADDED","DATA":"/f"})");
    const bool again = m.wait([&] { return s.count_received("\"LISTEN\"") == 2; }, 2000);
    std::printf("listen-again: LISTEN sent %d time(s) for /f\n", s.count_received("\"LISTEN\""));
    CHECK(again);
  }
  SECTION("against a server of this library: the values of the node that came back arrive")
  {
    const bool use_asio = GENERATE(false, true);
    server_under_test s{use_asio, [](auto& root) { add_float(root, "/group/f", 0.5f); }};
    mirror_under_test m{"ws://127.0.0.1:" + std::to_string(s.ws())};
    REQUIRE(m.updated);
    REQUIRE(m.wait([&] { return m.alive("/group/f"); }));
    std::atomic<int> called{0};
    m.node("/group/f")->get_parameter()->add_callback([&](const ossia::value&) { called++; });
    m.wait([] { return false; }, 1500);
    auto& root = s.dev().get_root_node();
    root.remove_child("group");
    m.wait([&] { return !m.alive("/group/f"); }, 2000);
    add_float(root, "/group/f", 0.5f);
    REQUIRE(m.wait([&] { return m.alive("/group/f"); }, 3000));
    m.wait([] { return false; }, 1500);
    s.param("/group/f")->push_value(0.75f);
    const bool arrived = m.wait([&] { return m.value("/group/f") == 0.75f; }, 2000);
    std::printf("listen-again: %s: the value of the node that came back arrived %d\n", s.name(),
                int(arrived));
    CHECK(arrived);
  }
}
