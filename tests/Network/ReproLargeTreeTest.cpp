// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The client of ossia (oscquery_mirror_protocol, what ossia.client and the
// mDNS directory of ossia-max build) against a server that takes its time:
// a burst of PATH_CHANGED, and a tree read in more than 3 s. The server is the
// one of the large tree bench (LargeTreeCommon.hpp), on the loopback.

#include "client_mirror.hpp"
#include "LargeTreeCommon.hpp"

#include "include_catch.hpp"

#include <ossia-c/ossia-c.h>

#include <ossia/detail/logger.hpp>

#include <spdlog/sinks/callback_sink.h>

#include <functional>
#include <string_view>

using namespace large_tree;

namespace
{
// A mirror polled as ossia-max polls it
struct polled_mirror
{
  std::unique_ptr<ossia::net::generic_device> dev;
  ossia::oscquery::oscquery_mirror_protocol* mirror{};
  std::atomic_bool polling{true};
  std::thread poller;
  bool updated{};

  explicit polled_mirror(const std::string& url)
  {
    auto p = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
        url, bench_server::free_udp_port());
    mirror = p.get();
    dev = std::make_unique<ossia::net::generic_device>(std::move(p), "large_tree");
    // Read before anything polls it, as oscquery_connect_attempt does: once
    // polled, the tree read again waits for a poll
    updated = mirror->update(dev->get_root_node());
    ossia::max_binding::polled_oscquery_mirror(*dev);
    poller = std::thread([this] {
      while(polling)
      {
        mirror->run_commands();
        std::this_thread::sleep_for(5ms);
      }
    });
  }
  ~polled_mirror()
  {
    polling = false;
    poller.join();
    dev.reset();
  }
  long tracks()
  {
    auto n = ossia::net::find_node(dev->get_root_node(), "/tracks");
    return n ? long(n->children().size()) : 0;
  }
};

// Until the server has no reading under way and done() holds, ms at most
bool settle(bench_server& s, const std::function<bool()>& done, int ms)
{
  for(int t = 0; t < ms; t += 50)
  {
    std::this_thread::sleep_for(50ms);
    if(s.readings_open == 0 && done())
    {
      // nothing more comes
      std::this_thread::sleep_for(300ms);
      if(s.readings_open == 0 && done())
        return true;
    }
  }
  return false;
}

tree_shape small_shape()
{
  tree_shape sh;
  sh.base_tracks = 2;
  sh.tracks = 10;
  sh.devices = 1;
  sh.parameters = 2;
  return sh;
}
}

