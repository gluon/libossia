#pragma once
#include <ossia/detail/mutex.hpp>
#include <ossia/detail/string_map.hpp>
#include <ossia/network/common/network_logger.hpp>
#include <ossia/network/context.hpp>
#include <ossia/network/osc/detail/sender.hpp>
#include <ossia/network/oscquery/detail/outbound_visitor.hpp>
#include <ossia/network/sockets/udp_socket.hpp>
#include <ossia/network/sockets/websocket_common.hpp>
#include <ossia/network/sockets/websocket_server_interface.hpp>
#include <ossia/protocols/oscquery/oscquery_server_asio.hpp>

#include <atomic>
#include <memory>

namespace ossia::oscquery_asio
{
struct oscquery_client
{
  ossia::net::ws_connection_handle connection;
  mutex_t listeningMutex;
  string_map<ossia::net::parameter_base*> listening TS_GUARDED_BY(listeningMutex);

  std::string client_ip;
  // Its TCP port: two clients of one machine differ by it
  uint16_t client_port{};
  // The name it gave with CLIENT_NAME, empty without
  std::string name;
  std::unique_ptr<ossia::net::udp_send_socket> osc_socket;
  // The UDP port it receives the values on (START_OSC_STREAMING), 0 without
  int osc_port{};
  int remote_sender_port{};
  // The OSC packets it sent, datagrams or WebSocket frames
  std::atomic<int64_t> packets{};

public:
  oscquery_client() = delete;
  oscquery_client(const oscquery_client& other) noexcept = delete;
  oscquery_client& operator=(const oscquery_client& other) noexcept = delete;
  oscquery_client(oscquery_client&& other) noexcept = delete;
  oscquery_client& operator=(oscquery_client&& other) noexcept = delete;

  explicit oscquery_client(ossia::net::ws_connection_handle h)
      : connection{std::move(h)}
  {
  }

  // Set once the values sent to it before its stream opened have left on the
  // WebSocket: a value sent over UDP at once would arrive before them
  std::shared_ptr<std::atomic_bool> osc_ready = std::make_shared<std::atomic_bool>(false);
  //! Whether its values go over UDP
  bool streams() const { return osc_socket && osc_ready->load(); }

  //! A client gets only the addresses it sent LISTEN for
  bool listens_to(std::string_view path)
  {
    std::lock_guard lck{listeningMutex};
    return listening.find(path) != listening.end();
  }

  void start_listen(std::string path, ossia::net::parameter_base* addr)
  {
    if(addr)
    {
      std::lock_guard lck{listeningMutex};
      listening.insert(std::make_pair(std::move(path), addr));
    }
  }

  void stop_listen(const std::string& path)
  {
    std::lock_guard lck{listeningMutex};
    listening.erase(path);
  }

  bool operator==(const ossia::net::ws_connection_handle& h) const
  {
    return !connection.expired() && connection.lock() == h.lock();
  }

  void
  open_osc_sender(ossia::oscquery_asio::oscquery_server_protocol_base& proto, uint16_t port)
  {
    osc_socket = std::make_unique<ossia::net::udp_send_socket>(
        ossia::net::outbound_socket_configuration{.host = client_ip, .port = port},
        proto.m_context->context);
    osc_socket->connect();
    osc_port = port;
  }
};

}
