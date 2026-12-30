#if !defined(__EMSCRIPTEN__)
#include <ossia/network/sockets/websocket_client_beast.hpp>

#include <ossia/detail/json.hpp>
#include <ossia/network/context_functions.hpp>

#include <boost/asio/dispatch.hpp>
#include <boost/asio/post.hpp>

#include <algorithm>

namespace ossia::net
{

// One connection, from connect() to its end. Its operations hold it, and it
// reaches the client through with_client() only: the client may be gone.
// Everything here runs on the strand of the stream, but where it says so.
struct websocket_client_beast::session : std::enable_shared_from_this<session>
{
  using stream_type = boost::beast::websocket::stream<boost::beast::tcp_stream>;
  using results_type = boost::asio::ip::tcp::resolver::results_type;

  session(websocket_client_beast& c, ws_parsed_uri uri)
      : context{c.m_context}
      , owned_context{c.m_owned_context.get()}
      , host{std::move(uri.host)}
      , port{std::move(uri.port)}
      , path{std::move(uri.path)}
      , write_queue_limit{c.m_write_queue_limit}
      , ping_interval{c.m_ping_interval}
      , idle_timeout{c.m_idle_timeout}
      , ws{boost::asio::make_strand(c.m_context)}
      , resolver{ws.get_executor()}
      , keepalive{ws.get_executor()}
      , client{&c}
      , on_message{c.m_on_message}
  {
    using namespace std::chrono_literals;
    // An interval of 0 pings without a pause; one that is not below the
    // timeout leaves a server at rest silent until it is dropped
    if(idle_timeout > 0ms && (ping_interval <= 0ms || ping_interval >= idle_timeout))
    {
      const auto half = std::max(idle_timeout / 2, std::chrono::milliseconds{1});
      ossia::logger().warn(
          "WS: a ping interval of {} ms does not fit an idle timeout of {} ms, "
          "{} ms is used",
          ping_interval.count(), idle_timeout.count(), half.count());
      ping_interval = half;
    }

    // The pings and the silence of the server are kept by arm_keepalive():
    // the idle timeout of the stream pings at half its time and closes at the
    // end of it, which cannot give a ping every interval and a timeout longer
    // than two of them
    boost::beast::websocket::stream_base::timeout timeout{};
    timeout.handshake_timeout = std::chrono::seconds(30);
    timeout.idle_timeout = boost::beast::websocket::stream_base::none();
    timeout.keep_alive_pings = false;
    ws.set_option(timeout);

    // A ping, a pong or a close from the server is a frame received too.
    // Called by the reads, which hold the session
    ws.control_callback(
        [this](boost::beast::websocket::frame_type, boost::beast::string_view) {
      last_received = std::chrono::steady_clock::now();
    });

    ws.set_option(
        boost::beast::websocket::stream_base::decorator(
            [](boost::beast::websocket::request_type& req) {
      req.set(boost::beast::http::field::user_agent, "ossia");
    }));
  }

  // Any thread
  bool is_open() const noexcept { return open && !stopped; }

  // Any thread. The mutex is held while the client is used, so that its
  // destructor waits for a callback that runs in another thread. A callback
  // may destroy the client: f does not touch it after calling one.
  template <typename F>
  void with_client(F&& f)
  {
    std::lock_guard lock{client_mutex};
    if(client)
      f(*client);
  }

  // Any thread: the client is not used any more once this returns
  void detach()
  {
    // Released after the mutex: what the handler holds may do anything
    std::shared_ptr<ws_client_message_handler> released;
    std::lock_guard lock{client_mutex};
    client = nullptr;
    released.swap(on_message);
  }

  // Any thread
  void start()
  {
    boost::asio::dispatch(
        ws.get_executor(), [self = shared_from_this()] { self->resolve(); });
  }

