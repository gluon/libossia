#pragma once
#include <ossia/detail/logger.hpp>
#include <ossia/network/sockets/configuration.hpp>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/multicast.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/ip/v6_only.hpp>
#include <boost/asio/local/datagram_protocol.hpp>
#include <boost/asio/placeholders.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/write.hpp>

#if !defined(_WIN32)
#include <sys/socket.h>
#endif

#include <nano_signal_slot.hpp>

#include <memory>
#include <mutex>

namespace ossia::net
{
namespace detail
{
// close() posts the closing of a socket to its context. The owner may destroy
// the socket before the context runs it (a protocol stopped and deleted at
// once): the closing holds this, and does nothing once the socket is gone.
// The mutex keeps the destruction and a closing running on another thread
// apart; recursive, since a slot of on_close may destroy the socket.
//
// A datagram is handed to its callback under the same mutex, and only while
// the socket is alive and receiving: the destruction of the socket, and
// stop_receiving(), wait for a datagram being handled on another thread, and
// none is handled after them. The callback of a datagram belongs to the owner
// of the socket, which goes with it.
struct udp_socket_life
{
  std::recursive_mutex mutex;
  bool alive{true};
  bool receiving{true};
};

inline void end_udp_socket_life(const std::shared_ptr<udp_socket_life>& life)
{
  if(!life)
    return;
  std::lock_guard lock{life->mutex};
  life->alive = false;
}
}

class udp_receive_socket
{
  using proto = boost::asio::ip::udp;

public:
  udp_receive_socket(boost::asio::io_context& ctx)
      : m_context{ctx}
      , m_socket{boost::asio::make_strand(ctx)}
  {
  }

  udp_receive_socket(const inbound_socket_configuration& conf, boost::asio::io_context& ctx)
      : m_context{ctx}
      , m_endpoint{boost::asio::ip::make_address(conf.bind), conf.port}
      , m_socket{boost::asio::make_strand(ctx)}
      , m_multicast_group{conf.multicast_group}
      , m_multicast_interface{conf.multicast_interface}
  {
  }

  ~udp_receive_socket() { detail::end_udp_socket_life(m_life); }

  void assign(int sock) { m_socket.assign(m_endpoint.protocol(), sock); }

  //! The port the socket is bound to, once open() returned: the one the
  //! system chose when it was given 0. 0 when it cannot say. Call it before
  //! receiving: the endpoint of the configuration is overwritten by the
  //! sender of each datagram.
  uint16_t local_port() const
  {
    boost::system::error_code ec;
    const auto endpoint = m_socket.local_endpoint(ec);
    return ec ? 0 : endpoint.port();
  }

  //! No datagram is handed to a callback from now on; waits for one being
  //! handled on another thread. Not to be called with a lock that callback
  //! takes. open() receives again.
  void stop_receiving()
  {
    std::lock_guard lock{m_life->mutex};
    m_life->receiving = false;
  }

  void open()
  {
    {
      std::lock_guard lock{m_life->mutex};
      m_life->receiving = true;
    }
    m_socket.open(m_endpoint.protocol());
    if(m_endpoint.address().is_v6())
    {
      boost::system::error_code ec;
      m_socket.set_option(boost::asio::ip::v6_only(false), ec);
    }
    if(!m_multicast_group.empty())
    {
      m_socket.set_option(boost::asio::ip::udp::socket::reuse_address(true));
#if defined(SO_REUSEPORT)
      // macOS / *BSD require SO_REUSEPORT in addition to SO_REUSEADDR for
      // multiple processes to share a multicast port. On Linux it's harmless
      // (kernel allows it for multicast). Windows has no SO_REUSEPORT.
      using reuse_port
          = boost::asio::detail::socket_option::boolean<SOL_SOCKET, SO_REUSEPORT>;
      boost::system::error_code ec;
      m_socket.set_option(reuse_port(true), ec);
#endif
    }
    m_socket.bind(m_endpoint);
    if(!m_multicast_group.empty())
    {
      const auto group = boost::asio::ip::make_address_v4(m_multicast_group);
      const auto iface = boost::asio::ip::make_address_v4(m_multicast_interface);
      m_socket.set_option(boost::asio::ip::multicast::join_group(group, iface));
    }
  }

  void close()
  {
    // The socket is looked at on the thread of its context only: a close
    // asked twice (stop, then the destructor) read it there while the first
    // one closed it
    boost::asio::post(m_context, [this, life = m_life] {
      std::lock_guard lock{life->mutex};
      if(!life->alive || !m_socket.is_open())
        return;
      boost::system::error_code ec;
      m_socket.shutdown(boost::asio::ip::udp::socket::shutdown_both, ec);
      m_socket.close(ec);
      on_close();
    });
  }