// Proposal, line 158: at PATH_CHANGED the client asks for the structure of
// that address. While a reading of a path is under way, a PATH_CHANGED of the
// same path gives one more reading, after it; a reading of an ancestor covers
// the path only if it was asked after the PATH_CHANGED, else one more reading
// of the ancestor is queued. At most two HTTP connections at a time, one for
// the tree, one for the values.
TEST_CASE("Mirror: a burst of PATH_CHANGED on a slow server", "[path-changed-burst]")
{
  synthetic_tree tree{small_shape()};
  tree.present = tree.shape.base_tracks;
  bench_server s{tree, 0};
  s.host_ms_per_tree_reading = 400;
  polled_mirror m{s.url()};
  REQUIRE(m.updated);
  REQUIRE(m.tracks() == 2);

  auto is_tracks = [](const reading& r) { return r.target == "/tracks"; };
  auto all_done = [] { return true; };

  SECTION("Ten PATH_CHANGED during one reading: one reading more")
  {
    for(int i = 0; i < 10; i++)
    {
      tree.present++;
      s.path_changed("/tracks");
      std::this_thread::sleep_for(10ms);
    }
    const bool settled = settle(s, [&] { return m.tracks() == 12; }, 15000);
    std::printf("path-changed-burst: 10 PATH_CHANGED, readings of /tracks %d, at once %d, "
                "tracks %ld, settled %d\n",
                s.count("/tracks"), s.overlap(is_tracks), m.tracks(), int(settled));
    CHECK(settled);
    CHECK(s.count("/tracks") == 2);
    CHECK(s.overlap(is_tracks) == 1);
    CHECK(m.tracks() == 12);
  }

  SECTION("An ancestor's reading asked before the change: the ancestor read again")
  {
    s.path_changed("/tracks");
    std::this_thread::sleep_for(100ms); // under way
    s.path_changed("/tracks/1");
    std::this_thread::sleep_for(20ms);
    s.path_changed("/tracks/0");
    const bool settled = settle(s, all_done, 15000);
    std::printf("path-changed-burst: ancestor under way: /tracks %d, /tracks/1 %d, /tracks/0 %d\n",
                s.count("/tracks"), s.count("/tracks/1"), s.count("/tracks/0"));
    CHECK(settled);
    CHECK(s.count("/tracks") == 2);
    CHECK(s.count("/tracks/1") == 0);
    CHECK(s.count("/tracks/0") == 0);
  }

  SECTION("An ancestor's reading asked after the change covers the path")
  {
    s.path_changed("/tracks/1");
    std::this_thread::sleep_for(100ms); // under way
    s.path_changed("/tracks/0");        // waits
    std::this_thread::sleep_for(20ms);
    s.path_changed("/tracks");          // waits, and covers /tracks/0
    std::this_thread::sleep_for(20ms);
    s.path_changed("/tracks/1");        // covered by /tracks, asked after
    const bool settled = settle(s, all_done, 15000);
    std::printf("path-changed-burst: ancestor waiting: /tracks/1 %d, /tracks/0 %d, /tracks %d\n",
                s.count("/tracks/1"), s.count("/tracks/0"), s.count("/tracks"));
    CHECK(settled);
    CHECK(s.count("/tracks/1") == 1);
    CHECK(s.count("/tracks/0") == 0);
    CHECK(s.count("/tracks") == 1);
  }

  SECTION("At most two HTTP connections, one for the tree, one for the values")
  {
    auto node = ossia::net::find_node(m.dev->get_root_node(), "/tracks/0/volume");
    REQUIRE(node);
    REQUIRE(node->get_parameter());
    for(int i = 0; i < 10; i++)
    {
      tree.present++;
      s.path_changed("/tracks");
      for(int k = 0; k < 5; k++)
        m.mirror->request(*node->get_parameter());
      std::this_thread::sleep_for(10ms);
    }
    auto values = [&] {
      std::lock_guard lock{s.stats_mutex};
      return int(std::count_if(s.readings.begin(), s.readings.end(), [](const reading& r) {
        return r.target.find("?VALUE") != std::string::npos;
      }));
    };
    const bool settled = settle(s, [&] { return values() == 50 && m.tracks() == 12; }, 20000);
    const int tree_at_once = s.overlap([](const reading& r) { return r.tree(); });
    const int values_at_once = s.overlap(
        [](const reading& r) { return r.target.find("?VALUE") != std::string::npos; });
    std::printf("path-changed-burst: HTTP connections at once %d, tree readings at once %d, "
                "value reads at once %d, value reads %d, tracks %ld\n",
                s.http_open_max.load(), tree_at_once, values_at_once, values(), m.tracks());
    CHECK(settled);
    CHECK(s.http_open_max <= 2);
    CHECK(tree_at_once == 1);
    CHECK(values_at_once == 1);
    CHECK(values() == 50);
    CHECK(m.tracks() == 12);
  }
}