  // Any thread.
  // Forcefully close the underlying TCP socket: a synchronous WebSocket close
  // handshake would deadlock if the peer's io_context is not running. The
  // socket is closed on its strand, where the reads and writes in flight run:
  // closed from the calling thread, it raced with them, and a write the
  // client's thread was doing crashed on it. An owned io_context is stopped
  // there too, so that run() returns in connect_and_run(). Stopped already,
  // its connection is over and closed, while its thread may still be ending
  // a handler: nothing is touched. When nothing runs an io_context given to
  // the client any more, the socket is closed here.
  void stop()
  {
    stopped = true;
    open = false;
    if(owned_context && owned_context->stopped())
      return;
    auto close = [self = shared_from_this()] {
      self->resolver.cancel();
      self->keepalive.cancel();
      self->close_socket();
      self->stop_owned_context();
    };
    if(context.stopped())
    {
      std::lock_guard lock{stop_mutex};
      close();
    }
    else
    {
      boost::asio::dispatch(ws.get_executor(), std::move(close));
    }
  }

  // Left alone when the client is destroyed, or connected again: its context
  // is that of another connection then
  void stop_owned_context()
  {
    with_client([this](websocket_client_beast&) {
      if(owned_context)
        owned_context->stop();
    });
  }

  void resolve()
  {
    if(stopped)
      return fail();
    resolver.async_resolve(
        host, port,
        [self = shared_from_this()](boost::beast::error_code ec, results_type results) {
      self->on_resolve(ec, std::move(results));
    });
  }

  void on_resolve(boost::beast::error_code ec, results_type results)
  {
    if(ec || stopped)
      return fail();

    boost::beast::get_lowest_layer(ws).async_connect(
        results, [self = shared_from_this()](
                     boost::beast::error_code ec, results_type::endpoint_type) {
      self->on_connect(ec);
    });
  }

  void on_connect(boost::beast::error_code ec)
  {
    if(ec || stopped)
      return fail();

    boost::beast::get_lowest_layer(ws).expires_never();
    boost::asio::ip::tcp::no_delay opt(true);
    try
    {
      boost::beast::get_lowest_layer(ws).socket().set_option(opt);
    }
    catch(...)
    {
    }

    // Use host:port for the Host header. remote_endpoint() can throw if the
    // peer disconnected meanwhile; this runs inside an io_context handler, where
    // an exception would propagate out of run() and stop all networking, so use
    // the non-throwing overload.
    // An IPv6 address goes between brackets (RFC 7230, 5.4)
    auto header = host.find(':') != std::string::npos ? "[" + host + "]" : host;
    {
      boost::beast::error_code ep_ec;
      auto ep = boost::beast::get_lowest_layer(ws).socket().remote_endpoint(ep_ec);
      if(!ep_ec)
        header += ":" + std::to_string(ep.port());
    }

    ws.async_handshake(
        header, path, [self = shared_from_this()](boost::beast::error_code ec) {
      self->on_handshake(ec);
    });
  }

  void on_handshake(boost::beast::error_code ec)
  {
    if(ec || stopped)
      return fail();

    open = true;
    with_client([](websocket_client_beast& c) { c.on_open(); });

    // The silence is counted from the opening
    const auto now = std::chrono::steady_clock::now();
    last_received = now;
    next_ping = now + ping_interval;
    arm_keepalive();

    // Start reading
    do_read();
  }

  // The connection could not be made
  void fail()
  {
    with_client([](websocket_client_beast& c) { c.on_fail(); });
    finish();
  }

  void arm_keepalive()
  {
    if(idle_timeout <= std::chrono::milliseconds{0} || !is_open())
      return;
    keepalive.expires_at(std::min(next_ping, last_received + idle_timeout));
    keepalive.async_wait([self = shared_from_this()](boost::beast::error_code ec) {
      self->on_keepalive(ec);
    });
  }

  void on_keepalive(boost::beast::error_code ec)
  {
    if(ec == boost::asio::error::operation_aborted || !is_open())
      return;

    const auto now = std::chrono::steady_clock::now();
    if(now - last_received >= idle_timeout)
    {
      // The read in flight fails on the closed socket, and on_read() tells
      // that the connection is over
      ossia::logger().error(
          "WS: nothing received from the server for {} ms, the connection is closed",
          std::chrono::duration_cast<std::chrono::milliseconds>(now - last_received)
              .count());
      close_socket();
      return;
    }

    if(now >= next_ping)
    {
      // One ping at a time: a ping not yet written is a server that does not
      // read, which its silence will tell
      if(!ping_in_flight)
      {
        ping_in_flight = true;
        ws.async_ping({}, [self = shared_from_this()](boost::beast::error_code) {
          self->ping_in_flight = false;
        });
      }
      next_ping = now + ping_interval;
    }
    arm_keepalive();
  }

