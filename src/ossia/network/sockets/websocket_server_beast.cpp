#if !defined(__EMSCRIPTEN__)
#include <ossia/network/sockets/websocket_server_beast.hpp>

#include <ossia/detail/json.hpp>
#include <ossia/network/exceptions.hpp>
#include <ossia/network/sockets/listen_port.hpp>

#include <boost/asio/dispatch.hpp>
#include <boost/asio/ip/v6_only.hpp>

namespace ossia::net
{

/// beast_ws_connection implementation

beast_ws_connection::beast_ws_connection(
    boost::asio::ip::tcp::socket&& socket,
    std::shared_ptr<detail::beast_server_life> life)
    : m_ws{std::move(socket)}
    , m_life{std::move(life)}
{
  auto& tcp = boost::beast::get_lowest_layer(m_ws);
  tcp.expires_never();
  boost::asio::ip::tcp::no_delay opt(true);
  try
  {
    tcp.socket().set_option(opt);
  }
  catch(...)
  {
  }
}

beast_ws_connection::~beast_ws_connection() = default;

void beast_ws_connection::run()
{
  // Start by reading an HTTP request to determine if this is
  // a WebSocket upgrade or a plain HTTP request.
  do_read_http();
}

void beast_ws_connection::send_text(const std::string& msg)
{
  enqueue_write(true, msg);
}

void beast_ws_connection::send_text(const char* data, std::size_t sz)
{
  enqueue_write(true, std::string(data, sz));
}

void beast_ws_connection::send_binary(std::string_view msg)
{
  enqueue_write(false, std::string(msg));
}

void beast_ws_connection::enqueue_write(bool text, std::string data, int calls)
{
  // Sends originate on the producer thread (device/score), but a beast
  // websocket::stream is not thread-safe: it must never be written from a
  // thread other than the one running its strand, and never concurrently
  // with the in-flight async_read. Marshal every send onto the connection
  // strand and serialize them through a queue so that only one async_write
  // is ever in flight, and the payload (copied here) outlives the operation.
  // Posted, never run in place: a send made from a handler of this strand
  // would otherwise be queued before one another thread asked for earlier
  // and that waits for the handler to end, and the client would get the two
  // in the wrong order.
  boost::asio::post(
      m_ws.get_executor(),
      [self = shared_from_this(), text, calls, data = std::move(data)]() mutable {
    if(calls > 0
       && self->m_queued_calls_bytes + data.size()
              > self->m_life->calls_queue_limit.load())
    {
      if(self->m_calls_lost.fetch_add(calls) == 0)
        ossia::logger().error(
            "WS send: a client reads too slowly, calls are left out for it");
      self->m_life->calls_lost += calls;
      return;
    }
    // A client that does not read: no more is kept for it. Closing its
    // socket ends the read under way, which removes the connection.
    if(self->m_queued_bytes + data.size() > self->m_life->write_queue_limit.load())
    {
      ossia::logger().error(
          "WS send error: {} bytes wait to be written, the connection is closed",
          self->m_queued_bytes);
      boost::beast::error_code ec;
      auto& tcp = boost::beast::get_lowest_layer(self->m_ws);
      tcp.socket().shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
      tcp.socket().close(ec);
      return;
    }
    const bool idle = self->m_write_queue.empty();
    self->m_queued_bytes += data.size();
    if(calls > 0)
      self->m_queued_calls_bytes += data.size();
    self->m_write_queue.push_back({text, std::move(data), calls});
    if(idle)
      self->do_write();
  });
}

void beast_ws_connection::do_write()
{
  m_ws.text(m_write_queue.front().text);
  m_ws.async_write(
      boost::asio::buffer(m_write_queue.front().data),
      [self = shared_from_this()](boost::beast::error_code ec, std::size_t bytes) {
    self->on_write(ec, bytes);
  });
}

void beast_ws_connection::on_write(boost::beast::error_code ec, std::size_t)
{
  if(ec)
  {
    std::lock_guard lock{m_life->mutex};
    if(auto* server = m_life->server)
      server->remove_connection(shared_from_this());
    return;
  }

  m_queued_bytes -= m_write_queue.front().data.size();
  if(m_write_queue.front().calls > 0)
    m_queued_calls_bytes -= m_write_queue.front().data.size();
  m_write_queue.pop_front();
  if(!m_write_queue.empty())
  {
    do_write();
    return;
  }
  auto written = std::move(m_when_written);
  m_when_written.clear();
  for(auto& f : written)
    f();
}

void beast_ws_connection::after_pending_writes(std::function<void()> f)
{
  boost::asio::post(
      m_ws.get_executor(), [self = shared_from_this(), f = std::move(f)]() mutable {
    if(self->m_write_queue.empty())
      f();
    else
      self->m_when_written.push_back(std::move(f));
  });
}

void beast_ws_connection::close()
{
  // close() is called from the producer thread (server teardown). The stream
  // is shared with the in-flight async_read, so do the actual close on the
  // strand. Shutting the socket down aborts the pending read, which tears the
  // connection down through on_read_ws.
  boost::asio::dispatch(m_ws.get_executor(), [self = shared_from_this()] {
    boost::beast::error_code ec;
    auto& tcp = boost::beast::get_lowest_layer(self->m_ws);
    tcp.socket().shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
    tcp.socket().close(ec);
  });
}

boost::asio::ip::tcp::socket& beast_ws_connection::tcp_socket()
{
  return boost::beast::get_lowest_layer(m_ws).socket();
}

void beast_ws_connection::do_read_http()
{
  m_buffer.clear();
  m_http_req = {};

  boost::beast::http::async_read(
      boost::beast::get_lowest_layer(m_ws), m_buffer, m_http_req,
      [self = shared_from_this()](boost::beast::error_code ec, std::size_t bytes) {
    self->on_read_http(ec, bytes);
  });
}

void beast_ws_connection::on_read_http(boost::beast::error_code ec, std::size_t)
{
  if(ec)
    return;

  bool allowed = true;
  {
    std::lock_guard lock{m_life->mutex};
    if(auto* server = m_life->server)
      allowed = request_allowed(*server);
  }
  if(!allowed)
  {
    refuse_request();
    return;
  }

  // Check if this is a WebSocket upgrade request
  if(boost::beast::websocket::is_upgrade(m_http_req))
  {
    m_is_websocket = true;
    do_accept_ws();
    return;
  }

  // Plain HTTP request — handle it like websocketpp did:
  // treat as a TEXT message with the URI as payload, send back the reply.
  // The answer is made under the lock of the server and written after it,
  // without holding the thread of the context: a client slow to read a large
  // tree keeps neither the other clients nor stop() waiting. A subtree read,
  // when the server builds those apart, is built on the thread of the answers
  // and written from there.
  bool answered = false;
  {
    std::unique_lock lock{m_life->mutex};
    auto* server = m_life->server;
    if(server && server->m_on_message)
    {
      if(server->build_apart()
         && m_http_req.target().find('?') == boost::beast::string_view::npos
         && server->queue_answer(shared_from_this()))
        return;
      make_http_answer(*server);
      answered = true;
    }
  }

  if(answered)
  {
    write_http();
    return;
  }

  // HTTP connection: close after response (no keep-alive for OSCQuery)
  boost::beast::error_code close_ec;
  boost::beast::get_lowest_layer(m_ws).socket().shutdown(
      boost::asio::ip::tcp::socket::shutdown_send, close_ec);
}

bool beast_ws_connection::request_allowed(websocket_server_beast& server)
{
  namespace http = boost::beast::http;
  if(!server.m_request_filter)
    return true;

  http_request_info info;
  auto view = [](boost::beast::string_view s) {
    return std::string_view{s.data(), s.size()};
  };
  info.target = view(m_http_req.target());
  for(const auto& field : m_http_req)
  {
    if(field.name() == http::field::origin)
      info.origins.push_back(view(field.value()));
    else if(field.name() == http::field::host)
      info.hosts.push_back(view(field.value()));
    else if(boost::beast::iequals(field.name_string(), "Sec-Fetch-Site"))
      info.fetch_site = view(field.value());
    else if(field.name() == http::field::accept_language)
      info.browser = true;
    else if(field.name() == http::field::user_agent)
      info.browser |= field.value().starts_with("Mozilla/");
  }
  info.websocket = boost::beast::websocket::is_upgrade(m_http_req);
  boost::beast::error_code ec;
  const auto local = tcp_socket().local_endpoint(ec);
  if(!ec)
    info.local = local.address();

  if(server.m_request_filter(info))
    return true;

  // One line for each page or name, not one for each try of a page that
  // connects again without end
  std::string who = info.origins.empty() ? "no origin" : std::string{info.origins.front()};
  who += info.hosts.empty() ? ", no host" : ", host " + std::string{info.hosts.front()};
  if(server.m_refused.size() < 64 && server.m_refused.insert(who).second)
    ossia::logger().warn(
        "{} request refused, not from a page of this machine or of its network: {}",
        info.websocket ? "WebSocket" : "HTTP", who);
  return false;
}

void beast_ws_connection::refuse_request()
{
  namespace http = boost::beast::http;
  m_http_res = http::response<http::string_body>{
      http::status::forbidden, m_http_req.version()};
  m_http_res.set(http::field::server, "ossia");
  m_http_res.set(http::field::connection, "close");
  m_http_res.set(http::field::content_type, "text/plain");
  m_http_res.body() = "Forbidden: this web page may not reach this server\n";
  write_http();
}

void beast_ws_connection::make_http_answer(websocket_server_beast& server)
{
  namespace http = boost::beast::http;
  // An error keeps its own status: an address that does not exist is not a
  // failure of the server
  auto status = [this](http::status code) {
    m_http_res = http::response<http::string_body>{code, m_http_req.version()};
    m_http_res.set(http::field::server, "ossia");
    m_http_res.set(http::field::access_control_allow_origin, "*");
    m_http_res.set(http::field::connection, "close");
  };
  try
  {
    auto resource = std::string(m_http_req.target());
    auto reply = server.m_on_message(shared_from_this(), ws_opcode::text, resource);

    if(reply.type == server_reply::data_type::no_content)
    {
      // Nothing to say, as for an attribute the server does not know
      status(http::status::no_content);
    }
    else
    {
      status(http::status::ok);
      switch(reply.type)
      {
        case server_reply::data_type::json:
          m_http_res.set(http::field::content_type, "application/json; charset=utf-8");
          break;
        case server_reply::data_type::html:
          m_http_res.set(http::field::content_type, "text/html; charset=utf-8");
          break;
        default:
          break;
      }
      m_http_res.body() = std::move(reply.data);
    }
  }
  catch(const ossia::node_not_found_error&)
  {
    status(http::status::not_found);
  }
  catch(const ossia::bad_request_error& e)
  {
    ossia::logger().error(
        "Error in request: {} ==> {}", std::string(m_http_req.target()), e.what());
    status(http::status::bad_request);
  }
  catch(const std::exception& e)
  {
    ossia::logger().error("Error in request: {}", e.what());
    status(http::status::internal_server_error);
  }
  catch(...)
  {
    ossia::logger().error("Error in request");
    status(http::status::internal_server_error);
  }
}

void beast_ws_connection::answer_apart(websocket_server_beast& server)
{
  // Its client gone while it waited: nothing to build, nothing to write
  if(client_gone())
    return;
  make_http_answer(server);
  boost::asio::post(m_ws.get_executor(), [self = shared_from_this()] { self->write_http(); });
}

bool beast_ws_connection::client_gone()
{
  // On the thread of the answers, while the connection has no operation in
  // flight: nothing else uses its socket. A peek that finds the end of the
  // stream, or a connection reset, is a client gone; one that would block,
  // or finds bytes, a client still there.
  auto& socket = tcp_socket();
  boost::system::error_code ec;
  socket.non_blocking(true, ec);
  if(ec)
    return false;
  char byte{};
  socket.receive(boost::asio::buffer(&byte, 1), boost::asio::socket_base::message_peek, ec);
  boost::system::error_code ignored;
  socket.non_blocking(false, ignored);
  return ec == boost::asio::error::eof || ec == boost::asio::error::connection_reset
         || ec == boost::asio::error::connection_aborted;
}

void beast_ws_connection::write_http()
{
  m_http_res.prepare_payload();
  m_http_writer.emplace(m_http_res);
  // Without it a part is all that is left, and under Windows such a part is
  // over only once its last byte is taken
  m_http_writer->limit(http_part);
  write_http_some();
}

// One part of the answer at a time, the deadline counted from the last one the
// system took: a client that stops reading does not keep the answer for ever,
// one that needs more than 30 s for a large answer gets it whole. One so slow
// that the system takes nothing for 30 s is given up though it reads: see
// http_timeout
void beast_ws_connection::write_http_some()
{
  boost::beast::get_lowest_layer(m_ws).expires_after(websocket_server_beast::http_timeout);
  boost::beast::http::async_write_some(
      boost::beast::get_lowest_layer(m_ws), *m_http_writer,
      [self = shared_from_this()](boost::beast::error_code ec, std::size_t) {
    if(!ec && !self->m_http_writer->is_done())
      return self->write_http_some();
    // HTTP connection: close after response (no keep-alive for OSCQuery)
    boost::beast::error_code close_ec;
    boost::beast::get_lowest_layer(self->m_ws).socket().shutdown(
        boost::asio::ip::tcp::socket::shutdown_send, close_ec);
  });
}

void beast_ws_connection::do_accept_ws()
{
  m_ws.set_option(
      boost::beast::websocket::stream_base::timeout::suggested(
          boost::beast::role_type::server));

  m_ws.async_accept(
      m_http_req,
      [self = shared_from_this()](boost::beast::error_code ec) {
    self->on_accept_ws(ec);
  });
}

void beast_ws_connection::on_accept_ws(boost::beast::error_code ec)
{
  if(ec)
    return;

  // Notify server of new connection; a stopped server takes no connection
  {
    std::lock_guard lock{m_life->mutex};
    auto* server = m_life->server;
    if(!server)
      return;
    server->add_connection(shared_from_this());
  }

  // Start reading messages
  do_read_ws();
}

void beast_ws_connection::do_read_ws()
{
  m_buffer.clear();
  m_ws.async_read(
      m_buffer,
      [self = shared_from_this()](boost::beast::error_code ec, std::size_t bytes) {
    self->on_read_ws(ec, bytes);
  });
}

void beast_ws_connection::on_read_ws(boost::beast::error_code ec, std::size_t)
{
  std::unique_lock lock{m_life->mutex};
  auto* server = m_life->server;
  if(ec)
  {
    // Connection closed or error
    if(server)
      server->remove_connection(shared_from_this());
    return;
  }

  if(server && server->m_on_message)
  {
    auto opcode = m_ws.got_text() ? ws_opcode::text : ws_opcode::binary;
    auto data = boost::beast::buffers_to_string(m_buffer.data());

    try
    {
      auto reply = server->m_on_message(shared_from_this(), opcode, data);

      if(!reply.data.empty())
      {
        switch(reply.type)
        {
          case server_reply::data_type::json:
          case server_reply::data_type::html:
            send_text(reply.data);
            break;
          default:
            send_binary(reply.data);
            break;
        }
      }
    }
    catch(const std::exception& e)
    {
      ossia::logger().error("Error in WS message handling: {}", e.what());
    }
    catch(...)
    {
      ossia::logger().error("Error in WS message handling");
    }
  }
  lock.unlock();
  // A stopped server reads nothing more on its connections
  if(!server)
    return;

  // Continue reading
  do_read_ws();
}

/// websocket_server_beast implementation

websocket_server_beast::websocket_server_beast(ossia::net::network_context_ptr ctx)
    : m_context{std::move(ctx)}
    , m_life{std::make_shared<detail::beast_server_life>()}
    , m_acceptor{boost::asio::make_strand(m_context->context)}
    , m_accept_retry{boost::asio::make_strand(m_context->context)}
    , m_builder{std::make_shared<detail::beast_answer_builder>()}
{
  m_life->server = this;
  m_builder->server = this;
}

websocket_server_beast::~websocket_server_beast()
{
  stop();
}

void websocket_server_beast::listen(uint16_t port)
{
  boost::beast::error_code ec;
  // A port that cannot be opened, bound or listened on throws, as for
  // listen(address, port), rather than leave a server that listens nowhere
  // and says nothing: its device would be announced at the port of whoever
  // holds it.
  const auto check = [&](const char* what) {
    if(!ec)
      return;
    const auto error = ec;
    boost::beast::error_code ignored;
    m_acceptor.close(ignored);
    throw boost::system::system_error{
        error, std::string("WebSocket server: ") + what + " port " + std::to_string(port)};
  };

  // IPv4 only, unless dual stack was asked for: the OSC side of OSCQuery is
  // IPv4 (oscpack), and a server sends a client its values at the address it
  // connected from. A client that reached a dual-stack server by a name, which
  // resolves ::1 or a link-local address before an IPv4 one, would be streamed
  // its values at an address it cannot receive on: it would read the tree and
  // never see a value. On IPv4 such a client falls back to IPv4 and is served.
  if(!m_dual_stack)
  {
    const boost::asio::ip::tcp::endpoint v4{boost::asio::ip::tcp::v4(), port};
    m_acceptor.open(v4.protocol(), ec);
    check("open");
    set_own_port(m_acceptor, ec);
    check("set up");
    m_acceptor.bind(v4, ec);
    check("bind");
    remember_local_port();
    m_acceptor.listen(boost::asio::socket_base::max_listen_connections, ec);
    check("listen on");
    do_accept();
    return;
  }

#if defined(__APPLE__)
  // macOS refuses a dual-stack socket on a port held over IPv4 only when
  // another user holds it: the port is first tried over IPv4, and released
  if(port != 0)
  {
    boost::asio::ip::tcp::acceptor probe{m_context->context};
    probe.open(boost::asio::ip::tcp::v4(), ec);
    if(!ec)
    {
      set_own_port(probe, ec);
      probe.bind({boost::asio::ip::tcp::v4(), port}, ec);
      if(port_is_held(ec))
        check("bind");
    }
    ec = {};
  }
#endif

  // Listen on IPv6 with dual-stack (accepts both IPv4 and IPv6)
  boost::asio::ip::tcp::endpoint endpoint{boost::asio::ip::tcp::v6(), port};

  m_acceptor.open(endpoint.protocol(), ec);
  check("open");

  set_own_port(m_acceptor, ec);
  check("set up");

  // Allow both IPv4 and IPv6 connections on this socket
  m_acceptor.set_option(boost::asio::ip::v6_only(false), ec);
  // Not fatal if this fails (some OS don't support dual-stack)

  m_acceptor.bind(endpoint, ec);
  if(ec)
  {
    // On Windows a dual-stack socket and an IPv4 one do not conflict: a port in
    // use must not be tried over IPv4
    if(port_is_held(ec))
      check("bind");

    // Fallback to IPv4-only if dual-stack bind fails
    m_acceptor.close(ec);
    endpoint = boost::asio::ip::tcp::endpoint{boost::asio::ip::tcp::v4(), port};
    m_acceptor.open(endpoint.protocol(), ec);
    check("open");
    set_own_port(m_acceptor, ec);
    check("set up");
    m_acceptor.bind(endpoint, ec);
    check("bind");
  }
  remember_local_port();

  m_acceptor.listen(boost::asio::socket_base::max_listen_connections, ec);
  check("listen on");

  do_accept();
}

void websocket_server_beast::listen(const std::string& address, uint16_t port)
{
  // That address only: no dual stack, the other interfaces refuse the
  // connections. An address that does not parse or cannot be bound throws,
  // rather than leave a server that listens nowhere.
  const boost::asio::ip::tcp::endpoint endpoint{boost::asio::ip::make_address(address), port};
  m_acceptor.open(endpoint.protocol());
  boost::system::error_code ec;
  set_own_port(m_acceptor, ec);
  if(ec)
    throw boost::system::system_error{ec};
  m_acceptor.bind(endpoint);
  remember_local_port();
  m_acceptor.listen(boost::asio::socket_base::max_listen_connections);

  do_accept();
}

void websocket_server_beast::remember_local_port()
{
  // Port 0 lets the system choose: the port the acceptor is bound to is the
  // one to announce
  boost::system::error_code ec;
  const auto endpoint = m_acceptor.local_endpoint(ec);
  m_local_port.store(ec ? 0 : endpoint.port(), std::memory_order_release);
}

void websocket_server_beast::run()
{
  m_context->context.run();
}

void websocket_server_beast::stop()
{
  // From now on, the callbacks of the connections and of the acceptor reach
  // no server; this waits for one running on another thread
  {
    std::lock_guard life{m_life->mutex};
    m_life->server = nullptr;
  }
  // No answer built apart from now on; this waits for the one being built
  stop_building();

  boost::beast::error_code ec;
  if(m_acceptor.is_open())
    m_acceptor.close(ec);
  // A retry waiting to take the next connection reaches no server either,
  // but it has nothing left to wait for
  m_accept_retry.cancel();

  std::lock_guard lock{m_connections_mutex};
  for(auto& conn : m_connections)
    conn->close();
  m_connections.clear();
}

bool websocket_server_beast::queue_answer(std::shared_ptr<beast_ws_connection> conn)
{
  auto& b = *m_builder;
  std::lock_guard lock{b.mutex};
  if(b.stopping)
    return false;
  if(!b.thread.joinable())
  {
    try
    {
      b.thread = std::thread{build_answers, m_builder};
    }
    catch(...)
    {
      // No thread: the answer is built on the thread of the context
      return false;
    }
  }
  b.waiting.push_back(std::move(conn));
  b.wake.notify_one();
  return true;
}

void websocket_server_beast::build_answers(std::shared_ptr<detail::beast_answer_builder> b)
{
  for(;;)
  {
    std::shared_ptr<beast_ws_connection> conn;
    websocket_server_beast* server{};
    {
      std::unique_lock lock{b->mutex};
      b->wake.wait(lock, [&] { return b->stopping || !b->waiting.empty(); });
      if(b->stopping)
        return;
      conn = std::move(b->waiting.front());
      b->waiting.pop_front();
      server = b->server;
    }
    // The server lives until it is stopped, and stop() waits for this. An
    // exception out of a thread would end the process: the answer is lost
    try
    {
      conn->answer_apart(*server);
    }
    catch(...)
    {
      ossia::logger().error("Error in an HTTP answer built apart");
    }
  }
}

void websocket_server_beast::stop_building()
{
  auto& b = *m_builder;
  std::deque<std::shared_ptr<beast_ws_connection>> dropped;
  std::thread thread;
  {
    std::lock_guard lock{b.mutex};
    b.stopping = true;
    b.server = nullptr;
    dropped.swap(b.waiting);
    thread = std::move(b.thread);
  }
  b.wake.notify_all();
  if(!thread.joinable())
    return;
  // Stopped by a handler of an answer built apart: its thread ends once the
  // handler returns, and touches the server no more
  if(thread.get_id() == std::this_thread::get_id())
    thread.detach();
  else
    thread.join();
}

std::size_t websocket_server_beast::answers_waiting() const
{
  std::lock_guard lock{m_builder->mutex};
  return m_builder->waiting.size();
}

void websocket_server_beast::close(ws_connection_handle hdl)
{
  if(auto conn = find_connection(hdl))
    conn->close();
}

void websocket_server_beast::set_request_filter(request_filter filter)
{
  std::lock_guard lock{m_life->mutex};
  m_request_filter = std::move(filter);
  m_refused.clear();
}

void websocket_server_beast::set_open_handler(ws_open_handler h)
{
  m_on_open = std::move(h);
}

void websocket_server_beast::set_close_handler(ws_close_handler h)
{
  m_on_close = std::move(h);
}

void websocket_server_beast::set_message_handler(ws_server_message_handler h)
{
  m_on_message = std::move(h);
}

std::string websocket_server_beast::get_remote_ip(const ws_connection_handle& hdl)
{
  if(auto conn = find_connection(hdl))
  {
    try
    {
      return conn->tcp_socket().remote_endpoint().address().to_string();
    }
    catch(...)
    {
    }
  }
  return {};
}

std::string websocket_server_beast::get_remote_endpoint(const ws_connection_handle& hdl)
{
  if(auto conn = find_connection(hdl))
  {
    try
    {
      auto ep = conn->tcp_socket().remote_endpoint();
      return ep.address().to_string() + ":" + std::to_string(ep.port());
    }
    catch(...)
    {
    }
  }
  return {};
}

std::string websocket_server_beast::get_local_ip(const ws_connection_handle& hdl)
{
  // A plain HTTP request (?HOST_INFO) is answered on a connection that never
  // became a WebSocket, so is not registered: its handle is its own
  auto conn = find_connection(hdl);
  if(!conn)
    conn = std::static_pointer_cast<beast_ws_connection>(hdl.lock());
  if(conn)
  {
    try
    {
      auto addr = conn->tcp_socket().local_endpoint().address();
      // A dual-stack server reached over IPv4 sees a mapped address
      // (::ffff:a.b.c.d): a client needs the IPv4 one
      if(addr.is_v6() && addr.to_v6().is_v4_mapped())
        addr = boost::asio::ip::make_address_v4(boost::asio::ip::v4_mapped, addr.to_v6());
      return addr.to_string();
    }
    catch(...)
    {
    }
  }
  return {};
}

void websocket_server_beast::send_message(
    ws_connection_handle hdl, const std::string& message)
{
  if(auto conn = find_connection(hdl))
    conn->send_text(message);
}

void websocket_server_beast::send_message(
    ws_connection_handle hdl, const server_reply& message)
{
  if(auto conn = find_connection(hdl))
  {
    switch(message.type)
    {
      case server_reply::data_type::json:
      case server_reply::data_type::html:
        conn->send_text(message.data);
        break;
      default:
        conn->send_binary(message.data);
        break;
    }
  }
}

void websocket_server_beast::send_message(
    ws_connection_handle hdl, const rapidjson::StringBuffer& message)
{
  if(auto conn = find_connection(hdl))
    conn->send_text(message.GetString(), message.GetSize());
}

void websocket_server_beast::send_binary_message(
    ws_connection_handle hdl, std::string_view message)
{
  if(auto conn = find_connection(hdl))
    conn->send_binary(message);
}

void websocket_server_beast::send_calls(
    ws_connection_handle hdl, std::string_view message, int calls)
{
  if(auto conn = find_connection(hdl))
    conn->enqueue_write(false, std::string(message), calls);
}

uint64_t websocket_server_beast::calls_lost(const ws_connection_handle& hdl)
{
  auto conn = find_connection(hdl);
  return conn ? conn->m_calls_lost.load() : 0;
}

void websocket_server_beast::after_pending_writes(
    ws_connection_handle hdl, std::function<void()> f)
{
  if(auto conn = find_connection(hdl))
    conn->after_pending_writes(std::move(f));
  else
    f();
}

void websocket_server_beast::do_accept()
{
  m_acceptor.async_accept(
      boost::asio::make_strand(m_context->context),
      [life = m_life](boost::beast::error_code ec, boost::asio::ip::tcp::socket socket) {
    std::lock_guard lock{life->mutex};
    if(auto* server = life->server)
      server->on_accept(ec, std::move(socket));
  });
}

// An acceptor that fails on every connection would spin on do_accept(): the
// next one is taken a little later. A stopped server takes none.
void websocket_server_beast::retry_accept_later()
{
  m_accept_retry.expires_after(std::chrono::milliseconds(50));
  m_accept_retry.async_wait([life = m_life](const boost::system::error_code& ec) {
    if(ec)
      return;
    std::lock_guard lock{life->mutex};
    if(auto* server = life->server)
      server->do_accept();
  });
}

void websocket_server_beast::on_accept(
    boost::beast::error_code ec, boost::asio::ip::tcp::socket socket)
{
  if(ec)
  {
    // The acceptor was closed: stop the loop. Any other error must not kill
    // the listener — keep accepting.
    if(ec == boost::asio::error::operation_aborted)
      return;
    // A client gone before it was accepted (a mirror stopped as it connects,
    // a port scan) is no error. On macOS accept(2) succeeds for it, and asio
    // reports EINVAL while it sets up a socket whose peer has already left:
    // measured here, of 200 clients that connect and reset, accept(2) never
    // failed while asio gave EINVAL for 43 to 68 of them.
    const bool client_gone = ec == boost::asio::error::connection_aborted
                             || ec == boost::asio::error::connection_reset
                             || ec == boost::asio::error::invalid_argument;
    // EINVAL also comes from an acceptor that can accept nothing at all, one
    // that never listened for instance, and neither the acceptor nor the
    // socket handed back tells the two apart. What tells them apart is that
    // a client gone lets the next connection through: measured, never more
    // than one failure in a row, where an acceptor that accepts nothing
    // fails without end. Beyond that count the error is logged, and the next
    // connection taken later, so it cannot spin unseen.
    if(client_gone && ++m_accept_failures_in_a_row <= max_accept_failures_in_a_row)
    {
      do_accept();
      return;
    }
    ossia::logger().error("WS accept error: {}", ec.message());
    m_accept_failures_in_a_row = 0;
    retry_accept_later();
    return;
  }

  m_accept_failures_in_a_row = 0;

  // Create connection and start reading
  auto conn = std::make_shared<beast_ws_connection>(std::move(socket), m_life);
  conn->run();

  // Accept next connection
  do_accept();
}

void websocket_server_beast::add_connection(std::shared_ptr<beast_ws_connection> conn)
{
  ws_connection_handle hdl = conn;
  {
    std::lock_guard lock{m_connections_mutex};
    m_connections.insert(std::move(conn));
  }

  if(m_on_open)
    m_on_open(hdl);
}

void websocket_server_beast::remove_connection(std::shared_ptr<beast_ws_connection> conn)
{
  ws_connection_handle hdl = conn;

  // Once: a connection that fails is reported by its read and by its write
  bool removed = false;
  {
    std::lock_guard lock{m_connections_mutex};
    removed = m_connections.erase(conn) > 0;
  }

  if(removed && m_on_close)
    m_on_close(hdl);
}

std::shared_ptr<beast_ws_connection>
websocket_server_beast::find_connection(const ws_connection_handle& hdl)
{
  auto sp = hdl.lock();
  if(!sp)
    return nullptr;

  // Return a shared_ptr (not a raw pointer): the caller dereferences the
  // connection on the producer thread while the io thread may concurrently
  // remove and destroy it. Holding a strong ref keeps it alive for the call.
  std::lock_guard lock{m_connections_mutex};
  auto it = m_connections.find(
      std::static_pointer_cast<beast_ws_connection>(sp));
  if(it != m_connections.end())
    return *it;
  return nullptr;
}

}
#endif
