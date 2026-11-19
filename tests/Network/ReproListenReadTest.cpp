// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The client of ossia (oscquery_mirror_protocol) reads a value again after
// its LISTEN, on the same WebSocket, behind it: a value the server changes
// between the client's LISTEN and the moment it applies it is not lost.
//
// - [listen-read]: the server of an ossia.device, its network thread held
//   while the client sends its LISTEN and the value changes.
// - [listen-read-pairing]: 200 parameters at once, one in ten removed before
//   the server reads anything (their reads get no answer); each answer goes
//   to the parameter it was asked for, not to the next read in line. Run
//   under ThreadSanitizer too.
// - [listen-read-overtaken]: a value that comes before the answer is newer:
//   the answer is dropped.
// - [listen-read-fallback]: a server that answers nothing on the WebSocket
//   is read over HTTP; many reads at once, one reading of their tree.

#include "ReproCommon.hpp"
#include "LargeTreeCommon.hpp"

#include "include_catch.hpp"

#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <boost/asio/post.hpp>

#include <condition_variable>
#include <functional>

using namespace std::chrono_literals;
using mirror_t = ossia::oscquery::oscquery_mirror_protocol;

namespace
{
// The network thread of a server, held until released. The state is shared
// with the job that holds the thread, and the destructor waits for that job
// to end: it still locks the mutex after it is released.
struct hold
{
  struct state
  {
    std::mutex mutex;
    std::condition_variable cv;
    bool held{}, released{}, done{};
  };
  std::shared_ptr<state> st = std::make_shared<state>();

  explicit hold(ossia::net::network_context& ctx)
  {
    boost::asio::post(ctx.context, [st = st] {
      std::unique_lock lock{st->mutex};
      st->held = true;
      st->cv.notify_all();
      st->cv.wait(lock, [&] { return st->released; });
      st->done = true;
      st->cv.notify_all();
    });
    std::unique_lock lock{st->mutex};
    st->cv.wait(lock, [&] { return st->held; });
  }
  void release()
  {
    std::lock_guard lock{st->mutex};
    st->released = true;
    st->cv.notify_all();
  }
  ~hold()
  {
    release();
    std::unique_lock lock{st->mutex};
    st->cv.wait(lock, [&] { return st->done; });
  }
};

struct client
{
  std::unique_ptr<ossia::net::generic_device> dev;
  mirror_t* mirror{};

  explicit client(const std::string& url)
  {
    auto p = std::make_unique<mirror_t>(url, repro::free_port(false));
    mirror = p.get();
    dev = std::make_unique<ossia::net::generic_device>(std::move(p), "client");
    REQUIRE(mirror->update(dev->get_root_node()));
  }
  ossia::net::parameter_base* param(const std::string& address)
  {
    auto n = ossia::net::find_node(dev->get_root_node(), address);
    return n ? n->get_parameter() : nullptr;
  }
  float value(const std::string& address)
  {
    auto p = param(address);
    return p ? ossia::convert<float>(p->value()) : -1.f;
  }
};

bool wait_for(const std::function<bool()>& done, std::chrono::milliseconds max)
{
  const auto t0 = std::chrono::steady_clock::now();
  while(std::chrono::steady_clock::now() - t0 < max)
  {
    if(done())
      return true;
    std::this_thread::sleep_for(5ms);
  }
  return done();
}

std::string asio_url(const repro::asio_server& s)
{
  return "ws://127.0.0.1:" + std::to_string(s.ws);
}

std::string track_value(int t, int p)
{
  return "/tracks/" + std::to_string(t) + "/devices/0/parameters/" + std::to_string(p)
         + "/value";
}
}

TEST_CASE("a value changed before the server applies the LISTEN", "[listen-read]")
{
  repro::asio_server srv;
  auto* level = repro::add_float(srv.root(), "/level", 0.3f);
  srv.start();

  client c{asio_url(srv)};
  REQUIRE(c.value("/level") == Catch::Approx(0.3f));

  std::atomic<int> callbacks{0};
  {
    hold h{*srv.ctx};
    // The LISTEN leaves now; the server reads it only once released
    c.param("/level")->add_callback([&](const ossia::value&) { callbacks++; });
    // Changed before the server knows the client listens: sent to nobody
    level->push_value(0.8f);
    std::this_thread::sleep_for(50ms);
  }

  const bool got = wait_for([&] { return c.value("/level") > 0.7f; }, 2000ms);
  INFO("value of the client: " << c.value("/level"));
  CHECK(got);
  CHECK(callbacks >= 1);
  CHECK(c.mirror->get_listen_read_mode() == mirror_t::listen_read_mode::websocket);

  // Followed from then on
  level->push_value(0.25f);
  CHECK(wait_for([&] { return c.value("/level") < 0.3f; }, 2000ms));
}