// Between the moment a reading is answered and the end of its request, its
// answer is applied, and who waits for it goes on. A PATH_CHANGED then is
// newer than all the answer says, but the reading of its address is enough:
// the ancestor just read is not read once more. Here the change is sent from
// what the mirror, not polled, calls while it has the answer, on the HTTP
// thread, which waits there until the mirror has the change.
TEST_CASE("Mirror: a PATH_CHANGED while an ancestor's answer is applied", "[path-changed-answered]")
{
  synthetic_tree tree{small_shape()};
  tree.present = tree.shape.base_tracks;
  bench_server s{tree, 0};

  struct sent_change
  {
    bench_server& s;
    std::string path;
    std::atomic_bool armed{false}, sent{false}, received{false};
    void send()
    {
      if(!armed || sent.exchange(true))
        return;
      s.path_changed(path);
      for(int t = 0; t < 2000 && !received; t++)
        std::this_thread::sleep_for(1ms);
    }
    void on_created(ossia::net::node_base&) { send(); }
  } change{s};

  // The mirror logs a message once it took it
  auto sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
      [&](const spdlog::details::log_msg& m) {
    const std::string_view text{m.payload.data(), m.payload.size()};
    if(change.sent && text.find("PATH_CHANGED") != std::string_view::npos)
      change.received = true;
  });
  auto p = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
      s.url(), bench_server::free_udp_port());
  auto* mirror = p.get();
  p->set_logger(ossia::net::network_logger{
      std::make_shared<ossia::logger_type>("mirror", sink), nullptr});
  mirror->set_command_callback([&] { change.send(); });
  ossia::net::generic_device dev{std::move(p), "large_tree"};
  dev.on_node_created.connect<&sent_change::on_created>(change);
  for(int t = 0; t < 2000 && s.ws_open == 0; t++)
    std::this_thread::sleep_for(1ms);
  std::this_thread::sleep_for(50ms);

  SECTION("The tree")
  {
    // Sent as the first node of the tree is made
    change.path = "/tracks";
    change.armed = true;
    REQUIRE(mirror->update(dev.get_root_node()));
    REQUIRE(change.received);
    CHECK(settle(s, [] { return true; }, 15000));
    std::printf("path-changed-answered: the tree: / %d, /tracks %d\n", s.count("/"),
                s.count("/tracks"));
    CHECK(s.count("/") == 1);
    CHECK(s.count("/tracks") == 1);
  }

  SECTION("An address")
  {
    REQUIRE(mirror->update(dev.get_root_node()));
    REQUIRE(settle(s, [] { return true; }, 15000));
    // Sent as the mirror says it has changes to apply, those of /tracks
    change.path = "/tracks/1";
    change.armed = true;
    s.path_changed("/tracks");
    CHECK(settle(s, [&] { return change.received.load(); }, 15000));
    std::printf("path-changed-answered: an address: /tracks %d, /tracks/1 %d\n",
                s.count("/tracks"), s.count("/tracks/1"));
    CHECK(s.count("/tracks") == 1);
    CHECK(s.count("/tracks/1") == 1);
  }
  dev.on_node_created.disconnect<&sent_change::on_created>(change);
}

// A polled mirror (ossia-max) is read and changed by the thread that polls it:
// every change of the tree a server sends is applied by run_commands(). The
// tree read again (update(), update_async(): the "update" message of
// ossia.client, a connection by URL) must be applied there too, not on the
// HTTP thread while the polling thread walks the tree. Run it under TSan and
// ASan.
TEST_CASE("Mirror: the tree read again while the polling thread walks it", "[namespace-reread]")
{
  tree_shape sh;
  sh.base_tracks = 16;
  sh.tracks = 0;
  synthetic_tree tree{sh};
  bench_server s{tree, 0};
  auto p = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
      s.url(), bench_server::free_udp_port());
  auto* mirror = p.get();
  auto dev = std::make_unique<ossia::net::generic_device>(std::move(p), "large_tree");
  auto& root = dev->get_root_node();
  // Read once before anything polls it, as oscquery_connect_attempt does
  REQUIRE(mirror->update(root));
  ossia::max_binding::polled_oscquery_mirror(*dev);

  std::atomic_bool stop{false};
  std::atomic_long walks{0};
  std::size_t names = 0;
  std::thread owner([&] {
    while(!stop)
    {
      mirror->run_commands();
      for(auto* n : ossia::net::list_all_children(&root))
      {
        names += n->get_name().size();
        if(auto* param = n->get_parameter())
          (void)param->value();
      }
      walks++;
    }
  });

  int answered = 0;
  for(int i = 0; i < 5; i++)
  {
    auto fut = mirror->update_async(root);
    if(fut.wait_for(std::chrono::seconds(20)) == std::future_status::ready)
    {
      try
      {
        fut.get();
        answered++;
      }
      catch(...)
      {
      }
    }
  }
  stop = true;
  owner.join();
  const long leaves = count_leaves(root);
  std::printf("namespace-reread: %d of 5 readings applied, %ld walks of the tree, leaves %ld of %ld\n",
              answered, walks.load(), leaves, tree.leaves());
  CHECK(answered == 5);
  CHECK(leaves == tree.leaves());
}

