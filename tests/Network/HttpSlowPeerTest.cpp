// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// A plain HTTP exchange may take more than 30 s; one whose other side falls
// silent is given up. Two clocks of 30 s bounded a whole body: that of the
// server that writes an answer (websocket_server_beast) and those of the
// client of the QML protocols (http_client_request), which reads an answer and
// writes a request. The slow side reads 2 MiB per second here: one that reads
// a few tens of KiB per second can still be given up, the system taking
// nothing for it meanwhile (websocket_server_beast::http_timeout). The
// exchanges of a case run side by side: it takes the time of the longest, some
// 50 s.
#include "ReproCommon.hpp"

#include <ossia/network/http/http_client_request.hpp>
#include <ossia/network/sockets/websocket_server_beast.hpp>

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/write.hpp>

#include "include_catch.hpp"

#include <algorithm>

using namespace repro;

namespace
{
namespace asio = boost::asio;
using tcp = asio::ip::tcp;
using clock_type = std::chrono::steady_clock;

double seconds_since(clock_type::time_point t)
{
  return std::chrono::duration<double>(clock_type::now() - t).count();
}

// Larger than what the sockets of the loopback keep between them, so that the
// side that sends waits for the one that reads until near the end
constexpr std::size_t large_body = 80u * 1024u * 1024u;
constexpr int slow_seconds = 40;

// The longest a side of a test waits for the other one
constexpr auto patience = 10s;

// One side of an exchange. Each operation has a deadline: with a peer that
// neither sends nor closes, a test fails and does not hang. The header is read
// apart: only the bytes of the body are counted.
struct peer
{
  asio::io_context& io;
  tcp::socket socket{io};
  std::string head;
  std::size_t body{};
  boost::system::error_code ec;

  explicit peer(asio::io_context& c)
      : io{c}
  {
  }

  bool timed_out() const { return ec == asio::error::timed_out; }

  // Runs what `start` begins, given the handler that ends it
  template <typename F>
  bool within(clock_type::duration deadline, F start)
  {
    bool done = false;
    io.restart();
    start([&](boost::system::error_code e, auto&&...) {
      ec = e;
      done = true;
    });
    io.run_for(deadline);
    if(!done)
    {
      boost::system::error_code ignored;
      socket.close(ignored);
      io.restart();
      io.run_for(1s);
      ec = asio::error::timed_out;
    }
    return !ec;
  }

  // The first line and the header; what came after them is of the body
  bool read_head(clock_type::duration deadline = patience)
  {
    if(!within(deadline, [&](auto f) {
      asio::async_read_until(socket, asio::dynamic_buffer(head), "\r\n\r\n", f);
    }))
      return false;
    const auto header = head.find("\r\n\r\n") + 4;
    body = head.size() - header;
    head.resize(header);
    return true;
  }

  // n more bytes of the body
  bool read_body(std::size_t n, clock_type::duration deadline = patience)
  {
    part.resize(std::max(part.size(), n));
    return within(deadline, [&](auto f) {
      asio::async_read(
          socket, asio::buffer(part.data(), n), [this, f](auto e, std::size_t k) mutable {
        body += k;
        f(e);
      });
    });
  }

  // Up to `until` bytes of the body, at the pace that takes slow_seconds for
  // the whole of large_body
  void read_slowly(std::size_t until)
  {
    const std::size_t some = large_body / (slow_seconds * 10) + 1;
    const auto t0 = clock_type::now();
    for(int i = 1; body < until && read_body(std::min(some, until - body)); i++)
      std::this_thread::sleep_until(t0 + i * 100ms);
  }

  // The rest, until the end of the stream, an error or a deadline
  void read_to_the_end(clock_type::duration deadline = patience)
  {
    while(read_body(1 << 20, deadline))
      ;
  }

  bool send(const std::string& what)
  {
    return within(patience, [&](auto f) { asio::async_write(socket, asio::buffer(what), f); });
  }

private:
  std::vector<char> part;
};
}

TEST_CASE("HTTP server: an answer read for more than 30 s is whole, a silent client is given up",
          "[slow-peer][slow-reader]")
{
  auto ctx = ossia::net::create_network_context();
  ossia::net::websocket_server_beast ws{ctx};
  ws.set_message_handler([](const ossia::net::ws_connection_handle&, ossia::net::ws_opcode,
                            const std::string&) {
    return ossia::net::server_reply{std::string(large_body, 'x')};
  });
  const auto port = free_port(true);
  ws.listen("127.0.0.1", port);
  std::thread server{[&] { ctx->run(); }};

  struct outcome
  {
    std::string head;
    std::size_t body{};
    double took{};
    bool timed_out{};
  };
  const auto t0 = clock_type::now();
  auto ask = [&](auto read) {
    asio::io_context io;
    peer p{io};
    p.socket.open(tcp::v4());
    p.socket.set_option(tcp::socket::receive_buffer_size(64 * 1024));
    p.socket.connect({asio::ip::make_address("127.0.0.1"), port});
    if(p.send("GET / HTTP/1.1\r\nHost: localhost\r\n\r\n") && p.read_head())
      read(p);
    return outcome{p.head, p.body, seconds_since(t0), p.timed_out()};
  };
  outcome slow, silent;
  std::thread a{[&] {
    slow = ask([](peer& p) {
      p.read_slowly(large_body);
      // Nothing after the body, and the server closes
      if(!p.ec)
        p.read_to_the_end();
    });
  }};
  // Reads for 2 s, then nothing for longer than the server waits: the system
  // may still take a few KiB for it some seconds later, and the 30 s start
  // again from there
  std::thread b{[&] {
    silent = ask([](peer& p) {
      p.read_slowly(large_body / 20);
      if(p.ec)
        return;
      std::this_thread::sleep_for(50s);
      p.read_to_the_end();
    });
  }};
  a.join();
  b.join();
  ossia::net::stop_network_context(*ctx);
  server.join();
  ws.stop();

  std::printf("slow-reader: %zu bytes of the body of %zu after %.1f s; silent: %zu after %.1f s\n",
              slow.body, large_body, slow.took, silent.body, silent.took);
  const auto length = "Content-Length: " + std::to_string(large_body) + "\r\n";
  for(const auto* o : {&slow, &silent})
  {
    CHECK(o->head.starts_with("HTTP/1.1 200 "));
    CHECK(o->head.find(length) != std::string::npos);
    CHECK(!o->timed_out);
  }
  // Reading without a silence: the whole answer
  CHECK(slow.body == large_body);
  CHECK(slow.took > 35);
  // Silent for good: a first part, then its answer is given up
  CHECK(silent.body >= large_body / 20);
  CHECK(silent.body < large_body);
}