TEST_CASE("each answer goes to the parameter it was asked for", "[listen-read-pairing]")
{
  constexpr int n = 200;
  auto gone = [](int i) { return i % 10 == 5; };
  repro::asio_server srv;
  std::vector<ossia::net::parameter_base*> params;
  for(int i = 0; i < n; i++)
    params.push_back(repro::add_float(srv.root(), "/p/" + std::to_string(i), 0.f));
  srv.start();

  client c{asio_url(srv)};
  std::vector<ossia::net::parameter_base*> mine;
  for(int i = 0; i < n; i++)
  {
    mine.push_back(c.param("/p/" + std::to_string(i)));
    REQUIRE(mine.back());
  }

  {
    hold h{*srv.ctx};
    for(auto* p : mine)
      p->add_callback([](const ossia::value&) { });
    for(int i = 0; i < n; i++)
      if(!gone(i))
        params[i]->push_value(float(i + 1));
    // The reads of these get no answer: the server no longer has them
    auto* root = ossia::net::find_node(srv.root(), "/p");
    for(int i = 0; i < n; i++)
      if(gone(i))
        root->remove_child(std::to_string(i));
    std::this_thread::sleep_for(50ms);
  }

  auto wrong = [&] {
    int w = 0;
    for(int i = 0; i < n; i++)
      if(!gone(i) && c.value("/p/" + std::to_string(i)) != float(i + 1))
        w++;
    return w;
  };
  const bool all = wait_for([&] { return wrong() == 0; }, 3000ms);
  // No answer went to another parameter meanwhile
  std::this_thread::sleep_for(200ms);
  INFO(wrong() << " parameters without their value");
  CHECK(all);
  CHECK(wrong() == 0);
  CHECK(c.mirror->get_listen_read_mode() == mirror_t::listen_read_mode::websocket);
}

TEST_CASE("a value that comes before the answer is newer", "[listen-read-overtaken]")
{
  large_tree::tree_shape shape;
  shape.base_tracks = 1;
  shape.tracks = 0;
  shape.devices = 1;
  shape.parameters = 4;
  large_tree::synthetic_tree tree{shape};
  large_tree::bench_server srv{tree, 0};
  const auto address = track_value(0, 1);
  std::atomic<int> answered{0};
  // The value the server holds changes to 0.9 and is sent; the answer, with
  // the value before, comes after it
  srv.on_text = [&](large_tree::bench_server::ws_session& s, const std::string& text) {
    if(text != address + "?VALUE&FULL_PATH")
      return;
    s.send_binary(repro::osc_float(address, 0.9f));
    s.send("{\"FULL_PATH\":\"" + address + "\",\"VALUE\":0.2}");
    answered++;
  };

  client c{srv.url()};
  REQUIRE(c.value(address) == Catch::Approx(0.5f));
  c.param(address)->add_callback([](const ossia::value&) { });
  REQUIRE(wait_for([&] { return answered > 0; }, 2000ms));
  std::this_thread::sleep_for(300ms);
  INFO("value of the client: " << c.value(address));
  CHECK(c.value(address) == Catch::Approx(0.9f));
  CHECK(c.mirror->get_listen_read_mode() == mirror_t::listen_read_mode::websocket);
}

TEST_CASE("a server that answers nothing on the WebSocket", "[listen-read-fallback]")
{
  large_tree::tree_shape shape;
  shape.base_tracks = 1;
  shape.tracks = 0;
  shape.devices = 1;
  shape.parameters = 48;
  large_tree::synthetic_tree tree{shape};
  large_tree::bench_server srv{tree, 0};

  client c{srv.url()};
  const auto address = track_value(0, 3);
  REQUIRE(c.value(address) == Catch::Approx(0.5f));

  SECTION("one read: over HTTP")
  {
    // The server's value differs from its tree from now on: 1 + 100 d + p
    srv.distinct_values = true;
    const auto t0 = std::chrono::steady_clock::now();
    c.param(address)->add_callback([](const ossia::value&) { });
    const bool got = wait_for([&] { return c.value(address) == 4.f; }, 3000ms);
    const auto took = std::chrono::steady_clock::now() - t0;
    INFO("value of the client: " << c.value(address));
    CHECK(got);
    CHECK(c.mirror->get_listen_read_mode() == mirror_t::listen_read_mode::http);
    // After the probe, not before
    CHECK(took >= mirror_t::listen_read_probe);

    // From then on, at once over HTTP
    const auto other = track_value(0, 7);
    const auto t1 = std::chrono::steady_clock::now();
    c.param(other)->add_callback([](const ossia::value&) { });
    CHECK(wait_for([&] { return c.value(other) == 8.f; }, 3000ms));
    CHECK(std::chrono::steady_clock::now() - t1 < 500ms);
  }

  SECTION("many reads: one reading of their tree")
  {
    const auto t0 = large_tree::clock_type::now();
    for(int p = 0; p < 48; p++)
      c.param(track_value(0, p))->add_callback([](const ossia::value&) { });
    REQUIRE(wait_for(
        [&] { return c.mirror->get_listen_read_mode() == mirror_t::listen_read_mode::http; },
        3000ms));
    REQUIRE(wait_for(
        [&] {
      return srv.count_if([](const large_tree::reading& r) { return r.tree(); }, t0) >= 1;
    }, 3000ms));
    std::this_thread::sleep_for(200ms);
    const int values = srv.count_if(
        [](const large_tree::reading& r) {
      return r.target.find("?VALUE") != std::string::npos;
    }, t0);
    const int trees = srv.count_if([](const large_tree::reading& r) { return r.tree(); }, t0);
    INFO(values << " value reads, " << trees << " tree readings");
    CHECK(values == 0);
    CHECK(trees == 1);
  }
}
