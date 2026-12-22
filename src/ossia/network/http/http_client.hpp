#pragma once
#include <ossia/detail/config.hpp>

#include <ossia/detail/logger.hpp>

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace ossia::net
{

/// Asynchronous HTTP/1.1 GET-style request used by the OSCQuery mirror and
/// the QML HTTP protocol.
///
/// This is a thin wrapper around boost::beast::http::async_* that preserves
/// the historical Fun/Err callable interface used by callers:
///   - Fun::reserve_expect: static constexpr buffer size hint (no longer
///     load-bearing — Beast manages its own buffer — but kept for ABI
///     compatibility)
///   - Fun(*this, body): success callback, body is passed as std::string
///   - Err(*this): error callback; error() then says what failed. An Err
///     with a static member `quiet` writes the error itself (the mirror's
///     value reads, at most one line a second): the request does not.
///
/// Typical use:
///   auto req = std::make_shared<http_get_request<F, E>>(
///       F{}, E{}, ctx, "example.com", "/some/path");
///   req->resolve("example.com", "80");
template <typename Fun, typename Err>
class http_get_request
    : public std::enable_shared_from_this<http_get_request<Fun, Err>>
{
public:
  using std::enable_shared_from_this<http_get_request<Fun, Err>>::shared_from_this;

  http_get_request(
      Fun f, Err err, boost::asio::io_context& ctx, const std::string& server,
      const std::string& path, std::string_view verb = "GET")
      : m_resolver{boost::asio::make_strand(ctx)}
      , m_stream{boost::asio::make_strand(ctx)}
      , m_host{server}
      , m_target{server + path}
      , m_fun{std::move(f)}
      , m_err{std::move(err)}
  {
    namespace http = boost::beast::http;

    auto v = http::string_to_verb(std::string{verb});
    if(v == http::verb::unknown)
      v = http::verb::get;
    m_req.method(v);
    m_req.version(11);
    m_req.target(percent_encode_spaces(path));
    // An IPv6 address goes between brackets (RFC 7230, 5.4 and RFC 3986, 3.2.2)
    m_req.set(
        http::field::host,
        server.find(':') != std::string::npos && server.front() != '['
            ? "[" + server + "]"
            : server);
    m_req.set(http::field::accept, "*/*");
    m_req.set(http::field::user_agent, "ossia");
    m_req.set(http::field::connection, "close");
  }

  ~http_get_request()
  {
    if(m_finished)
    {
      try
      {
        m_finished();
      }
      catch(...)
      {
      }
    }
  }

  //! Called once the request is over, whatever its outcome (answer, error,
  //! 204, or its context gone): when the request is destroyed.
  void on_finished(std::function<void()> f) { m_finished = std::move(f); }

  void resolve(const std::string& server, const std::string& port)
  {
    // What an error names: the host as it is resolved, and the request
    const auto path = m_target.substr(std::min(m_target.find('/'), m_target.size()));
    m_target = server + ":" + port + path;
    m_resolver.async_resolve(
        server, port,
        [self = this->shared_from_this()](
            const boost::beast::error_code& ec,
            const boost::asio::ip::tcp::resolver::results_type& results) {
      self->on_resolve(ec, results);
    });
  }

  void close()
  {
    boost::beast::error_code ec;
    m_stream.socket().shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
    m_stream.socket().close(ec);
  }

  //! The status of the answer, once its header came; 0 before
  unsigned int status() const noexcept
  {
    return m_parser.is_header_done() ? m_parser.get().result_int() : 0;
  }

  //! What failed, for Err: the network error, or "status code N"
  const std::string& error() const noexcept { return m_error; }

  //! The largest body read, in bytes, 256 MiB by default. Set before
  //! resolve(). A larger body is not read past the limit, nor past its header
  //! when its Content-Length says so: Err is called, and body_too_large() is
  //! then true.
  void set_body_limit(std::uint64_t bytes) noexcept { m_bodyLimit = bytes; }

  //! How long the server may stay silent before the request is given up: to
  //! accept the connection, to answer, and between two parts of its answer. An
  //! answer that keeps coming is read to its end, however long it takes.
  static constexpr std::chrono::seconds silence_timeout{30};
  //! Called each time something comes from the server: the connection, then
  //! each part of the answer. Set before resolve().
  void on_heard(std::function<void()> f) { m_heard = std::move(f); }
  bool body_too_large() const noexcept { return m_bodyTooLarge; }
  //! host:port and path
  const std::string& target() const noexcept { return m_target; }

private:
  static std::string percent_encode_spaces(const std::string& path)
  {
    // Technically other characters should be encoded too, but they aren't
    // legal in OSC address patterns — preserve historical behaviour.
    std::string out;
    out.reserve(path.size());
    for(char c : path)
    {
      if(c == ' ')
        out += "%20";
      else
        out.push_back(c);
    }
    return out;
  }

  void fail(std::string what)
  {
    m_error = std::move(what);
    if constexpr(!requires { Err::quiet; })
      ossia::logger().error("HTTP Error: {}: {}", m_target, m_error);
    m_err(*this);
  }

  void on_resolve(
      const boost::beast::error_code& ec,
      const boost::asio::ip::tcp::resolver::results_type& results)
  {
    if(ec)
    {
      fail(ec.message());
      return;
    }
    m_stream.expires_after(silence_timeout);
    m_stream.async_connect(
        results,
        [self = this->shared_from_this()](
            const boost::beast::error_code& ec,
            const boost::asio::ip::tcp::resolver::results_type::endpoint_type&) {
      self->on_connect(ec);
    });
  }

  void on_connect(const boost::beast::error_code& ec)
  {
    if(ec)
    {
      fail(ec.message());
      return;
    }
    if(m_heard)
      m_heard();
    m_stream.expires_after(silence_timeout);
    boost::beast::http::async_write(
        m_stream, m_req,
        [self = this->shared_from_this()](
            const boost::beast::error_code& ec, std::size_t bytes) {
      self->on_write(ec, bytes);
    });
  }

  void on_write(const boost::beast::error_code& ec, std::size_t)
  {
    if(ec)
    {
      fail(ec.message());
      return;
    }
    // An explicit limit: OSCQuery namespace dumps regularly exceed Beast's
    // default 1 MiB cap.
    m_parser.body_limit(m_bodyLimit);
    // The body with the header when they come together, as async_read does
    m_parser.eager(true);
    read_some();
  }

  // One part of the answer at a time, the deadline counted from the last one:
  // over the whole answer, it cut a large tree that was still coming
  void read_some()
  {
    m_stream.expires_after(silence_timeout);
    boost::beast::http::async_read_some(
        m_stream, m_buffer, m_parser,
        [self = this->shared_from_this()](
            const boost::beast::error_code& ec, std::size_t bytes) {
      if(!ec)
      {
        if(self->m_heard)
          self->m_heard();
        if(!self->m_parser.is_done())
          return self->read_some();
      }
      self->on_read(ec, bytes);
    });
  }

  void on_read(const boost::beast::error_code& ec, std::size_t)
  {
    if(ec && ec != boost::beast::http::error::end_of_stream
       && ec != boost::asio::error::eof)
    {
      if(ec == boost::beast::http::error::body_limit)
      {
        m_bodyTooLarge = true;
        close();
        fail("the body is larger than " + std::to_string(m_bodyLimit) + " bytes");
        return;
      }
      fail(ec.message());
      return;
    }

    auto& res = m_parser.get();
    auto status = res.result_int();
    // No content: the server has nothing to say about what was asked. Who
    // waits for an answer is told there will be none.
    if(status == 204)
    {
      if constexpr(requires { m_err.no_content(*this); })
        m_err.no_content(*this);
      close();
      return;
    }
    if(status != 200)
    {
      fail("status code " + std::to_string(status));
      close();
      return;
    }

    // Reserve a small tail so RapidJSON's SIMD parser, which reads past
    // the end of the buffer, doesn't overrun. The previous implementation
    // baked the same +16 reservation in.
    auto& body = res.body();
    std::string out;
    out.reserve(body.size() + 16);
    out.assign(body.begin(), body.end());

    m_fun(*this, out);
    close();
  }

  boost::asio::ip::tcp::resolver m_resolver;
  boost::beast::tcp_stream m_stream;
  boost::beast::flat_buffer m_buffer;
  boost::beast::http::request<boost::beast::http::empty_body> m_req;
  boost::beast::http::response_parser<boost::beast::http::string_body> m_parser;
  std::string m_host;
  std::string m_target;
  Fun m_fun;
  Err m_err;
  std::string m_error;
  std::function<void()> m_finished;
  std::function<void()> m_heard;
  std::uint64_t m_bodyLimit{256u * 1024u * 1024u};
  bool m_bodyTooLarge{};
};

}