  void close_socket()
  {
    boost::beast::error_code ec;
    auto& socket = boost::beast::get_lowest_layer(ws).socket();
    socket.shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
    socket.close(ec);
  }

  // The connection is over. The stream keeps the timer of its idle timeout
  // until it is closed: left there, it would keep a context of its own running,
  // and whoever waits for connect_and_run() to return waiting.
  void finish()
  {
    keepalive.cancel();
    boost::beast::error_code ec;
    boost::beast::get_lowest_layer(ws).socket().close(ec);
    stop_owned_context();
  }

  // A message is read frame by frame: each frame received, even a part of a
  // long message, tells that the server is there
  void do_read()
  {
    ws.async_read_some(
        buffer, 0,
        [self = shared_from_this()](boost::beast::error_code ec, std::size_t) {
      self->on_read(ec);
    });
  }

  void on_read(boost::beast::error_code ec)
  {
    if(ec)
    {
      open = false;
      with_client([](websocket_client_beast& c) { c.on_close(); });
      finish();
      return;
    }

    last_received = std::chrono::steady_clock::now();
    if(!ws.is_message_done())
    {
      do_read();
      return;
    }

    with_client([this](websocket_client_beast&) {
      // Kept here: the handler may destroy the client, and itself with it
      if(auto handler = on_message; handler && *handler)
      {
        auto opcode = ws.got_text() ? ws_opcode::text : ws_opcode::binary;
        auto data = boost::beast::buffers_to_string(buffer.data());
        ws_connection_handle hdl; // not used for client
        (*handler)(hdl, opcode, data);
      }
    });
    buffer.clear();

    do_read();
  }

  // Any thread.
  // A beast websocket::stream is not thread-safe. send_*() is called from the
  // producer thread, so marshal the write onto the stream strand and serialize
  // through a queue (one async_write in flight at a time, payload copied here
  // so it outlives the operation). This never runs concurrently with the read.
  void enqueue_write(bool text, std::string data)
  {
    boost::asio::dispatch(
        ws.get_executor(),
        [self = shared_from_this(), text, data = std::move(data)]() mutable {
      self->write(text, std::move(data));
    });
  }

  void write(bool text, std::string data)
  {
    // A server that does not read: no more is kept for it
    if(queued_bytes + data.size() > write_queue_limit->load())
    {
      ossia::logger().error(
          "WS send error: {} bytes wait to be written, the connection is closed",
          queued_bytes);
      close_socket();
      return;
    }
    const bool idle = write_queue.empty();
    queued_bytes += data.size();
    write_queue.emplace_back(text, std::move(data));
    if(idle)
      do_write();
  }

  void do_write()
  {
    ws.text(write_queue.front().first);
    ws.async_write(
        boost::asio::buffer(write_queue.front().second),
        [self = shared_from_this()](boost::beast::error_code ec, std::size_t) {
      self->on_write(ec);
    });
  }

  void on_write(boost::beast::error_code ec)
  {
    if(ec)
    {
      ossia::logger().error("WS send error: {}", ec.message());
      write_queue.clear();
      queued_bytes = 0;
      written();
      return;
    }

    queued_bytes -= write_queue.front().second.size();
    write_queue.pop_front();
    if(!write_queue.empty())
      do_write();
    else
      written();
  }

  // Any thread.
  // Posted, never run in place: called from the thread of the connection,
  // it still comes after the writes other threads have posted before it
  void after_pending_writes(std::function<void()> f)
  {
    boost::asio::post(
        ws.get_executor(), [self = shared_from_this(), f = std::move(f)]() mutable {
      self->when_written.push_back(std::move(f));
      if(self->write_queue.empty())
        self->written();
    });
  }

  // Nothing waits any more: calls what after_pending_writes() was given
  void written()
  {
    auto when = std::move(when_written);
    when_written.clear();
    for(auto& f : when)
      with_client([&f](websocket_client_beast&) { f(); });
  }

