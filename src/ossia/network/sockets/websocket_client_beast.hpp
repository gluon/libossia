#pragma once
#include <ossia/detail/logger.hpp>
#include <ossia/network/context.hpp>
#include <ossia/network/sockets/websocket_client_interface.hpp>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace ossia::net
{

/// Beast-based WebSocket client implementing websocket_client_interface.
///
/// Each connect() makes a connection of its own, which its pending operations
/// share: a client may be destroyed while its io_context runs, from any
/// thread. The destructor closes the connection and waits for the callback
/// that runs, if any (unless it is called from it); none is called after.
class OSSIA_EXPORT websocket_client_beast final : public websocket_client_interface
{
public:
  websocket_client_beast(boost::asio::io_context& ctx);

  /// Construct with a message handler callback.
  websocket_client_beast(
      boost::asio::io_context& ctx, ws_client_message_handler handler);

  /// Construct with own io_context and a message handler callback.
  /// The io_context is run internally by connect_and_run().
  explicit websocket_client_beast(ws_client_message_handler handler);

  ~websocket_client_beast() override;

  void connect(const std::string& uri) override;
  void connect_and_run(const std::string& uri) override;
  void stop() override;
  bool connected() const override;

  //! A server that goes without closing (its machine off, its cable out) is
  //! seen by its silence: the client pings it every ping interval, and
  //! closes the connection, as an error, once nothing at all has come from
  //! it for the idle timeout. Any frame counts, not only the pong: a server
  //! at rest answers the pings, a busy one sends its values, and both are
  //! kept however long it lasts. The ping interval is above 0 and below the
  //! idle timeout: otherwise half the idle timeout is used, with a warning.
  //! An idle timeout of 0: no pings, and the silence is not watched. Set
  //! them before connect().
  static constexpr std::chrono::milliseconds default_ping_interval{5000};
  static constexpr std::chrono::milliseconds default_idle_timeout{15000};
  void set_ping_interval(std::chrono::milliseconds t) noexcept { m_ping_interval = t; }
  void set_idle_timeout(std::chrono::milliseconds t) noexcept { m_idle_timeout = t; }

  //! The messages waiting to be written may hold this many bytes: past it
  //! the server is not reading, and the connection is closed, as an error.
  static constexpr std::size_t default_write_queue_limit = std::size_t(1) << 30;
  void set_write_queue_limit(std::size_t bytes) noexcept { *m_write_queue_limit = bytes; }

  void send_message(const std::string& request) override;
  void send_message(const rapidjson::StringBuffer& request) override;
  void send_binary_message(std::string_view request) override;
  //! f is not called if the client is destroyed before
  void after_pending_writes(std::function<void()> f) override;

private:
  // One connection: its stream, its timer and its buffers
  struct session;
  std::shared_ptr<session> current() const;
  void enqueue_write(bool text, std::string data);

  std::unique_ptr<boost::asio::io_context> m_owned_context;
  boost::asio::io_context& m_context;

  std::shared_ptr<ws_client_message_handler> m_on_message;
  std::shared_ptr<std::atomic<std::size_t>> m_write_queue_limit
      = std::make_shared<std::atomic<std::size_t>>(default_write_queue_limit);
  std::chrono::milliseconds m_ping_interval{default_ping_interval};
  std::chrono::milliseconds m_idle_timeout{default_idle_timeout};

  // Guards m_session only. Declared after the context: destroyed before it.
  mutable std::mutex m_mutex;
  std::shared_ptr<session> m_session;
};

}