// The polling thread is Max's main thread: a large reading is applied there
// in slices of the budget, not whole (a reading of the tracks of a Live set of
// 64 tracks takes 110 to 120 ms whole, the tree read again 300 ms).
TEST_CASE("Mirror: a polled mirror applies a large reading in slices", "[sliced-apply]")
{
  tree_shape sh;
  sh.base_tracks = 16;
  sh.tracks = 16;
  synthetic_tree tree{sh};
  tree.present = sh.base_tracks;
  bench_server s{tree, 0};
  auto p = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
      s.url(), bench_server::free_udp_port());
  auto* mirror = p.get();
  auto dev = std::make_unique<ossia::net::generic_device>(std::move(p), "large_tree");
  auto& root = dev->get_root_node();
  REQUIRE(mirror->update(root));
  ossia::max_binding::polled_oscquery_mirror(*dev);
  auto tracks = [&] {
    auto n = ossia::net::find_node(root, "/tracks");
    return n ? long(n->children().size()) : 0;
  };

  double longest_ms = 0;
  int calls_left_work = 0;
  auto poll_until = [&](const std::function<bool()>& done) {
    const auto t0 = clock_type::now();
    while(seconds_since(t0) < 30)
    {
      const auto c0 = clock_type::now();
      const bool more = mirror->run_commands_for(std::chrono::milliseconds(10));
      longest_ms = std::max(
          longest_ms, std::chrono::duration<double, std::milli>(clock_type::now() - c0).count());
      if(more)
        calls_left_work++;
      else if(done())
        return true;
      else
        std::this_thread::sleep_for(2ms);
    }
    return false;
  };

  tree.present = sh.base_tracks + sh.tracks;
  s.path_changed("/tracks");
  const bool read = poll_until([&] { return tracks() == tree.present; });
  const int reading_calls = calls_left_work;
  auto fut = mirror->update_async(root);
  const bool reread = poll_until(
      [&] { return fut.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
  const long leaves = count_leaves(root);
  std::printf("sliced-apply: tracks reading applied %d, in %d calls that left work; tree read again "
              "%d; longest call %.1f ms; leaves %ld of %ld\n",
              int(read), reading_calls, int(reread), longest_ms, leaves, tree.leaves());
  CHECK(read);
  CHECK(reread);
  CHECK(reading_calls >= 2);
  CHECK(longest_ms < 40);
  CHECK(leaves == tree.leaves());
}

// The limit on the tree that ossia.client gives (its @max_tree_bytes) to a
// connection by URL (oscquery_connect_attempt) and by name (oscquery_directory)
TEST_CASE("Mirror: the largest tree of ossia.client", "[large-tree][max-tree-bytes]")
{
  tree_shape sh;
  sh.base_tracks = 1;
  sh.tracks = 0;
  sh.devices = 1;
  sh.parameters = 4;
  synthetic_tree tree{sh};
  bench_server s{tree, 0};
  std::string json;
  REQUIRE(tree.json("/", json));
  const std::size_t size = json.size();

  SECTION("By URL")
  {
    auto connect = [&](std::size_t limit, std::string& error) {
      ossia::max_binding::oscquery_connect_attempt a{s.url(), "limit", "judge", false, limit};
      a.wait_until(clock_type::now() + 10s);
      auto dev = a.take();
      error = a.error();
      return dev;
    };
    std::string error;
    CHECK(connect(size - 1, error) == nullptr);
    CHECK(error.find("larger than " + std::to_string(size - 1) + " bytes") != std::string::npos);
    CHECK(connect(size, error) != nullptr);
    // 0: the mirror's default
    CHECK(connect(0, error) != nullptr);
  }

  SECTION("By name")
  {
    using directory = ossia::max_binding::oscquery_directory;
    directory d;
    d.inject(true, "limit", "127.0.0.1", std::to_string(s.port));
    auto until = [&](directory::status wanted, std::size_t limit) {
      std::shared_ptr<ossia::net::generic_device> dev;
      directory::status st{};
      const auto t0 = clock_type::now();
      do
      {
        d.poll();
        dev = d.request("limit", &st, limit);
        std::this_thread::sleep_for(10ms);
      } while(st != wanted && seconds_since(t0) < 10);
      CHECK(st == wanted);
      return dev;
    };
    CHECK(until(directory::status::failed, size - 1) == nullptr);
    // 0 leaves the limit given: the next build fails too
    const int readings = s.count("/");
    const auto t0 = clock_type::now();
    directory::status st{};
    while(s.count("/") == readings && seconds_since(t0) < 10)
    {
      d.poll();
      d.request("limit", &st, 0);
      std::this_thread::sleep_for(10ms);
    }
    CHECK(s.count("/") > readings);
    CHECK(until(directory::status::failed, 0) == nullptr);
    // Raised: the next build reads the tree
    auto dev = until(directory::status::ready, size);
    REQUIRE(dev);
    auto* mirror = ossia::max_binding::polled_oscquery_mirror(*dev);
    REQUIRE(mirror);
    CHECK(mirror->max_tree_bytes() == size);
    // Connected: the mirror takes the limit for its next readings
    d.request("limit", &st, size + 1);
    CHECK(mirror->max_tree_bytes() == size + 1);
  }
}

// The connection of ossia-max (oscquery_connect_attempt, by name or by URL)
// to a server that takes more than 3 s to give its tree, as Live does with a
// set of 64 tracks: it connects. A tree that fails ends the attempt at once;
// a reading given up is closed.
TEST_CASE("Mirror: a tree read in more than 3 s", "[large-tree]")
{
  tree_shape sh;
  sh.base_tracks = 16;
  sh.tracks = 0;
  synthetic_tree tree{sh};
  bench_server s{tree, 0};

  SECTION("The attempt connects, then holds")
  {
    s.host_ms_per_tree_reading = 3500;
    const auto t0 = clock_type::now();
    ossia::max_binding::oscquery_connect_attempt a{s.url(), "large_tree", "judge"};
    while(!a.done() && seconds_since(t0) < 60)
      std::this_thread::sleep_for(10ms);
    auto dev = a.take();
    const double took = seconds_since(t0);
    long leaves = dev ? count_leaves(dev->get_root_node()) : 0;
    bool held = false;
    if(dev)
    {
      auto* mirror = ossia::max_binding::polled_oscquery_mirror(*dev);
      const auto c0 = clock_type::now();
      while(mirror->connected() && seconds_since(c0) < 2)
      {
        mirror->run_commands();
        std::this_thread::sleep_for(10ms);
      }
      held = mirror->connected();
    }
    const int client = client_connections(s.port);
    std::printf("large-tree: connected %d in %.2f s (%s), leaves %ld of %ld, held 2 s %d, "
                "websockets %zu, client connections %d\n",
                int(bool(dev)), took, a.error().c_str(), leaves, tree.leaves(), int(held),
                s.ws_records.size(), client);
    REQUIRE(dev);
    CHECK(leaves == tree.leaves());
    CHECK(held);
    CHECK(s.ws_records.size() == 1);
    CHECK(client == 1); // the WebSocket
  }

  SECTION("A tree that fails ends the attempt at once")
  {
    s.root_status = 500;
    const auto t0 = clock_type::now();
    ossia::max_binding::oscquery_connect_attempt a{s.url(), "large_tree", "judge"};
    while(!a.done() && seconds_since(t0) < 60)
      std::this_thread::sleep_for(10ms);
    const double took = seconds_since(t0);
    auto dev = a.take();
    std::printf("large-tree: GET / answered 500: connected %d, attempt %.2f s (%s)\n",
                int(bool(dev)), took, a.error().c_str());
    CHECK(!dev);
    CHECK(took < 1.5);
  }

  SECTION("A reading given up is closed")
  {
    s.hold_root = true;
    auto p = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
        s.url(), bench_server::free_udp_port());
    auto* mirror = p.get();
    auto dev = std::make_unique<ossia::net::generic_device>(std::move(p), "large_tree");
    auto fut = mirror->update_async(dev->get_root_node());
    std::this_thread::sleep_for(500ms);
    const int during = client_connections(s.port);
    dev.reset();
    std::this_thread::sleep_for(300ms);
    const int after = client_connections(s.port);
    std::printf("large-tree: tree never answered: client connections %d, after the mirror %d\n",
                during, after);
    CHECK(during == 2); // the WebSocket, the reading
    CHECK(after == 0);
  }
}

