// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// set_max_tree_bytes and set_max_tree_leaves of the OSCQuery client
// (oscquery_mirror_protocol): a tree, or a subtree read after a PATH_CHANGED,
// larger than the limit or with more leaves is not built, and update_async's
// future gets a tree_too_large_error; HOST_INFO is settled when that future
// is. The mirror is polled, as a host that applies
// the tree on its own thread polls it. The server is the one of the large tree
// bench (LargeTreeCommon.hpp), on the loopback.
#include "LargeTreeCommon.hpp"

#include <ossia/network/exceptions.hpp>

#include "include_catch.hpp"

using namespace large_tree;
using namespace std::chrono_literals;

namespace
{
struct polled_mirror
{
  std::unique_ptr<ossia::net::generic_device> dev;
  ossia::oscquery::oscquery_mirror_protocol* mirror{};

  // max_bytes: 0 for the default; max_leaves: 0 for none
  polled_mirror(const std::string& url, std::size_t max_bytes, std::size_t max_leaves = 0)
  {
    auto p = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
        url, bench_server::free_udp_port());
    mirror = p.get();
    CHECK(mirror->max_tree_bytes() == ossia::oscquery::oscquery_mirror_protocol::default_max_tree_bytes);
    CHECK(mirror->max_tree_leaves() == 0);
    if(max_bytes)
      mirror->set_max_tree_bytes(max_bytes);
    if(max_leaves)
      mirror->set_max_tree_leaves(max_leaves);
    mirror->set_polled(true);
    dev = std::make_unique<ossia::net::generic_device>(std::move(p), "limit");
  }

  // Polls until done() is true, ms at most, counted on the clock and not in
  // steps: a sleep lasts longer than asked, under Windows most of all
  template <typename F>
  bool poll_until_true(F done, int ms)
  {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    for(;;)
    {
      mirror->run_commands_for(std::chrono::milliseconds(5));
      if(done())
        return true;
      if(std::chrono::steady_clock::now() >= end)
        return false;
      std::this_thread::sleep_for(5ms);
    }
  }
  // Polls until f is ready, ms at most
  bool poll_until(std::future<void>& f, int ms)
  {
    return poll_until_true(
        [&f] { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; },
        ms);
  }
  // Polls until HOST_INFO is read, ms at most
  bool poll_until_host_info(int ms)
  {
    return poll_until_true([this] { return mirror->host_info_read(); }, ms);
  }
  void poll_for(int ms)
  {
    poll_until_true([] { return false; }, ms);
  }
  long tracks()
  {
    auto n = ossia::net::find_node(dev->get_root_node(), "/tracks");
    return n ? long(n->children().size()) : -1;
  }
};

tree_shape small_shape(int tracks)
{
  tree_shape s;
  s.base_tracks = tracks;
  s.tracks = 0;
  s.devices = 2;
  s.parameters = 8;
  return s;
}

std::size_t json_size(synthetic_tree& t, const std::string& path)
{
  std::string out;
  REQUIRE(t.json(path, out));
  return out.size();
}

// Its leaves, each with a TYPE, as a host counts them in the text
std::size_t json_leaves(synthetic_tree& t, const std::string& path)
{
  std::string out;
  REQUIRE(t.json(path, out));
  std::size_t n = 0;
  for(auto at = out.find("\"TYPE\""); at != std::string::npos; at = out.find("\"TYPE\"", at + 6))
    ++n;
  return n;
}
}

