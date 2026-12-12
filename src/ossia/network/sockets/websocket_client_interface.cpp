#include <ossia/network/sockets/websocket_client_interface.hpp>

namespace ossia::net
{
websocket_client_interface::~websocket_client_interface() = default;

void websocket_client_interface::after_pending_writes(std::function<void()> f)
{
  f();
}
}