// Only the silence of the server counts against the reading of a tree, not how
// long a large one takes to come. Three clocks bounded the whole reading: 30 s
// in the HTTP client, 35 s in the connection of ossia.client, 35 s in the
// Client of Unity. The readings run side by side: the case takes that of the
// longest, 40 s.
TEST_CASE("Mirror: only the silence of the server ends the reading of a tree", "[large-tree][slow-tree]")
{
  tree_shape sh;
  sh.base_tracks = 2;
  sh.tracks = 0;
  sh.devices = 2;
  sh.parameters = 8;
  synthetic_tree tree{sh};
  // 41 pieces, a second apart: longer than each clock, never silent
  bench_server slow{tree, 0};
  slow.root_pieces = 41;
  // Three of these pieces, then nothing, the connection open
  bench_server stalled{tree, 0};
  stalled.root_pieces = 41;
  stalled.root_stop_after = 3;
  // An answer that is no tree: nothing comes after it
  bench_server broken{tree, 0};
  broken.root_text = "{ not a tree";

  struct outcome
  {
    bool read{};
    int tracks{-1};
    double took{};
    std::string error;
  };
  const auto t0 = clock_type::now();
  constexpr double patience = 70;

  // ossia.client
  auto max = [&](bench_server& s, const char* name) {
    outcome o;
    ossia::max_binding::oscquery_connect_attempt a{s.url(), name};
    if(!a.wait_until(t0 + 70s))
      o.error = "still waiting";
    else
    {
      auto dev = a.take();
      o.read = dev != nullptr;
      o.error = a.error();
      if(dev)
        if(auto* n = ossia::net::find_node(dev->get_root_node(), "/tracks"))
          o.tracks = int(n->children().size());
    }
    o.took = seconds_since(t0);
    return o;
  };
  // The Client of Unity: the loop of Client.cs, with its treeTimeoutMs
  auto unity = [&](bench_server& s, const char* name) {
    outcome o;
    auto* dev = ossia_device_create(
        ossia_protocol_oscquery_mirror_create(s.url().c_str()), name);
    if(!dev)
      return o;
    int r = -1;
#if defined(OSSIA_C_HAS_TREE_SILENCE)
    while(r == -1 && ossia_device_tree_silence(dev) < 35000 && seconds_since(t0) < patience)
#else
    const auto asked = clock_type::now();
    while(r == -1 && seconds_since(asked) < 35)
#endif
      r = ossia_device_update_namespace_for(dev, 50);
    o.took = seconds_since(t0);
    o.read = r == 1;
    o.error = "read " + std::to_string(r);
    if(auto* n = ossia_node_find(ossia_device_get_root_node(dev), "/tracks"))
      o.tracks = int(ossia_node_child_size(n));
    ossia_device_free(dev);
    return o;
  };

  outcome max_slow, max_stalled, max_broken, unity_slow, unity_stalled, unity_broken;
  std::vector<std::thread> threads;
  threads.emplace_back([&] { max_slow = max(slow, "max_slow"); });
  threads.emplace_back([&] { max_stalled = max(stalled, "max_stalled"); });
  threads.emplace_back([&] { max_broken = max(broken, "max_broken"); });
  threads.emplace_back([&] { unity_slow = unity(slow, "unity_slow"); });
  threads.emplace_back([&] { unity_stalled = unity(stalled, "unity_stalled"); });
  threads.emplace_back([&] { unity_broken = unity(broken, "unity_broken"); });
  for(auto& t : threads)
    t.join();

  auto print = [](const char* what, const outcome& o) {
    std::printf("slow-tree: %s: read %d after %.1f s, %d tracks (%s)\n", what, int(o.read),
                o.took, o.tracks, o.error.c_str());
  };
  print("ossia.client, a tree sent for 40 s", max_slow);
  print("Unity, a tree sent for 40 s", unity_slow);
  print("ossia.client, silent after 2 s", max_stalled);
  print("Unity, silent after 2 s", unity_stalled);
  print("ossia.client, no tree in the answer", max_broken);
  print("Unity, no tree in the answer", unity_broken);

  // Sent without a silence: read whole, however long it takes
  for(const auto* o : {&max_slow, &unity_slow})
  {
    CHECK(o->read);
    CHECK(o->tracks == 2);
    CHECK(o->took > 38);
  }
  // Silent for good: given up some 30 s after the last piece, not before and
  // not never
  for(const auto* o : {&max_stalled, &unity_stalled})
  {
    CHECK_FALSE(o->read);
    CHECK(o->took > 28);
    CHECK(o->took < 45);
  }
  // The error says why: not the status of the header, which was a good one
  CHECK(max_stalled.error.find("timeout") != std::string::npos);
  CHECK(max_stalled.error.find("status") == std::string::npos);
  // Answered, and nothing to build: not waited for without end
  for(const auto* o : {&max_broken, &unity_broken})
  {
    CHECK_FALSE(o->read);
    CHECK(o->took < 45);
  }
}

