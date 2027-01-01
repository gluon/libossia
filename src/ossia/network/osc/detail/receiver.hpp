#pragma once
#include <ossia/detail/logger.hpp>
#include <ossia/detail/thread.hpp>
#include <ossia/network/osc/detail/poll_multiplexer.hpp>

#include <oscpack/ip/UdpSocket.h>
#include <oscpack/osc/OscDebug.h>
#include <oscpack/osc/OscPacketListener.h>

#include <algorithm>
#include <functional>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

namespace osc::detail
{
// How osc::receiver waits for its datagrams: with poll() on POSIX, where the
// select() of oscpack cannot watch a descriptor numbered FD_SETSIZE or more
#if defined(_WIN32)
using receive_implementation = oscpack::detail::Implementation;
#else
using receive_implementation = poll_implementation;
#endif
}

namespace oscpack
{

namespace detail
{

template <typename Impl_T>
struct ClearListener : public oscpack::TimerListener
{
  ClearListener(UdpSocket<Impl_T>& s)
      : socket{s}
  {
  }
  UdpSocket<Impl_T>& socket;

  void TimerExpired() override { socket.AsynchronousBreak(); }
};

template <typename Impl_T>
class ReceiveSocket : public UdpSocket<Impl_T>
{
  SocketReceiveMultiplexer<Impl_T> mux_;
  PacketListener* listener_;

public:
  ReceiveSocket(const IpEndpointName& localEndpoint, PacketListener* listener)
      : listener_(listener)
  {
    this->Bind(localEndpoint);
    mux_.AttachSocketListener(&this->impl_, listener_);
  }

  ~ReceiveSocket() { mux_.DetachSocketListener(&this->impl_, listener_); }

  // see SocketReceiveMultiplexer above for the behaviour of these methods...
  void Run() { mux_.Run(); }
  void Break()
  {
    ClearListener<Impl_T> l{*this};
    mux_.AttachPeriodicTimerListener(0, &l);
    mux_.Break();
  }
  void AsynchronousBreak()
  {
    ClearListener<Impl_T> l{*this};
    mux_.AttachPeriodicTimerListener(0, &l);
    mux_.AsynchronousBreak();
  }
};
}
// The listening socket, and the port it is bound to: the one the system chose
// when it was asked for port 0
class ReceiveSocket final
    : public detail::UdpListeningReceiveSocket<::osc::detail::receive_implementation>
{
public:
  using detail::UdpListeningReceiveSocket<
      ::osc::detail::receive_implementation>::UdpListeningReceiveSocket;

  int BoundPort()
  {
    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
#if defined(_WIN32)
    int len = sizeof(addr);
#else
    socklen_t len = sizeof(addr);
#endif
    if(::getsockname(this->impl_.Socket(), (struct sockaddr*)&addr, &len) != 0)
      return 0;
    return ntohs(addr.sin_port);
  }
};
}
namespace osc
{

template <typename MessageHandler>
/**
 * @brief The listener class
 *
 * Listens to OSC messages and handles them.
 */
class listener final : public oscpack::OscPacketListener
{
public:
  listener(MessageHandler msg)
      : m_messageHandler{msg}
  {
  }

  void ProcessMessage(
      const oscpack::ReceivedMessage& m, const oscpack::IpEndpointName& ip) override
  {
    try
    {
      m_messageHandler(m, ip);
    }
    catch(std::exception& e)
    {
      std::stringstream s;
      oscpack::debug(s, m);

      ossia::logger().error(
          "osc::listener::ProcessMessage error: '{}': {}", s.str(), e.what());
    }
    catch(...)
    {
      std::stringstream s;
      oscpack::debug(s, m);
      ossia::logger().error("osc::listener::ProcessMessage error: '{}'", s.str());
    }
  }

  void ProcessPacket(
      const char* data, int size, const oscpack::IpEndpointName& remoteEndpoint) override
  {
    try
    {
      oscpack::ReceivedPacket p(data, size);
      if(p.IsBundle())
      {
        // A handler that wants to know when a bundle begins and ends gives
        // what lives in between
        if constexpr(requires { m_messageHandler.bundle(); })
        {
          [[maybe_unused]] const auto bundle = m_messageHandler.bundle();
          this->ProcessBundle(oscpack::ReceivedBundle(p), remoteEndpoint);
        }
        else
        {
          this->ProcessBundle(oscpack::ReceivedBundle(p), remoteEndpoint);
        }
      }
      else
        this->ProcessMessage(oscpack::ReceivedMessage(p), remoteEndpoint);
    }
    catch(std::exception& e)
    {
      ossia::logger().error("osc::listener::ProcessPacket error: {}", e.what());
    }
    catch(...)
    {
      ossia::logger().error("osc::listener::ProcessPacket error");
    }
  }

private:
  MessageHandler m_messageHandler;
};

/**
 * @brief The receiver class
 *
 * A OSC server.
 * Note : if a port cannot be opened, it will be incremented.
 *
 * Port 0 asks the system for a free port: port() gives the one bound.
 * An address given listens on that address alone, all of them otherwise.
 * send_to() sends from the listening socket, so that who receives sees a
 * single port for both directions.
 */
class receiver
{
public:
  template <typename Handler>
  receiver(unsigned int port, Handler msg)
      : m_impl{std::make_unique<listener<Handler>>(msg)}
  {
    setPort(port);
  }

