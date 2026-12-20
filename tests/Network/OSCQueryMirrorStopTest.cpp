// This is an open source non-commercial project. Dear PVS-Studio, please check it.
// PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
// The mirror asks HOST_INFO over HTTP once its WebSocket is open. When the
// server declares OSC_STREAMING, the HTTP thread answers with
// START_OSC_STREAMING through the WebSocket client. If the mirror is stopped
// while that answer is handled, the WebSocket thread must not destroy the
// client the HTTP thread is sending with: the mirror stops its HTTP thread
// first.
//
// Each round stops the mirror a little later, so that some stops fall while
// the answer is handled. Without the order above, this crashes rarely; under
// ThreadSanitizer, a data race on the client is reported in most runs.
#include <ossia/detail/config.hpp>

#include <ossia/network/context.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/sockets/websocket_server.hpp>

#include "include_catch.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

using namespace std::chrono_literals;

namespace
{
// An OSCQuery server that answers HOST_INFO only, with OSC_STREAMING on, and
// counts the START_OSC_STREAMING it receives
struct streaming_server
{
  std::shared_ptr<ossia::net::network_context> ctx
      = std::make_shared<ossia::net::network_context>();
  ossia::net::websocket_server ws{ctx};
  std::thread thread;
  std::atomic_int host_info{0};
  std::atomic_int start_streaming{0};

  explicit streaming_server(uint16_t port)
  {
    ws.set_open_handler([](ossia::net::websocket_server::connection_handler) {});
    ws.set_close_handler([](ossia::net::websocket_server::connection_handler) {});
    ws.set_message_handler(
        [this](
            ossia::net::websocket_server::connection_handler, auto,
            const std::string& text) {
      ossia::net::server_reply reply;
      if(text.find("START_OSC_STREAMING") != std::string::npos)
      {
        start_streaming++;
      }
      else if(text.find("HOST_INFO") != std::string::npos)
      {
        host_info++;
        reply.type = ossia::net::server_reply::data_type::json;
        reply.data = R"({"NAME":"server","OSC_PORT":1810,"OSC_TRANSPORT":"UDP",)"
                     R"("EXTENSIONS":{"OSC_STREAMING":true,"VALUE":true}})";
      }
      return reply;
    });
    ws.listen(port);
    thread = std::thread{[this] { ctx->run(); }};
  }

  ~streaming_server()
  {
    ws.stop();
    ctx->context.stop();
    thread.join();
  }
};
}

TEST_CASE(
    "test_oscquery_mirror_stop_while_host_info_is_answered",
    "[oscquery][mirror][stop]")
{
  streaming_server server{5810};

  constexpr int rounds = 400;
  int connected = 0;
  for(int round = 0; round < rounds; round++)
  {
    INFO("round " << round);
    std::unique_ptr<ossia::net::generic_device> dev;
    try
    {
      dev = std::make_unique<ossia::net::generic_device>(
          std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
              "ws://127.0.0.1:5810", 10810),
          "mirror");
      connected++;
    }
    catch(...)
    {
    }

    // From 0 to 2 ms after the request: around the time the answer comes
    std::this_thread::sleep_for(std::chrono::microseconds((round % 40) * 50));
    dev.reset();
  }

  // The path under test was taken: the HTTP thread sent START_OSC_STREAMING
  CHECK(connected == rounds);
  CHECK(server.host_info > 0);
  CHECK(server.start_streaming > 0);
}
