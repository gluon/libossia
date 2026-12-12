// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The answers to the plain HTTP requests that read a subtree, built on a
// thread of their own (websocket_server_beast::set_build_apart): the thread of
// the network context answers meanwhile, the answer of a client gone before
// its turn is not built, and stop() waits for the answer being built. The
// answer to "/slow" waits for a gate the test opens: no timing margin decides
// a result, the waits only bound a test that would otherwise hang.
#include "ReproCommon.hpp"

#include <ossia/network/sockets/websocket_server_beast.hpp>

#include "include_catch.hpp"

#include <algorithm>
#include <condition_variable>
#include <future>

using namespace repro;

namespace
{
struct gated_server
{
  ossia::net::network_context_ptr ctx = ossia::net::create_network_context();
  ossia::net::websocket_server_beast ws{ctx};
  uint16_t port = free_port(true);
  std::mutex mutex;
  std::condition_variable changed;
  bool gate_open{false};
  // The targets whose answer was asked of the handler, in order
  std::vector<std::string> asked;
  std::thread thread;

  explicit gated_server(bool apart)
  {
    ws.set_build_apart(apart);
    ws.set_message_handler(
        [this](const ossia::net::ws_connection_handle&, ossia::net::ws_opcode,
               const std::string& target) {
      std::unique_lock lock{mutex};
      asked.push_back(target);
      changed.notify_all();
      if(target == "/slow")
        changed.wait_for(lock, 20s, [this] { return gate_open; });
      return ossia::net::server_reply{"answer to " + target};
    });
    ws.listen("127.0.0.1", port);
    thread = std::thread([this] { ctx->run(); });
  }
  ~gated_server()
  {
    open_gate();
    ossia::net::stop_network_context(*ctx);
    thread.join();
    ws.stop();
  }
  void open_gate()
  {
    std::lock_guard lock{mutex};
    gate_open = true;
    changed.notify_all();
  }
  bool wait_asked(const std::string& target)
  {
    std::unique_lock lock{mutex};
    return changed.wait_for(lock, 10s, [&] {
      return std::count(asked.begin(), asked.end(), target) > 0;
    });
  }
  int count_asked(const std::string& target)
  {
    std::lock_guard lock{mutex};
    return int(std::count(asked.begin(), asked.end(), target));
  }
  bool wait_waiting(std::size_t n)
  {
    for(int i = 0; i < 10000 && ws.answers_waiting() != n; i++)
      std::this_thread::sleep_for(1ms);
    return ws.answers_waiting() == n;
  }
  std::future<http_reply> get(const std::string& target)
  {
    return std::async(std::launch::async, [this, target] { return http_get(port, target, 20000); });
  }
};
}

TEST_CASE("HTTP built apart: a HOST_INFO is answered while a tree is built", "[build-apart-probe]")
{
  SECTION("apart: answered at once")
  {
    gated_server s{true};
    auto slow = s.get("/slow");
    REQUIRE(s.wait_asked("/slow"));
    const auto probe = http_get(s.port, "/?HOST_INFO", 3000);
    s.open_gate();
    CHECK(probe.status == 200);
    CHECK(probe.body == "answer to /?HOST_INFO");
    const auto tree = slow.get();
    CHECK(tree.status == 200);
    CHECK(tree.body == "answer to /slow");
  }

  SECTION("not apart, as in ossia: the HOST_INFO waits for the tree")
  {
    gated_server s{false};
    auto slow = s.get("/slow");
    REQUIRE(s.wait_asked("/slow"));
    const auto probe = http_get(s.port, "/?HOST_INFO", 1000);
    s.open_gate();
    CHECK(probe.status == -2);
    CHECK(slow.get().body == "answer to /slow");
  }
}

TEST_CASE("HTTP built apart: the answer of a client gone is not built", "[build-apart-gone]")
{
  gated_server s{true};
  auto slow = s.get("/slow");
  REQUIRE(s.wait_asked("/slow"));

  // A client asks for /gone, waits behind /slow, and leaves
  int fd = connect_loopback(s.port, 3000);
  REQUIRE(fd >= 0);
  REQUIRE(send_all(
      fd, "GET /gone HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"));
  REQUIRE(s.wait_waiting(1));
  close_socket(fd);
  // A round trip on the thread of the context, begun after the client left
  CHECK(http_get(s.port, "/?HOST_INFO", 3000).status == 200);

  // A client that stays is answered after it
  auto after = s.get("/after");
  REQUIRE(s.wait_waiting(2));
  s.open_gate();
  const auto r = after.get();
  CHECK(r.status == 200);
  CHECK(r.body == "answer to /after");
  CHECK(slow.get().body == "answer to /slow");
  CHECK(s.count_asked("/gone") == 0);
  CHECK(s.count_asked("/after") == 1);
}

TEST_CASE("HTTP built apart: stop() waits for the answer being built", "[build-apart-stop]")
{
  gated_server s{true};
  auto slow = s.get("/slow");
  REQUIRE(s.wait_asked("/slow"));

  std::atomic<bool> stopped{false};
  std::thread stopper([&] {
    s.ws.stop();
    stopped = true;
  });
  // stop() would return at once if it did not wait: it is given 300 ms
  for(int i = 0; i < 300 && !stopped; i++)
    std::this_thread::sleep_for(1ms);
  CHECK(!stopped);
  s.open_gate();
  stopper.join();
  CHECK(stopped);
  slow.wait();
}

TEST_CASE("HTTP built apart: the OSCQuery server gives the same tree", "[build-apart-oscquery]")
{
  asio_server s{"build_apart"};
  add_float(s.root(), "/a/b", 0.5f);
  add_float(s.root(), "/a/c", 0.25f);
  s.start();
  CHECK(!s.server->build_apart());
  const auto inline_tree = http_get(s.ws, "/");
  const auto inline_node = http_get(s.ws, "/a/b");

  s.server->set_build_apart(true);
  CHECK(s.server->build_apart());
  const auto apart_tree = http_get(s.ws, "/");
  const auto apart_node = http_get(s.ws, "/a/b");
  const auto info = http_get(s.ws, "/?HOST_INFO");
  const auto missing = http_get(s.ws, "/nowhere");

  REQUIRE(inline_tree.status == 200);
  CHECK(apart_tree.status == 200);
  CHECK(apart_tree.body == inline_tree.body);
  CHECK(apart_node.status == 200);
  CHECK(apart_node.body == inline_node.body);
  CHECK(info.status == 200);
  CHECK(missing.status == 404);
}