namespace
{
struct request_outcome
{
  int status{};
  std::size_t body{};
  std::string error;
  double took{};
};
struct request_answer
{
  static constexpr int reserve_expect = 65536;
  request_outcome& o;
  void operator()(auto&, int status, std::string_view body)
  {
    o.status = status;
    o.body = body.size();
  }
};
struct request_error
{
  request_outcome& o;
  void operator()(auto&, std::string_view what) { o.error = std::string{what}; }
};
using qml_request = ossia::net::http_client_request<request_answer, request_error>;

// One request to a server of one connection, whose side is `serve`
template <typename F>
request_outcome one_request(const char* verb, std::string_view body, F serve)
{
  asio::io_context server_io;
  tcp::acceptor acceptor{server_io, {asio::ip::make_address("127.0.0.1"), 0}};
  acceptor.set_option(tcp::socket::receive_buffer_size(64 * 1024));
  std::thread server{[&] {
    peer p{server_io};
    if(p.within(patience, [&](auto f) { acceptor.async_accept(p.socket, f); }) && p.read_head())
      serve(p);
  }};
  request_outcome o;
  const auto t0 = clock_type::now();
  {
    asio::io_context io;
    auto req = std::make_shared<qml_request>(
        request_answer{o}, request_error{o}, io, verb, "127.0.0.1", "/",
        std::vector<std::pair<std::string, std::string>>{}, body);
    req->resolve("127.0.0.1", std::to_string(acceptor.local_endpoint().port()));
    req.reset();
    // Longer than any of these exchanges
    io.run_for(90s);
    if(!io.stopped())
      o.error = "the request does not end";
  }
  o.took = seconds_since(t0);
  server.join();
  return o;
}
}

TEST_CASE("HTTP client request: an exchange of more than 30 s is whole, a silent server is given up",
          "[slow-peer][slow-request]")
{
  request_outcome slow_answer, silent, slow_upload;
  std::vector<std::thread> threads;
  // An answer in 41 parts, a second apart
  threads.emplace_back([&] {
    slow_answer = one_request("GET", {}, [](peer& p) {
      p.send("HTTP/1.1 200 OK\r\nContent-Length: 4100\r\nConnection: close\r\n\r\n");
      for(int i = 0; i < 41; i++)
      {
        p.send(std::string(100, 'x'));
        std::this_thread::sleep_for(1s);
      }
    });
  });
  // Three of these parts, then nothing, the connection open
  threads.emplace_back([&] {
    silent = one_request("GET", {}, [](peer& p) {
      p.send("HTTP/1.1 200 OK\r\nContent-Length: 4100\r\nConnection: close\r\n\r\n");
      for(int i = 0; i < 3; i++)
      {
        p.send(std::string(100, 'x'));
        std::this_thread::sleep_for(1s);
      }
      // Until the client gives up
      p.read_to_the_end(45s);
    });
  });
  // A large body that the server reads slowly
  threads.emplace_back([&] {
    const std::string body(large_body, 'x');
    slow_upload = one_request("POST", body, [](peer& p) {
      p.read_slowly(large_body);
      if(p.body == large_body)
        p.send("HTTP/1.1 201 Created\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
    });
  });
  for(auto& t : threads)
    t.join();

  auto print = [](const char* what, const request_outcome& o) {
    std::printf("slow-request: %s: status %d, %zu bytes after %.1f s (%s)\n", what, o.status,
                o.body, o.took, o.error.c_str());
  };
  print("an answer sent for 40 s", slow_answer);
  print("silent after 2 s", silent);
  print("a body read for 40 s", slow_upload);

  CHECK(slow_answer.error == "");
  CHECK(slow_answer.status == 200);
  CHECK(slow_answer.body == 4100);
  CHECK(slow_answer.took > 38);

  CHECK(slow_upload.error == "");
  CHECK(slow_upload.status == 201);
  CHECK(slow_upload.took > 35);

  // Silent for good: given up some 30 s after its last part
  CHECK(silent.status == 0);
  CHECK(silent.error != "");
  CHECK(silent.took > 31);
  CHECK(silent.took < 45);
}
