// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// A plain WebSocket server for the tests of the beast client: no ossia code in it
#pragma once
#include <ossia/detail/config.hpp>
#include <ossia/network/sockets/websocket_client_beast.hpp>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>

using namespace std::chrono_literals;
namespace websocket = boost::beast::websocket;
using tcp = boost::asio::ip::tcp;
using client_t = ossia::net::websocket_client_beast;

namespace ws_client_test
{
template <typename F>
bool wait_for(F f, std::chrono::milliseconds t)
{
  const auto end = std::chrono::steady_clock::now() + t;
  while(std::chrono::steady_clock::now() < end)
  {
    if(f())
      return true;
    std::this_thread::sleep_for(1ms);
  }
  return f();
}

// Takes connections one after the other; reads each until it ends, and so
// answers the pings, unless `serve` is given
struct server
{
  using serve_t = std::function<void(int, tcp::socket&, std::atomic_bool&)>;
  boost::asio::io_context ctx;
  tcp::acceptor acceptor{ctx, {boost::asio::ip::make_address("127.0.0.1"), 0}};
  uint16_t port = acceptor.local_endpoint().port();
  std::atomic_int pings{0}, accepted{0};
  std::atomic_bool done{false};
  serve_t serve;
  std::thread thread;
  explicit server(serve_t s = {})
      : serve{std::move(s)}
      , thread{[this] { run(); }}
  {
  }
  void run()
  {
    for(int i = 0; !done; i++)
    {
      boost::beast::error_code ec;
      tcp::socket socket{ctx};
      acceptor.accept(socket, ec);
      if(ec || done)
        return;
      websocket::stream<tcp::socket> ws{std::move(socket)};
      ws.control_callback([this](websocket::frame_type k, boost::beast::string_view) {
        if(k == websocket::frame_type::ping)
          pings++;
      });
      ws.accept(ec);
      if(ec)
        continue;
      accepted++;
      if(serve)
        serve(i, ws.next_layer(), done);
      else
      {
        boost::beast::flat_buffer b;
        ws.read(b, ec);
      }
    }
  }
  ~server()
  {
    done = true;
    // Wakes accept()
    boost::asio::io_context c;
    tcp::socket s{c};
    boost::beast::error_code ec;
    s.connect({boost::asio::ip::make_address("127.0.0.1"), port}, ec);
    s.close(ec);
    thread.join();
  }
  std::string url() const { return "ws://127.0.0.1:" + std::to_string(port); }
};

inline void write_bytes(tcp::socket& s, std::string_view b)
{
  boost::beast::error_code ec;
  boost::asio::write(s, boost::asio::buffer(b.data(), b.size()), ec);
}
}
