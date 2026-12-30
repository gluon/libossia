#pragma once
#include <boost/asio/basic_socket_acceptor.hpp>
#include <boost/asio/detail/socket_option.hpp>

namespace ossia::net
{
//! To call on a TCP acceptor between its open() and its bind(): the port it
//! binds is its own, and a port in use makes bind() fail.
//!
//! On Windows SO_REUSEADDR lets two sockets listen on one port, and a client
//! reaches either: the acceptor asks for the exclusive use of the port. On the
//! other systems SO_REUSEADDR only lets a server take back the port it has
//! just left, with connections still in TIME_WAIT.
template <typename Acceptor>
void set_own_port(Acceptor& acceptor, boost::system::error_code& ec)
{
#if defined(_WIN32)
  acceptor.set_option(
      boost::asio::detail::socket_option::boolean<SOL_SOCKET, SO_EXCLUSIVEADDRUSE>{true},
      ec);
#else
  acceptor.set_option(boost::asio::socket_base::reuse_address(true), ec);
#endif
}

//! Whether bind() failed because of who holds the port: another address family
//! must not be tried then.
inline bool port_is_held(const boost::system::error_code& ec)
{
  return ec == boost::asio::error::address_in_use
         || ec == boost::asio::error::access_denied;
}
}