TEST_CASE("Mirror tree limit: a tree larger than the limit is refused", "[mirror-tree-limit]")
{
  synthetic_tree tree{small_shape(2)};
  bench_server srv{tree, 0};
  const std::size_t size = json_size(tree, "/");
  INFO("tree of " << size << " bytes");

  {
    polled_mirror m{srv.url(), size - 1};
    auto f = m.mirror->update_async(m.dev->get_root_node());
    REQUIRE(m.poll_until(f, 5000));
    bool caught = false;
    try
    {
      f.get();
    }
    catch(const ossia::oscquery::tree_too_large_error& e)
    {
      caught = true;
      CHECK(e.kind == ossia::oscquery::tree_too_large_error::limit_kind::bytes);
      CHECK(e.limit == size - 1);
      CHECK(std::string(e.what()).find("larger than " + std::to_string(size - 1) + " bytes")
            != std::string::npos);
      // A connection_error to whoever catches those
      CHECK(dynamic_cast<const ossia::connection_error*>(&e) != nullptr);
    }
    catch(...)
    {
    }
    CHECK(caught);
    CHECK(m.tracks() == -1);
    // HOST_INFO, asked with the tree, is read all the same
    CHECK(m.poll_until_host_info(5000));
    CHECK(m.mirror->get_host_info().name == "large_tree");
  }

  // A tree of the limit exactly: read
  {
    polled_mirror m{srv.url(), size};
    auto f = m.mirror->update_async(m.dev->get_root_node());
    REQUIRE(m.poll_until(f, 5000));
    CHECK_NOTHROW(f.get());
    m.poll_for(200);
    CHECK(m.tracks() == 2);
  }
}

TEST_CASE("Mirror tree limit: the tree of a large Live set is read by default", "[mirror-tree-limit][large-body]")
{
  // The size of the tree of a Live set of 26 tracks and 127 Max for Live
  // devices, 1,353,546 leaves: over 256 MiB. Its size only: a small tree,
  // filled up with spaces
  constexpr std::size_t live_set_bytes = 268'832'046;
  synthetic_tree tree{small_shape(2)};
  bench_server srv{tree, 0};
  srv.root_bytes = live_set_bytes;

  polled_mirror m{srv.url(), 0};
  auto f = m.mirror->update_async(m.dev->get_root_node());
  REQUIRE(m.poll_until(f, 60000));
  CHECK_NOTHROW(f.get());
  m.poll_until_true([&] { return m.tracks() == 2; }, 5000);
  CHECK(m.tracks() == 2);
  // The whole body was served
  std::size_t served = 0;
  srv.count_if([&](const reading& r) {
    if(r.target == "/")
      served = r.bytes;
    return false;
  });
  CHECK(served == live_set_bytes);
}

TEST_CASE("Mirror tree limit: a subtree larger than the limit is not read", "[mirror-tree-limit]")
{
  synthetic_tree tree{small_shape(1)};
  bench_server srv{tree, 0};
  const std::size_t root = json_size(tree, "/");
  tree.present = 2;
  const std::size_t both = json_size(tree, "/tracks");
  tree.present = 1;
  const std::size_t limit = (root + both) / 2;
  INFO("tree " << root << ", /tracks of two tracks " << both << ", limit " << limit);
  REQUIRE(root < limit);
  REQUIRE(limit < both);

  polled_mirror m{srv.url(), limit};
  auto f = m.mirror->update_async(m.dev->get_root_node());
  REQUIRE(m.poll_until(f, 5000));
  REQUIRE_NOTHROW(f.get());
  m.poll_for(200);
  REQUIRE(m.tracks() == 1);

  // A track more, over the limit: /tracks is read and refused
  tree.present = 2;
  srv.path_changed("/tracks");
  m.poll_until_true([&] { return srv.count("/tracks") >= 1; }, 5000);
  REQUIRE(srv.count("/tracks") == 1);
  m.poll_for(500);
  CHECK(m.tracks() == 1);

  // The limit raised: the same reading builds it
  m.mirror->set_max_tree_bytes(ossia::oscquery::oscquery_mirror_protocol::default_max_tree_bytes);
  srv.path_changed("/tracks");
  m.poll_until_true([&] { return m.tracks() >= 2; }, 5000);
  CHECK(m.tracks() == 2);
}

TEST_CASE("Mirror tree limit: the tree does not wait for HOST_INFO", "[mirror-tree-limit]")
{
  synthetic_tree tree{small_shape(1)};
  bench_server srv{tree, 0};
  srv.hold_host_info = true;

  // Both asked at once: a server that holds HOST_INFO, or a client slow to
  // reach it (::1 tried before 127.0.0.1 under Windows), does not hold the
  // tree back
  polled_mirror m{srv.url(), 0};
  auto f = m.mirror->update_async(m.dev->get_root_node());
  REQUIRE(m.poll_until(f, 500));
  CHECK_NOTHROW(f.get());
  CHECK(srv.count("/") == 1);
  CHECK_FALSE(m.mirror->host_info_read());
  m.poll_for(200);
  CHECK(m.tracks() == 1);

  // Its answer, when it comes, is taken
  srv.release_host_info();
  CHECK(m.poll_until_host_info(5000));
  CHECK(m.mirror->get_host_info().name == "large_tree");
}

