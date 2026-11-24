#pragma once
#if !defined(_WIN32)
#include <oscpack/ip/UdpSocket.h>

#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace osc
{
namespace detail
{
/**
 * @brief oscpack's POSIX receive multiplexer, waiting with poll()
 *
 * oscpack's SocketReceiveMultiplexerImplementation waits with select() and an
 * fd_set, which cannot hold a descriptor numbered FD_SETSIZE (1024) or more,
 * as a process with many devices open gets: on macOS FD_SET ignores it and
 * select() fails with EINVAL, so Run() throws at once each time and nothing
 * is received; with glibc FD_SET writes past the fd_set. poll() has no such
 * limit. Everything else is as in oscpack (bf3d46b).
 */
template <typename UdpSocket_T>
class poll_receive_multiplexer
{
  using timer_t = oscpack::posix::AttachedTimerListener;

  std::vector<std::pair<oscpack::PacketListener*, UdpSocket_T*>> socketListeners_;
  std::vector<timer_t> timerListeners_;

  std::atomic_bool break_;
  int breakPipe_[2]; // [0] is the reader descriptor and [1] the writer

  static double GetCurrentTimeMs()
  {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch())
        .count();
  }

public:
  poll_receive_multiplexer()
  {
    if(pipe(breakPipe_) != 0)
      throw std::runtime_error("creation of asynchronous break pipes failed\n");
  }

  ~poll_receive_multiplexer()
  {
    close(breakPipe_[0]);
    close(breakPipe_[1]);
  }

  poll_receive_multiplexer(const poll_receive_multiplexer&) = delete;
  poll_receive_multiplexer& operator=(const poll_receive_multiplexer&) = delete;

  void AttachSocketListener(UdpSocket_T* socket, oscpack::PacketListener* listener)
  {
    assert(
        std::find(
            socketListeners_.begin(), socketListeners_.end(),
            std::make_pair(listener, socket))
        == socketListeners_.end());
    socketListeners_.push_back(std::make_pair(listener, socket));
  }

  void DetachSocketListener(UdpSocket_T* socket, oscpack::PacketListener* listener)
  {
    auto i = std::find(
        socketListeners_.begin(), socketListeners_.end(),
        std::make_pair(listener, socket));
    assert(i != socketListeners_.end());
    socketListeners_.erase(i);
  }

  void AttachPeriodicTimerListener(
      int periodMilliseconds, oscpack::TimerListener* listener)
  {
    timerListeners_.push_back(timer_t(periodMilliseconds, periodMilliseconds, listener));
  }

  void AttachPeriodicTimerListener(
      int initialDelayMilliseconds, int periodMilliseconds,
      oscpack::TimerListener* listener)
  {
    timerListeners_.push_back(
        timer_t(initialDelayMilliseconds, periodMilliseconds, listener));
  }

  void DetachPeriodicTimerListener(oscpack::TimerListener* listener)
  {
    auto i = std::find_if(
        timerListeners_.begin(), timerListeners_.end(),
        [listener](const timer_t& t) { return t.listener == listener; });
    assert(i != timerListeners_.end());
    timerListeners_.erase(i);
  }

  void Run()
  {
    break_ = false;

    // fds[0] is the break pipe, so that AsynchronousBreak() can wake poll()
    // from another thread; fds[k + 1] is the socket of socketListeners_[k]
    std::vector<pollfd> fds;
    fds.reserve(1 + socketListeners_.size());
    fds.push_back(pollfd{breakPipe_[0], POLLIN, 0});
    for(auto& sl : socketListeners_)
      fds.push_back(pollfd{sl.second->Socket(), POLLIN, 0});

    double currentTimeMs = GetCurrentTimeMs();
    std::vector<std::pair<double, timer_t>> timerQueue;
    for(auto& t : timerListeners_)
      timerQueue.push_back(std::make_pair(currentTimeMs + t.initialDelayMs, t));
    std::sort(
        timerQueue.begin(), timerQueue.end(), oscpack::posix::CompareScheduledTimerCalls);

    constexpr int MAX_BUFFER_SIZE = 4098;
    std::vector<char> buffer(MAX_BUFFER_SIZE);
    char* data = buffer.data();
    oscpack::IpEndpointName remoteEndpoint;

    while(!break_)
    {
      // -1: no timer, wait until something comes
      int timeoutMs = -1;
      if(!timerQueue.empty())
      {
        const double ms = timerQueue.front().first - GetCurrentTimeMs();
        timeoutMs = ms < 0 ? 0 : (int)ms;
      }

      for(auto& p : fds)
        p.revents = 0;
      if(poll(fds.data(), (nfds_t)fds.size(), timeoutMs) < 0)
      {
        if(break_)
          break;
        else if(errno == EINTR || errno == EAGAIN)
          continue;
        else
          throw std::runtime_error(
              std::string("poll failed: ") + std::strerror(errno) + "\n");
      }

      // A descriptor that is not open, as select() fails with EBADF: poll()
      // would otherwise return at once, without end
      for(auto& p : fds)
        if(p.revents & POLLNVAL)
          throw std::runtime_error(
              "poll failed: descriptor " + std::to_string(p.fd) + " is not open\n");

      if(fds[0].revents & POLLIN)
      {
        // clear pending data from the asynchronous break pipe
        char c;
        (void)!read(breakPipe_[0], &c, 1);
      }

      if(break_)
        break;

      for(std::size_t k = 0; k < socketListeners_.size(); k++)
      {
        if(!(fds[k + 1].revents & (POLLIN | POLLERR | POLLHUP)))
          continue;

        auto& sl = socketListeners_[k];
        std::size_t size = sl.second->ReceiveFrom(remoteEndpoint, data, MAX_BUFFER_SIZE);

        if(size == 8 && std::strcmp(data, "__stop_") == 0)
        {
          break_ = true;
          break;
        }

        if(size > 0)
        {
          sl.first->ProcessPacket(data, (int)size, remoteEndpoint);
          if(break_)
            break;
        }
      }

      // execute any expired timers
      currentTimeMs = GetCurrentTimeMs();
      bool resort = false;
      for(auto i = timerQueue.begin();
          i != timerQueue.end() && i->first <= currentTimeMs; ++i)
      {
        i->second.listener->TimerExpired();
        if(break_)
          break;

        i->first += i->second.periodMs;
        resort = true;
      }
      if(resort)
        std::sort(
            timerQueue.begin(), timerQueue.end(),
            oscpack::posix::CompareScheduledTimerCalls);
    }
  }

  void Break() { break_ = true; }

  void AsynchronousBreak()
  {
    break_ = true;

    // Send a termination message to the asynchronous break pipe, so poll()
    // returns
    (void)!write(breakPipe_[1], "!", 1);
  }
};

//! oscpack's POSIX sockets, received through poll_receive_multiplexer
struct poll_implementation
{
  using udp_socket_t = oscpack::posix::UdpSocketImplementation;
  using socket_multiplexer_t = poll_receive_multiplexer<udp_socket_t>;
};
}
}
#endif