  //! Listens on `address` alone (a dotted IPv4 address or a host name); on
  //! every address when it is empty. Throws if nothing can be bound there.
  template <typename Handler>
  receiver(const std::string& address, unsigned int port, Handler msg)
      : m_impl{std::make_unique<listener<Handler>>(msg)}
  {
    if(!address.empty())
    {
      // A name that does not resolve gives 0, which would be every address
      m_address = oscpack::IpEndpointName(address.c_str(), 0).address;
      if(m_address == 0 && address != "0.0.0.0")
        throw std::runtime_error("osc::receiver: cannot listen on " + address);
      if(m_address == 0)
        m_address = oscpack::IpEndpointName::ANY_ADDRESS;
      try
      {
        // A port that is taken is skipped; an address this machine does not
        // have never binds, whatever the port
        oscpack::UdpReceiveSocket probe{oscpack::IpEndpointName(m_address, 0)};
      }
      catch(std::runtime_error&)
      {
        throw std::runtime_error("osc::receiver: cannot listen on " + address);
      }
    }
    setPort(port);
  }

  receiver() = default;
  receiver(receiver&& other) noexcept
  {
    other.stop();
    m_impl = std::move(other.m_impl);
    m_socket = std::move(other.m_socket);
    m_address = other.m_address;
    setPort(other.m_port);
  }

  receiver& operator=(receiver&& other) noexcept
  {
    stop();

    m_impl = std::move(other.m_impl);
    m_socket = std::move(other.m_socket);
    m_address = other.m_address;

    setPort(other.m_port);

    return *this;
  }

  ~receiver() { stop(); }

  void run()
  {
    if(m_runThread.joinable())
      stop();

    m_done = false;
    m_runThread = std::thread([this] {
      ossia::set_thread_name("ossia osc");
      run_impl();
      m_done = true;
    });
    while(!m_running)
      std::this_thread::sleep_for(std::chrono::microseconds(1));
  }

  //! Failures in a row of the receive loop after which its thread gives up
  static constexpr int max_failures = 8;

  // A receive loop that throws is started again after a wait that doubles,
  // from 10 ms to 1 s, and given up after max_failures in a row. A failure
  // that lasts (a descriptor the loop cannot watch, one closed under it)
  // would otherwise start it again at once, without end, on a full core, and
  // a break asked meanwhile would be lost each time the loop starts again.
  void run_impl()
  {
    using namespace std::chrono;
    m_running = true;
    int failures = 0;
    auto wait = milliseconds(10);
    while(m_running)
    {
      std::string error;
      try
      {
        m_socket->Run();
        return;
      }
      catch(std::exception& e)
      {
        error = e.what();
      }
      catch(...)
      {
        error = "unknown error";
      }
      while(!error.empty() && (error.back() == '\n' || error.back() == ' '))
        error.pop_back();

      if(++failures >= max_failures)
      {
        ossia::logger().error(
            "osc::receiver: port {}: the receive loop failed {} times in a row "
            "({}): given up, nothing is received on this port any more",
            m_port, failures, error);
        return;
      }
      ossia::logger().error(
          "osc::receiver: port {}: the receive loop failed ({}), again in {} ms",
          m_port, error, wait.count());

      // stop() may come during the wait
      const auto end = steady_clock::now() + wait;
      while(m_running && steady_clock::now() < end)
        std::this_thread::sleep_for(milliseconds(1));
      wait = std::min(wait * 2, milliseconds(1000));
    }
  }

  void stop()
  {
    m_running = false;
    if(m_socket)
    {
      if(m_runThread.joinable())
      {
        try
        {
          // To where the socket listens
          const bool any = m_address == oscpack::IpEndpointName::ANY_ADDRESS;
          oscpack::UdpTransmitSocket send_socket(
              any ? oscpack::IpEndpointName("127.0.0.1", port())
                  : oscpack::IpEndpointName(m_address, port()));
          send_socket.Send("__stop_", 8);
        }
        catch(...)
        {
          // The break below stops the thread without it
        }

        // The thread is always joined before its socket goes: left running,
        // it would read a socket that is destroyed. A break that comes before
        // the thread entered its loop is forgotten by it, so it is asked again
        // until the thread is out.
        while(!m_done)
        {
          m_socket->AsynchronousBreak();
          for(int i = 0; i < 50 && !m_done; i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        m_runThread.join();
      }

      std::lock_guard lock{m_sendMutex};
      m_socket.reset();
    }
    else
    {
      if(m_runThread.joinable())
      {
        // Error somewhere: the thread is joinable, but there's no socket...
        m_runThread.detach();
      }
    }
  }

  //! The port the socket is bound to
  unsigned int port() const { return m_port; }

  unsigned int setPort(unsigned int port)
  {
    m_port = port;

    bool ok = false;
    while(!ok)
    {
      try
      {
        auto socket = std::make_unique<oscpack::ReceiveSocket>(
            oscpack::IpEndpointName(m_address, m_port), m_impl.get());
        // Port 0: the port the system chose
        if(const int bound = socket->BoundPort(); bound > 0)
          m_port = bound;
        std::lock_guard lock{m_sendMutex};
        m_socket = std::move(socket);
        ok = true;
      }
      catch(std::runtime_error&)
      {
        m_port++;
      }
    }

    return m_port;
  }

  //! Sends a datagram from the listening socket. From any thread; false when
  //! the socket is closed.
  bool send_to(const oscpack::IpEndpointName& to, const char* data, std::size_t size)
  {
    std::lock_guard lock{m_sendMutex};
    if(!m_socket)
      return false;
    m_socket->SendTo(to, data, size);
    return true;
  }

private:
  unsigned int m_port = 0;
  unsigned long m_address = oscpack::IpEndpointName::ANY_ADDRESS;
  std::unique_ptr<oscpack::OscPacketListener> m_impl;
  std::unique_ptr<oscpack::ReceiveSocket> m_socket;
  // Sending and closing the socket exclude each other
  std::mutex m_sendMutex;

  std::thread m_runThread;
  std::atomic_bool m_running = false;
  std::atomic_bool m_done = true;
};
}