TEST_CASE("Mirror tree limit: a server without HOST_INFO has its tree read", "[mirror-tree-limit]")
{
  synthetic_tree tree{small_shape(1)};
  bench_server srv{tree, 0};
  srv.host_info_status = 404;

  polled_mirror m{srv.url(), 0};
  auto f = m.mirror->update_async(m.dev->get_root_node());
  REQUIRE(m.poll_until(f, 5000));
  CHECK_NOTHROW(f.get());
  CHECK_FALSE(m.mirror->host_info_read());
  m.poll_for(200);
  CHECK(m.tracks() == 1);
}

TEST_CASE("Mirror tree limit: a tree with more leaves than the limit is not built", "[mirror-tree-limit]")
{
  synthetic_tree tree{small_shape(2)};
  bench_server srv{tree, 0};
  const std::size_t leaves = json_leaves(tree, "/");
  INFO("tree of " << leaves << " leaves");
  REQUIRE(leaves > 10);

  {
    polled_mirror m{srv.url(), 0, leaves - 1};
    auto f = m.mirror->update_async(m.dev->get_root_node());
    REQUIRE(m.poll_until(f, 5000));
    bool caught = false;
    try
    {
      f.get();
    }
    catch(const ossia::oscquery::tree_too_large_error& e)
    {
      caught = true;
      CHECK(e.kind == ossia::oscquery::tree_too_large_error::limit_kind::leaves);
      CHECK(e.limit == leaves - 1);
      CHECK(e.counted == leaves);
      CHECK(std::string(e.what()).find("has " + std::to_string(leaves) + " leaves, more than "
                                       + std::to_string(leaves - 1))
            != std::string::npos);
    }
    catch(...)
    {
    }
    CHECK(caught);
    m.poll_for(200);
    CHECK(m.tracks() == -1);
    CHECK(m.poll_until_host_info(5000));
  }

  // As many leaves as the limit: built
  {
    polled_mirror m{srv.url(), 0, leaves};
    auto f = m.mirror->update_async(m.dev->get_root_node());
    REQUIRE(m.poll_until(f, 5000));
    CHECK_NOTHROW(f.get());
    m.poll_for(200);
    CHECK(m.tracks() == 2);
  }
}

TEST_CASE("Mirror tree limit: a subtree with more leaves than the limit is not built", "[mirror-tree-limit]")
{
  synthetic_tree tree{small_shape(1)};
  bench_server srv{tree, 0};
  const std::size_t root = json_leaves(tree, "/");
  tree.present = 2;
  const std::size_t both = json_leaves(tree, "/tracks");
  tree.present = 1;
  const std::size_t limit = (root + both) / 2;
  INFO("tree " << root << " leaves, /tracks of two tracks " << both << ", limit " << limit);
  REQUIRE(root < limit);
  REQUIRE(limit < both);

  polled_mirror m{srv.url(), 0, limit};
  auto f = m.mirror->update_async(m.dev->get_root_node());
  REQUIRE(m.poll_until(f, 5000));
  REQUIRE_NOTHROW(f.get());
  m.poll_for(200);
  REQUIRE(m.tracks() == 1);

  tree.present = 2;
  srv.path_changed("/tracks");
  m.poll_until_true([&] { return srv.count("/tracks") >= 1; }, 5000);
  REQUIRE(srv.count("/tracks") == 1);
  m.poll_for(500);
  CHECK(m.tracks() == 1);

  m.mirror->set_max_tree_leaves(0);
  srv.path_changed("/tracks");
  m.poll_until_true([&] { return m.tracks() >= 2; }, 5000);
  CHECK(m.tracks() == 2);
}
