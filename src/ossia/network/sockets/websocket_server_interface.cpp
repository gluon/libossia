#include <ossia/network/sockets/websocket_server_interface.hpp>

#include <stdexcept>

namespace ossia::net
{
websocket_server_interface::~websocket_server_interface() = default;

void websocket_server_interface::listen(const std::string& address, uint16_t)
{
  throw std::runtime_error("this WebSocket server cannot listen on " + address + " only");
}
uint16_t websocket_server_interface::local_port() const noexcept
{
  return 0;
}
void websocket_server_interface::after_pending_writes(
    ws_connection_handle, std::function<void()> f)
{
  f();
}


void websocket_server_interface::send_calls(
    ws_connection_handle hdl, std::string_view message, int)
{
  send_binary_message(std::move(hdl), message);
}
uint64_t websocket_server_interface::calls_lost(const ws_connection_handle&)
{
  return 0;
}
uint64_t websocket_server_interface::calls_lost()
{
  return 0;
}
void websocket_server_interface::set_calls_queue_limit(std::size_t) { }
}