  template <typename F>
  void receive(F f)
  {
    m_socket.async_receive_from(
        boost::asio::mutable_buffer(&m_data[0], std::size(m_data)), m_endpoint,
        [this, f, life = m_life](auto ec, std::size_t sz) {
      if(ec == boost::asio::error::operation_aborted)
        return;
      // Nothing of a socket that is gone or stopped is touched
      std::lock_guard lock{life->mutex};
      if(!life->alive || !life->receiving)
        return;

      if(!ec && sz > 0)
      {
        try
        {
          f(m_data, sz);
        }
        catch(const std::exception& e)
        {
          ossia::logger().error("[udp_socket::receive]: {}", e.what());
        }
        catch(...)
        {
          ossia::logger().error("[udp_socket::receive]: unknown error");
        }
      }

      this->receive(f);
        });
  }

  // As receive, with the endpoint each datagram comes from:
  // f(data, size, sender)
  template <typename F>
  void receive_from(F f)
  {
    m_socket.async_receive_from(
        boost::asio::mutable_buffer(&m_data[0], std::size(m_data)), m_sender,
        [this, f, life = m_life](auto ec, std::size_t sz) {
      if(ec == boost::asio::error::operation_aborted)
        return;
      // Nothing of a socket that is gone or stopped is touched
      std::lock_guard lock{life->mutex};
      if(!life->alive || !life->receiving)
        return;

      if(!ec && sz > 0)
      {
        try
        {
          f(m_data, sz, m_sender);
        }
        catch(const std::exception& e)
        {
          ossia::logger().error("[udp_socket::receive_from]: {}", e.what());
        }
        catch(...)
        {
          ossia::logger().error("[udp_socket::receive_from]: unknown error");
        }
      }

      this->receive_from(f);
        });
  }

  Nano::Signal<void()> on_close;

  boost::asio::io_context& m_context;
  proto::endpoint m_endpoint;
  proto::endpoint m_sender;
  proto::socket m_socket;
  std::shared_ptr<detail::udp_socket_life> m_life{std::make_shared<detail::udp_socket_life>()};
  std::string m_multicast_group;
  std::string m_multicast_interface;
  alignas(16) char m_data[65535];
};

class udp_send_socket
{
  using proto = boost::asio::ip::udp;

public:
  udp_send_socket(const outbound_socket_configuration& conf, boost::asio::io_context& ctx)
      : m_context{ctx}
      , m_endpoint{boost::asio::ip::make_address(conf.host), conf.port}
      , m_socket{boost::asio::make_strand(ctx)}
      , m_broadcast{conf.broadcast}
      , m_multicast_ttl{conf.multicast_ttl}
      , m_multicast_interface{conf.multicast_interface}
      , m_multicast_loopback{conf.multicast_loopback}
  {
  }

  udp_send_socket(
      const boost::asio::ip::address& host, const uint16_t port,
      boost::asio::io_context& ctx)
      : m_context{ctx}
      , m_endpoint{host, port}
      , m_socket{boost::asio::make_strand(ctx)}
  {
  }

  ~udp_send_socket() { detail::end_udp_socket_life(m_life); }

  void connect()
  {
    m_socket.open(m_endpoint.protocol());

    m_socket.set_option(boost::asio::ip::udp::socket::reuse_address(true));

    if(m_endpoint.address().is_v6())
    {
      boost::system::error_code ec;
      m_socket.set_option(boost::asio::ip::v6_only(false), ec);
    }

    if(m_broadcast)
      m_socket.set_option(boost::asio::socket_base::broadcast(true));

    if(m_endpoint.address().is_multicast())
    {
      if(m_multicast_ttl)
        m_socket.set_option(boost::asio::ip::multicast::hops(*m_multicast_ttl));
      if(!m_multicast_interface.empty())
      {
        m_socket.set_option(boost::asio::ip::multicast::outbound_interface(
            boost::asio::ip::make_address_v4(m_multicast_interface)));
      }
      if(m_multicast_loopback)
      {
        m_socket.set_option(
            boost::asio::ip::multicast::enable_loopback(*m_multicast_loopback));
      }
    }
  }

  void close()
  {
    // The socket is looked at on the thread of its context only: a close
    // asked twice (stop, then the destructor) read it there while the first
    // one closed it
    boost::asio::post(m_context, [this, life = m_life] {
      std::lock_guard lock{life->mutex};
      if(!life->alive || !m_socket.is_open())
        return;
      boost::system::error_code ec;
      m_socket.shutdown(boost::asio::ip::udp::socket::shutdown_both, ec);
      m_socket.close(ec);
      on_close();
    });
  }

  void write(const proto::endpoint& ep, const char* data, std::size_t sz)
  {
    boost::system::error_code ec;
    m_socket.send_to(boost::asio::const_buffer(data, sz), ep, 0, ec);
  }

  void write(const char* data, std::size_t sz) { write(m_endpoint, data, sz); }

  Nano::Signal<void()> on_close;

  boost::asio::io_context& m_context;
  proto::endpoint m_endpoint;
  proto::socket m_socket;
  std::shared_ptr<detail::udp_socket_life> m_life{std::make_shared<detail::udp_socket_life>()};
  bool m_broadcast{};
  std::optional<int> m_multicast_ttl;
  std::string m_multicast_interface;
  std::optional<bool> m_multicast_loopback;
};

}
