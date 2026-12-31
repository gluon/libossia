#pragma once

#include <ossia/detail/config.hpp>
#include <ossia/network/sockets/websocket_common.hpp>
#include <ossia/network/sockets/websocket_reply.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace rapidjson
{
class CrtAllocator;
template <typename BaseAllocator>
class MemoryPoolAllocator;
template <typename Encoding, typename Allocator>
class GenericStringBuffer;
template <typename CharType>
struct UTF8;
using StringBuffer = GenericStringBuffer<UTF8<char>, CrtAllocator>;
}

namespace ossia::net
{

/// Callback: (handle, opcode, payload) → reply
using ws_server_message_handler = std::function<
    server_reply(const ws_connection_handle&, ws_opcode, const std::string&)>;

using ws_open_handler = std::function<void(ws_connection_handle)>;
using ws_close_handler = std::function<void(ws_connection_handle)>;

/// Abstract interface for a WebSocket + HTTP server.
///
/// Both plain beast and Socket.IO server implementations
/// derive from this interface.
class OSSIA_EXPORT websocket_server_interface
{
public:
  virtual ~websocket_server_interface();

  virtual void listen(uint16_t port) = 0;
  //! On one address only, e.g. 127.0.0.1: the other interfaces of the machine
  //! refuse the connections. A server that cannot throws, rather than listen
  //! on every interface
  virtual void listen(const std::string& address, uint16_t port);
  //! The port the server listens on, once listen() returned: the one the
  //! system chose when listen() was given 0. 0 when the server cannot say.
  virtual uint16_t local_port() const noexcept;
  virtual void run() = 0;
  virtual void stop() = 0;
  virtual void close(ws_connection_handle hdl) = 0;

  virtual void set_open_handler(ws_open_handler) = 0;
  virtual void set_close_handler(ws_close_handler) = 0;

  /// The message handler is called for both WebSocket messages and HTTP requests.
  /// For HTTP requests, the opcode is ws_opcode::text and the payload is the URI.
  /// The returned server_reply is sent back to the client.
  virtual void set_message_handler(ws_server_message_handler) = 0;

  /// Get the remote IP address of a connected client (e.g. "192.168.1.10").
  virtual std::string get_remote_ip(const ws_connection_handle& hdl) = 0;

  /// Get the remote endpoint string (e.g. "192.168.1.10:54321").
  virtual std::string get_remote_endpoint(const ws_connection_handle& hdl) = 0;

  /// Get the local IP address as seen by a connected client.
  virtual std::string get_local_ip(const ws_connection_handle& hdl) = 0;

  virtual void send_message(ws_connection_handle hdl, const std::string& message) = 0;
  virtual void
  send_message(ws_connection_handle hdl, const server_reply& message) = 0;
  virtual void
  send_message(ws_connection_handle hdl, const rapidjson::StringBuffer& message) = 0;
  virtual void
  send_binary_message(ws_connection_handle hdl, std::string_view message) = 0;

  /// A frame of `calls` calls of functions (rule R20 of spec/rules.md). When too
  /// many wait for a client that reads too slowly, the frame is left out and
  /// its calls are counted; the connection stays open.
  virtual void
  send_calls(ws_connection_handle hdl, std::string_view message, int calls);
  /// The calls left out for that connection, and for all of them
  virtual uint64_t calls_lost(const ws_connection_handle& hdl);
  virtual uint64_t calls_lost();
  /// The bytes of calls that may wait to be written to one connection
  virtual void set_calls_queue_limit(std::size_t bytes);

  /// Calls f once every message given so far for that connection has been
  /// written to it; at once when none waits. f takes no lock and may be
  /// called from the thread of the server.
  virtual void after_pending_writes(ws_connection_handle hdl, std::function<void()> f);
};

}