// The client of Unity (ossia-unity3d, Client.cs) reads the tree through the C
// API, on a thread of its own: ossia_device_update_namespace waited 3 s, and a
// tree served in more took the attempt down, then a new one, without end. The
// wait is now the caller's, in steps: Client.cs waits 35 s, as ossia.client
// does, and gives up between two steps when Play stops.
TEST_CASE("Mirror: the C API waits for a tree read in more than 3 s", "[large-tree-c]")
{
  tree_shape sh;
  sh.base_tracks = 16;
  sh.tracks = 0;
  synthetic_tree tree{sh};
  bench_server s{tree, 0};
  auto* proto = ossia_protocol_oscquery_mirror_create(s.url().c_str());
  REQUIRE(proto);
  auto* dev = ossia_device_create(proto, "large_tree_c");
  REQUIRE(dev);

  SECTION("A tree served in 3.5 s is read")
  {
    s.host_ms_per_tree_reading = 3500;
    const auto t0 = clock_type::now();
#if defined(OSSIA_C_HAS_UPDATE_NAMESPACE_FOR)
    int r = -1;
    while(r == -1 && seconds_since(t0) < 35)
      r = ossia_device_update_namespace_for(dev, 50);
#else
    const int r = ossia_device_update_namespace(dev);
#endif
    const double took = seconds_since(t0);
    auto* tracks = ossia_node_find(ossia_device_get_root_node(dev), "/tracks");
    const int n = tracks ? int(ossia_node_child_size(tracks)) : 0;
    // The steps wait for one reading: none asks for the tree again, and
    // nothing is still being read once it came (a reading is counted when it
    // ends)
    std::this_thread::sleep_for(500ms);
    const int readings = s.count_if([](const reading& rd) { return rd.tree(); });
    const int open = s.readings_open;
    std::printf("large-tree-c: tree served in 3.5 s: read %d in %.2f s, %d tracks of 16, %d "
                "reading(s) of the tree, %d still under way\n",
                r, took, n, readings, open);
    CHECK(r == 1);
    CHECK(n == 16);
    CHECK(readings == 1);
    CHECK(open == 0);
    ossia_device_free(dev);
  }

  SECTION("A step returns at its bound, and the reading is given up by freeing the device")
  {
    s.hold_root = true;
    const auto t0 = clock_type::now();
#if defined(OSSIA_C_HAS_UPDATE_NAMESPACE_FOR)
    const int r = ossia_device_update_namespace_for(dev, 100);
#else
    const int r = ossia_device_update_namespace(dev) ? 1 : -1;
#endif
    const double step = seconds_since(t0);
    const auto t1 = clock_type::now();
    ossia_device_free(dev);
    const double freed = seconds_since(t1);
    std::printf("large-tree-c: tree never served: step %d after %.2f s, device freed in %.2f s\n",
                r, step, freed);
    CHECK(r == -1);
    CHECK(step < 0.5);
    CHECK(freed < 1.0);
  }
}
