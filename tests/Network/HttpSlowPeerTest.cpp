// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// Only the silence of the other side ends a plain HTTP exchange, not how long
// a large one takes. Two clocks of 30 s bounded a whole body: that of the
// server that writes an answer (websocket_server_beast) and those of the
// client of the QML protocols (http_client_request), which reads an answer and
// writes a request. The exchanges of a case run side by side: it takes the
// time of the longest, some 50 s.
#include "ReproCommon.hpp"

#include <ossia/network/http/http_client_request.hpp>
#include <ossia/network/sockets/websocket_server_beast.hpp>

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/streambuf.hpp>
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

// Reads from a socket, a part of `total` each tenth of a second, until the end
// of the stream, an error, or `stop_after` bytes. Gives the bytes read.
std::size_t read_slowly(tcp::socket& socket, std::size_t total, std::size_t stop_after)
{
  std::vector<char> part(total / (slow_seconds * 10) + 1);
  std::size_t got = 0;
  const auto t0 = clock_type::now();
  for(int i = 1; got < stop_after; i++)
  {
    boost::system::error_code ec;
    got += asio::read(
        socket, asio::buffer(part.data(), std::min(part.size(), stop_after - got)), ec);
    if(ec)
      break;
    std::this_thread::sleep_until(t0 + i * 100ms);
  }
  return got;
}

std::size_t read_to_the_end(tcp::socket& socket)
{
  std::vector<char> part(1 << 20);
  std::size_t got = 0;
  boost::system::error_code ec;
  while(!ec)
    got += asio::read(socket, asio::buffer(part), ec);
  return got;
}
}

TEST_CASE("HTTP server: only the silence of a client ends its answer", "[slow-peer][slow-reader]")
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
    std::size_t got{};
    double took{};
  };
  const auto t0 = clock_type::now();
  auto ask = [&](asio::io_context& io) {
    tcp::socket socket{io};
    socket.open(tcp::v4());
    socket.set_option(tcp::socket::receive_buffer_size(64 * 1024));
    socket.connect({asio::ip::make_address("127.0.0.1"), port});
    asio::write(socket, asio::buffer(std::string{"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n"}));
    return socket;
  };
  outcome slow, silent;
  std::thread a{[&] {
    asio::io_context io;
    auto socket = ask(io);
    slow.got = read_slowly(socket, large_body, std::size_t(-1));
    slow.took = seconds_since(t0);
  }};
  // Reads for 2 s, then nothing for longer than the server waits: the system
  // may still take a few KiB for it some seconds later, and the 30 s start
  // again from there
  std::thread b{[&] {
    asio::io_context io;
    auto socket = ask(io);
    silent.got = read_slowly(socket, large_body, large_body / 20);
    std::this_thread::sleep_for(50s);
    silent.got += read_to_the_end(socket);
    silent.took = seconds_since(t0);
  }};
  a.join();
  b.join();
  ossia::net::stop_network_context(*ctx);
  server.join();
  ws.stop();

  std::printf("slow-reader: %zu bytes of %zu after %.1f s; silent: %zu after %.1f s\n",
              slow.got, large_body, slow.took, silent.got, silent.took);
  // Reading without a silence: the whole answer, the header with it
  CHECK(slow.got > large_body);
  CHECK(slow.took > 35);
  // Silent for good: its answer is given up
  CHECK(silent.got < large_body);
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
    tcp::socket socket{server_io};
    boost::system::error_code ec;
    acceptor.accept(socket, ec);
    if(!ec)
      serve(socket);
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
    io.run();
  }
  o.took = seconds_since(t0);
  server.join();
  return o;
}

// The header of the request; gives the bytes of the body that came with it
std::size_t read_header(tcp::socket& socket)
{
  asio::streambuf buf;
  boost::system::error_code ec;
  const auto header = asio::read_until(socket, buf, "\r\n\r\n", ec);
  return buf.size() - header;
}

void send(tcp::socket& socket, const std::string& what)
{
  boost::system::error_code ec;
  asio::write(socket, asio::buffer(what), ec);
}
}

TEST_CASE("HTTP client request: only the silence of the server ends it", "[slow-peer][slow-request]")
{
  request_outcome slow_answer, silent, slow_upload;
  std::vector<std::thread> threads;
  // An answer in 41 parts, a second apart
  threads.emplace_back([&] {
    slow_answer = one_request("GET", {}, [](tcp::socket& s) {
      read_header(s);
      send(s, "HTTP/1.1 200 OK\r\nContent-Length: 4100\r\nConnection: close\r\n\r\n");
      for(int i = 0; i < 41; i++)
      {
        send(s, std::string(100, 'x'));
        std::this_thread::sleep_for(1s);
      }
    });
  });
  // Three of these parts, then nothing, the connection open
  threads.emplace_back([&] {
    silent = one_request("GET", {}, [](tcp::socket& s) {
      read_header(s);
      send(s, "HTTP/1.1 200 OK\r\nContent-Length: 4100\r\nConnection: close\r\n\r\n");
      for(int i = 0; i < 3; i++)
      {
        send(s, std::string(100, 'x'));
        std::this_thread::sleep_for(1s);
      }
      read_to_the_end(s);
    });
  });
  // A large body that the server reads slowly
  threads.emplace_back([&] {
    const std::string body(large_body, 'x');
    slow_upload = one_request("POST", body, [](tcp::socket& s) {
      const auto came = read_header(s);
      const auto got = came + read_slowly(s, large_body, large_body - came);
      if(got == large_body)
        send(s, "HTTP/1.1 201 Created\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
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
