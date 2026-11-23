// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// Stopping the WebSocket client of an OSCQuery mirror from another thread
// than the one that runs it, while its writes are in flight: the mirror does
// so when it is destroyed (cleanup_connections). Against the asio server of
// an ossia.device, on 127.0.0.1, not announced. The race shows under
// ThreadSanitizer on every run; without it, now and then as a SIGSEGV in the
// write the client's thread was doing.
#include "ReproCommon.hpp"

#include <ossia/network/sockets/websocket_client_beast.hpp>

#include "include_catch.hpp"

using namespace repro;

TEST_CASE("WebSocket client: stopped from another thread while it writes", "[ws-client-stop]")
{
  asio_server s{"ws_client_stop"};
  add_float(s.root(), "/a", 0.f);
  s.start();
  const std::string url = "ws://127.0.0.1:" + std::to_string(s.ws);
  const std::string listen = R"({"COMMAND":"LISTEN","DATA":"/a"})";

  const int rounds = 100;
  int opened = 0;
  for(int r = 0; r < rounds; r++)
  {
    auto client = std::make_unique<ossia::net::websocket_client_beast>(
        [](const ossia::net::ws_connection_handle&, ossia::net::ws_opcode, std::string&) {});
    std::thread run([&] { client->connect_and_run(url); });
    for(int i = 0; i < 2000 && !client->connected(); i++)
      std::this_thread::sleep_for(1ms);
    if(client->connected())
    {
      opened++;
      // writes queued on the client's strand, the first ones in flight
      for(int i = 0; i < 200; i++)
        client->send_message(listen);
    }
    client->stop();
    run.join();
  }
  INFO(opened << " of " << rounds << " clients opened");
  REQUIRE(opened == rounds);
}