  boost::asio::io_context& context;
  boost::asio::io_context* const owned_context;
  const std::string host, port, path;
  const std::shared_ptr<std::atomic<std::size_t>> write_queue_limit;
  std::chrono::milliseconds ping_interval, idle_timeout;

  stream_type ws;
  boost::asio::ip::tcp::resolver resolver;
  boost::asio::steady_timer keepalive;
  std::chrono::steady_clock::time_point last_received{}, next_ping{};
  bool ping_in_flight{};
  // With the connection: nothing read before it ended is left for the next
  boost::beast::flat_buffer buffer;

  // {is_text, payload}
  std::deque<std::pair<bool, std::string>> write_queue;
  std::size_t queued_bytes{};
  // Called once the queue is empty
  std::vector<std::function<void()>> when_written;

  // Any thread
  std::atomic_bool open{false};
  std::atomic_bool stopped{false};
  std::mutex stop_mutex;

  // Under client_mutex. Recursive: a callback may destroy the client, or
  // connect it again
  std::recursive_mutex client_mutex;
  websocket_client_beast* client{};
  std::shared_ptr<ws_client_message_handler> on_message;
};

websocket_client_beast::websocket_client_beast(boost::asio::io_context& ctx)
    : m_context{ctx}
{
}

websocket_client_beast::websocket_client_beast(
    boost::asio::io_context& ctx, ws_client_message_handler handler)
    : m_context{ctx}
    , m_on_message{std::make_shared<ws_client_message_handler>(std::move(handler))}
{
}

websocket_client_beast::websocket_client_beast(ws_client_message_handler handler)
    : m_owned_context{std::make_unique<boost::asio::io_context>()}
    , m_context{*m_owned_context}
    , m_on_message{std::make_shared<ws_client_message_handler>(std::move(handler))}
{
}

websocket_client_beast::~websocket_client_beast()
{
  if(auto s = current())
  {
    s->stop();
    s->detach();
  }
}

std::shared_ptr<websocket_client_beast::session> websocket_client_beast::current() const
{
  std::lock_guard lock{m_mutex};
  return m_session;
}

void websocket_client_beast::connect(const std::string& uri)
{
  // The io_context may be the client's own, or the program's
  start_winsock();

  auto parsed = parse_websocket_uri(uri);

  // TLS is not implemented in the beast backend yet. Rather than silently
  // connecting in plaintext to a wss:// endpoint (a security downgrade), fail
  // loudly so the caller knows the secure expectation could not be met.
  if(parsed.secure)
  {
    ossia::logger().error(
        "wss:// / https:// requested but TLS is not supported by this "
        "WebSocket backend: {}",
        uri);
    on_fail();
    return;
  }

  auto s = std::make_shared<session>(*this, std::move(parsed));
  auto previous = s;
  {
    std::lock_guard lock{m_mutex};
    previous.swap(m_session);
  }
  // Outside of m_mutex: a callback of the previous connection may take it
  if(previous)
  {
    previous->detach();
    previous->stop();
  }
  s->start();
}

void websocket_client_beast::connect_and_run(const std::string& uri)
{
  connect(uri);
  m_context.run();
  m_context.restart();
}

void websocket_client_beast::stop()
{
  if(auto s = current())
    s->stop();
  else if(m_owned_context)
    m_owned_context->stop();
}

bool websocket_client_beast::connected() const
{
  auto s = current();
  return s && s->is_open();
}

void websocket_client_beast::send_message(const std::string& request)
{
  enqueue_write(true, request);
}

void websocket_client_beast::send_message(const rapidjson::StringBuffer& request)
{
  enqueue_write(true, std::string(request.GetString(), request.GetSize()));
}

void websocket_client_beast::send_binary_message(std::string_view request)
{
  enqueue_write(false, std::string(request));
}

void websocket_client_beast::enqueue_write(bool text, std::string data)
{
  if(auto s = current(); s && s->is_open())
    s->enqueue_write(text, std::move(data));
}

void websocket_client_beast::after_pending_writes(std::function<void()> f)
{
  if(auto s = current(); s && s->is_open())
    s->after_pending_writes(std::move(f));
  else
    f();
}

}
#endif
