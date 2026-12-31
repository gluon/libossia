#pragma once
#include <ossia/detail/logger.hpp>
#include <ossia/network/context.hpp>
#include <ossia/network/sockets/http_request_info.hpp>
#include <ossia/network/sockets/websocket_server_interface.hpp>

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ossia::net
{

class websocket_server_beast;

namespace detail
{
// The server as its connections and its acceptor see it. They outlive it:
// their pending operations hold them, and a connection whose closing
// completes after stop() still calls back. stop() and the destructor set
// server to null under the mutex; a callback that comes later reaches no
// server and runs no handler, and stop() waits for a handler running on
// another thread. Recursive, since a handler may stop the server.
struct beast_server_life
{
  std::recursive_mutex mutex;
  websocket_server_beast* server{};
  // The bytes that may wait to be written to one connection
  std::atomic<std::size_t> write_queue_limit{std::size_t(1) << 30};
  // Those of the calls of functions, among them
  std::atomic<std::size_t> calls_queue_limit{std::size_t(16) << 20};
  std::atomic<uint64_t> calls_lost{};
};
}

/// A single WebSocket connection managed by the beast server.
class beast_ws_connection : public std::enable_shared_from_this<beast_ws_connection>
{
  friend class websocket_server_beast;

public:
  explicit beast_ws_connection(
      boost::asio::ip::tcp::socket&& socket,
      std::shared_ptr<detail::beast_server_life> life);

  ~beast_ws_connection();

  void run();
  void send_text(const std::string& msg);
  void send_text(const char* data, std::size_t sz);
  void send_binary(std::string_view msg);
  void close();
  void after_pending_writes(std::function<void()> f);

  boost::asio::ip::tcp::socket& tcp_socket();

private:
  void do_read_http();
  void on_read_http(boost::beast::error_code ec, std::size_t bytes);
  // Whether the filter of the server lets the request be answered
  bool request_allowed(websocket_server_beast& server);
  // 403, to a request that is not
  void refuse_request();
  // Builds the answer to the plain HTTP request read, in m_http_res
  void make_http_answer(websocket_server_beast& server);
  // On the thread of the answers built apart
  void answer_apart(websocket_server_beast& server);
  bool client_gone();
  void write_http();
  void write_http_some();
  void do_accept_ws();
  void on_accept_ws(boost::beast::error_code ec);
  void do_read_ws();
  void on_read_ws(boost::beast::error_code ec, std::size_t bytes);

  // Marshal a send onto the connection strand and serialize writes.
  void enqueue_write(bool text, std::string data, int calls = 0);
  void do_write();
  void on_write(boost::beast::error_code ec, std::size_t bytes);

  boost::beast::websocket::stream<boost::beast::tcp_stream> m_ws;
  boost::beast::flat_buffer m_buffer;
  boost::beast::http::request<boost::beast::http::string_body> m_http_req;
  std::shared_ptr<detail::beast_server_life> m_life;
  bool m_is_websocket{false};

  struct outbound
  {
    bool text{};
    std::string data;
    // The calls of functions it carries, 0 for anything else
    int calls{};
  };
  // Outbound queue, only touched on the strand
  std::deque<outbound> m_write_queue;
  std::size_t m_queued_bytes{};
  std::size_t m_queued_calls_bytes{};
  std::atomic<uint64_t> m_calls_lost{};
  // Called once the queue is empty
  std::vector<std::function<void()>> m_when_written;
  // The answer to a plain HTTP request, while it is written
  boost::beast::http::response<boost::beast::http::string_body> m_http_res;
  std::optional<boost::beast::http::response_serializer<boost::beast::http::string_body>>
      m_http_writer;
  // The most bytes of the answer handed to the socket at once
  static constexpr std::size_t http_part = 64 * 1024;
};

namespace detail
{
// The thread that builds the answers apart, and the connections whose answer
// waits for it. Shared with that thread: a handler that stops the server from
// it leaves the thread to end once the handler returns.
struct beast_answer_builder
{
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<std::shared_ptr<beast_ws_connection>> waiting;
  websocket_server_beast* server{};
  bool stopping{};
  std::thread thread;
};
}

/// Beast-based WebSocket + HTTP server implementing websocket_server_interface.
class OSSIA_EXPORT websocket_server_beast final : public websocket_server_interface
{
  friend class beast_ws_connection;

public:
  explicit websocket_server_beast(ossia::net::network_context_ptr ctx);
  ~websocket_server_beast() override;

  void listen(uint16_t port) override;
  void listen(const std::string& address, uint16_t port) override;
  uint16_t local_port() const noexcept override
  {
    return m_local_port.load(std::memory_order_acquire);
  }
  //! Whether listen(port) takes IPv6 as well, off by default: a client that
  //! reaches a dual-stack server by a name arrives over IPv6, and the OSC
  //! side of OSCQuery is IPv4, so its values would go to an address it cannot
  //! receive on. Set it before listen().
  void set_dual_stack(bool dual_stack) noexcept { m_dual_stack = dual_stack; }
  //! The messages waiting to be written to a connection may hold this many
  //! bytes, 1 GiB by default: past it the client is not reading, and its
  //! connection is closed.
  void set_write_queue_limit(std::size_t bytes) noexcept
  {
    m_life->write_queue_limit = bytes;
  }
  //! Whether the answers to the plain HTTP requests that read a subtree, the
  //! GETs without a query, are built on a thread of their own, one after the
  //! other; off by default. On, the thread of the network context goes on
  //! accepting, reading and writing while such an answer is built: a
  //! HOST_INFO, a WebSocket message or an OSC message does not wait behind a
  //! large tree. The answer of a client gone before its turn is not built; a
  //! client that closes its side after its request is taken for gone. The
  //! message handler is then called from two threads at once, and the tree it
  //! reads may change meanwhile: for a host whose tree is already changed on
  //! another thread than the one of the context. Off, everything is done on
  //! the thread of the context, as in ossia.
  void set_build_apart(bool apart) noexcept
  {
    m_build_apart.store(apart, std::memory_order_relaxed);
  }
  bool build_apart() const noexcept { return m_build_apart.load(std::memory_order_relaxed); }
  //! The answers waiting to be built apart, the one being built not counted
  std::size_t answers_waiting() const;
  //! How long the system may take nothing more of the answer to a plain HTTP
  //! request before the client is given up; counted again from each part taken,
  //! 64 KiB at most, not over the whole answer. The system takes a part once
  //! the client has emptied enough of its buffers: a client that stops reading
  //! is given up, and so is one that reads, but too slowly for that, a few tens
  //! of KiB per second or less.
  static constexpr std::chrono::seconds http_timeout{30};
  bool dual_stack() const noexcept { return m_dual_stack; }
  //! Whether a request is answered, asked for each one before anything is
  //! done with it, the one that opens a WebSocket included; 403 when it says
  //! no. None by default: every request is answered. Called on the thread of
  //! the network context: it must not block. May be set at any time, from any
  //! thread; the WebSockets already open stay.
  using request_filter = std::function<bool(const http_request_info&)>;
  void set_request_filter(request_filter filter);
  void run() override;
  void stop() override;
  void close(ws_connection_handle hdl) override;

  void set_open_handler(ws_open_handler h) override;
  void set_close_handler(ws_close_handler h) override;
  void set_message_handler(ws_server_message_handler h) override;

  std::string get_remote_ip(const ws_connection_handle& hdl) override;
  std::string get_remote_endpoint(const ws_connection_handle& hdl) override;
  std::string get_local_ip(const ws_connection_handle& hdl) override;

  void send_message(ws_connection_handle hdl, const std::string& message) override;
  void send_message(ws_connection_handle hdl, const server_reply& message) override;
  void
  send_message(ws_connection_handle hdl, const rapidjson::StringBuffer& message) override;
  void send_binary_message(ws_connection_handle hdl, std::string_view message) override;
  void
  send_calls(ws_connection_handle hdl, std::string_view message, int calls) override;
  uint64_t calls_lost(const ws_connection_handle& hdl) override;
  uint64_t calls_lost() override { return m_life->calls_lost.load(); }
  void set_calls_queue_limit(std::size_t bytes) override
  {
    m_life->calls_queue_limit = bytes;
  }
  void after_pending_writes(ws_connection_handle hdl, std::function<void()> f) override;

private:
  void do_accept();
  void on_accept(boost::beast::error_code ec, boost::asio::ip::tcp::socket socket);
  void retry_accept_later();
  //! Accept failures in a row, none of them letting a connection through,
  //! that are taken for clients gone before they were accepted: beyond that,
  //! the error is logged. A client that leaves gives one failure and the next
  //! connection is accepted; an acceptor that can accept nothing gives them
  //! without end.
  static constexpr int max_accept_failures_in_a_row = 32;
  void add_connection(std::shared_ptr<beast_ws_connection> conn);
  void remember_local_port();
  void remove_connection(std::shared_ptr<beast_ws_connection> conn);
  //! Hands the request of a connection to the thread of the answers; false
  //! when that thread cannot be started
  bool queue_answer(std::shared_ptr<beast_ws_connection> conn);
  static void build_answers(std::shared_ptr<detail::beast_answer_builder> builder);
  void stop_building();

  std::shared_ptr<beast_ws_connection> find_connection(const ws_connection_handle& hdl);

  ossia::net::network_context_ptr m_context;
  std::shared_ptr<detail::beast_server_life> m_life;
  boost::asio::ip::tcp::acceptor m_acceptor;
  boost::asio::steady_timer m_accept_retry;
  int m_accept_failures_in_a_row{};
  bool m_dual_stack{};
  std::atomic<bool> m_build_apart{};
  std::shared_ptr<detail::beast_answer_builder> m_builder;
  // The port the acceptor is bound to, read once it is bound
  std::atomic<uint16_t> m_local_port{};
  std::set<std::shared_ptr<beast_ws_connection>> m_connections;
  std::mutex m_connections_mutex;

  request_filter m_request_filter;
  // The refusals already logged, one line each, and not more than 64
  std::set<std::string> m_refused;

  ws_open_handler m_on_open;
  ws_close_handler m_on_close;
  ws_server_message_handler m_on_message;
};

}
