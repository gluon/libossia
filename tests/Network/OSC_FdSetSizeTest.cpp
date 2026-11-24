// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The OSC receiver (osc::receiver, the "ossia osc" thread) of an OSC device
// and of an OSCQuery client (oscquery_mirror_protocol), in a process that
// has more than FD_SETSIZE (1024) descriptors open, as Max with many devices.
//
// A: with select() and an fd_set, a descriptor numbered FD_SETSIZE or more
// cannot be watched: on macOS FD_SET ignores it and select() fails with
// EINVAL, so the receive loop throws; with glibc FD_SET writes past the
// fd_set. Nothing is received.
// B: run_impl started a loop that throws again at once, without end: the
// thread spins on a core, and a break asked meanwhile is lost each time the
// loop starts again, so stop() may never return (it did not, in the
// receiver of prism.14).
#include "ReproCommon.hpp"

#include <ossia/detail/logger.hpp>
#include <ossia/network/osc/detail/receiver.hpp>
#include <ossia/network/osc/osc.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include "include_catch.hpp"

#include <sys/resource.h>
#include <sys/select.h>
#include <sys/time.h>

#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <sstream>
#include <string_view>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace
{
using clk = std::chrono::steady_clock;

// A receiver that does not stop would hang the suite: the test fails instead
struct watchdog
{
  std::atomic_bool done{false};
  std::thread thread;
  explicit watchdog(int seconds)
      : thread{[this, seconds] {
          const auto end = clk::now() + std::chrono::seconds(seconds);
          while(!done && clk::now() < end)
            std::this_thread::sleep_for(20ms);
          if(!done)
          {
            std::fprintf(
                stderr,
                "OSC_FdSetSizeTest: still running after %d s, a receiver that does "
                "not stop: FAIL\n",
                seconds);
            std::fflush(stderr);
            std::_Exit(3);
          }
        }}
  {
  }
  ~watchdog()
  {
    done = true;
    thread.join();
  }
};

// Descriptors held open so that the next ones are numbered from `first`
struct fd_filler
{
  std::vector<int> fds;
  bool fill_up_to(int first)
  {
    struct rlimit rl;
    if(::getrlimit(RLIMIT_NOFILE, &rl) != 0)
      return false;
    const rlim_t want = first + 512;
    if(rl.rlim_cur < want)
    {
      if(rl.rlim_max != RLIM_INFINITY && rl.rlim_max < want)
        return false;
      rl.rlim_cur = want;
      if(::setrlimit(RLIMIT_NOFILE, &rl) != 0)
        return false;
    }
    for(;;)
    {
      const int fd = ::open("/dev/null", O_RDONLY);
      if(fd < 0)
        return false;
      if(fd >= first)
      {
        ::close(fd);
        return true;
      }
      fds.push_back(fd);
    }
  }
  ~fd_filler()
  {
    for(int fd : fds)
      ::close(fd);
  }
};

#define FILL_PAST_FD_SETSIZE(filler)                                           \
  fd_filler filler;                                                            \
  if(!filler.fill_up_to(FD_SETSIZE + 8))                                       \
  {                                                                            \
    WARN("cannot open descriptors up to FD_SETSIZE here: not run");            \
    return;                                                                    \
  }                                                                            \
  REQUIRE(next_fd() >= FD_SETSIZE)

// The lowest descriptor free: a socket opened now gets this one
int next_fd()
{
  const int fd = ::open("/dev/null", O_RDONLY);
  ::close(fd);
  return fd;
}

double cpu_seconds()
{
  struct rusage ru;
  ::getrusage(RUSAGE_SELF, &ru);
  return ru.ru_utime.tv_sec + ru.ru_utime.tv_usec * 1e-6 + ru.ru_stime.tv_sec
         + ru.ru_stime.tv_usec * 1e-6;
}

// The CPU this process uses in one second where nothing is sent: a receive
// thread that waits uses none, one that spins uses a whole second
double idle_cpu()
{
  const double c0 = cpu_seconds();
  std::this_thread::sleep_for(1s);
  return cpu_seconds() - c0;
}

template <typename F>
double seconds_of(F&& f)
{
  const auto t0 = clk::now();
  f();
  return std::chrono::duration<double>(clk::now() - t0).count();
}

void send_udp(uint16_t port, const std::string& datagram, int count)
{
  oscpack::UdpTransmitSocket tx{oscpack::IpEndpointName("127.0.0.1", port)};
  for(int i = 0; i < count; i++)
  {
    tx.Send(datagram.data(), datagram.size());
    std::this_thread::sleep_for(5ms);
  }
}

// What ossia::logger() writes, for the time of a test
struct log_capture
{
  std::ostringstream out;
  std::mutex mutex;
  std::shared_ptr<spdlog::sinks::ostream_sink_mt> sink
      = std::make_shared<spdlog::sinks::ostream_sink_mt>(out);
  log_capture() { ossia::logger().sinks().push_back(sink); }
  ~log_capture()
  {
    auto& s = ossia::logger().sinks();
    s.erase(std::remove(s.begin(), s.end(), sink), s.end());
  }
  std::string text()
  {
    ossia::logger().flush();
    return out.str();
  }
};

struct outcome
{
  int received{};
  double idle_cpu{};
  double stop_s{};
};

// A receiver on port 0, 20 messages sent to it, one second with nothing sent,
// then stop()
outcome run_receiver()
{
  std::atomic_int received{0};
  outcome out;
  auto r = std::make_unique<osc::receiver>(
      "127.0.0.1", 0,
      [&](const oscpack::ReceivedMessage& m, const oscpack::IpEndpointName&) {
    if(std::string_view{m.AddressPattern()} == "/fdset")
      received++;
  });
  r->run();

  send_udp(r->port(), repro::osc_float("/fdset", 1.f), 20);
  for(auto end = clk::now() + 2s; received < 20 && clk::now() < end;)
    std::this_thread::sleep_for(5ms);
  out.received = received;
  out.idle_cpu = idle_cpu();
  out.stop_s = seconds_of([&] { r->stop(); });
  r.reset();
  return out;
}

float as_float(const ossia::value& v)
{
  return ossia::convert<float>(v);
}
}

TEST_CASE("OSC receiver: descriptors below FD_SETSIZE (control)", "[fdsetsize]")
{
  watchdog w{60};
  REQUIRE(next_fd() < FD_SETSIZE - 16);

  const auto o = run_receiver();
  INFO(
      "received " << o.received << ", idle CPU " << o.idle_cpu << " s, stop "
                  << o.stop_s << " s");
  CHECK(o.received == 20);
  CHECK(o.idle_cpu < 0.25);
  CHECK(o.stop_s < 2.);
}

// A
TEST_CASE("OSC receiver: descriptors past FD_SETSIZE", "[fdsetsize]")
{
  watchdog w{60};
  FILL_PAST_FD_SETSIZE(filler);

  const auto o = run_receiver();
  INFO(
      "FD_SETSIZE " << FD_SETSIZE << ", " << filler.fds.size()
                    << " descriptors held; received " << o.received << ", idle CPU "
                    << o.idle_cpu << " s, stop " << o.stop_s << " s");
  CHECK(o.received == 20);
  CHECK(o.idle_cpu < 0.25);
  CHECK(o.stop_s < 2.);
}

// A, through an OSC device (ossia::net::osc_protocol, the OSC of ossia.device
// and ossia.client in Max, and of the C API)
TEST_CASE("OSC device: descriptors past FD_SETSIZE", "[fdsetsize]")
{
  watchdog w{60};
  FILL_PAST_FD_SETSIZE(filler);

  const uint16_t local = repro::free_port(false);
  const uint16_t remote = repro::free_port(false);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  auto dev = std::make_unique<ossia::net::generic_device>(
      std::make_unique<ossia::net::osc_protocol>("127.0.0.1", remote, local),
      "fdset_osc");
#pragma clang diagnostic pop
  auto* p = repro::add_float(dev->get_root_node(), "/f", 0.f);

  send_udp(local, repro::osc_float("/f", 0.5f), 5);
  for(auto end = clk::now() + 2s; as_float(p->value()) != 0.5f && clk::now() < end;)
    std::this_thread::sleep_for(5ms);
  const float got = as_float(p->value());
  const double cpu = idle_cpu();
  const double stop_s = seconds_of([&] { dev.reset(); });

  INFO(
      "OSC device on port " << local << ": /f at " << got << ", idle CPU " << cpu
                            << " s, destroyed in " << stop_s << " s");
  CHECK(got == 0.5f);
  CHECK(cpu < 0.25);
  CHECK(stop_s < 2.);
}

// A, through an OSCQuery client: the value it listens to comes over its UDP
// socket. The server is an asio one on the loopback, which is not announced
TEST_CASE("OSCQuery mirror: descriptors past FD_SETSIZE", "[fdsetsize]")
{
  watchdog w{60};
  FILL_PAST_FD_SETSIZE(filler);

  repro::asio_server s{"fdset_server"};
  auto* sp = repro::add_float(s.root(), "/f", 0.f);
  s.start();

  auto proto = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
      "ws://127.0.0.1:" + std::to_string(s.ws), 0);
  auto* mirror = proto.get();
  auto client
      = std::make_unique<ossia::net::generic_device>(std::move(proto), "fdset_client");
  REQUIRE(mirror->update(client->get_root_node()));
  for(int t = 0; t < 3000 && !mirror->get_host_info().osc_port; t += 10)
    std::this_thread::sleep_for(10ms);
  auto* node = ossia::net::find_node(client->get_root_node(), "/f");
  REQUIRE(node);
  auto* p = node->get_parameter();
  REQUIRE(p);
  std::atomic<float> last{-1.f};
  p->add_callback([&](const ossia::value& v) { last = as_float(v); });
  std::this_thread::sleep_for(500ms);

  sp->push_value(0.25f);
  for(auto end = clk::now() + 2s; last != 0.25f && clk::now() < end;)
    std::this_thread::sleep_for(5ms);
  const float got = last;
  const double cpu = idle_cpu();
  const double stop_s = seconds_of([&] { client.reset(); });

  INFO(
      "mirror of ws " << s.ws << ": /f listened at " << got << ", idle CPU " << cpu
                      << " s, destroyed in " << stop_s << " s");
  CHECK(got == 0.25f);
  CHECK(cpu < 0.25);
  CHECK(stop_s < 2.);
}

// B: a receive loop that keeps failing. Its socket is closed before it
// starts, which makes the wait fail at once each time (select: EBADF; poll:
// POLLNVAL). The thread must wait between tries, give up after a few, say so,
// and stop.
TEST_CASE("OSC receiver: a receive loop that keeps failing gives up", "[fdsetsize]")
{
  watchdog w{60};
  log_capture log;

  // The socket of the receiver gets the lowest descriptor free
  const int fd = next_fd();
  auto r = std::make_unique<osc::receiver>(
      "127.0.0.1", 0, [](const oscpack::ReceivedMessage&, const oscpack::IpEndpointName&) {
  });
  sockaddr_in addr{};
  socklen_t len = sizeof(addr);
  REQUIRE(::getsockname(fd, (sockaddr*)&addr, &len) == 0);
  REQUIRE(ntohs(addr.sin_port) == r->port());

  // Closed before the loop starts: a wait already under way on macOS is not
  // woken by poll() when its descriptor is closed (it is by select())
  const double c0 = cpu_seconds();
  ::close(fd);
  const auto t0 = clk::now();
  r->run();
  // The waits between tries add up to 1.27 s: the thread gives up after them
  double gave_up = -1.;
  while(clk::now() < t0 + 2500ms)
  {
    if(log.text().find("given up") != std::string::npos)
    {
      gave_up = std::chrono::duration<double>(clk::now() - t0).count();
      break;
    }
    std::this_thread::sleep_for(10ms);
  }
  std::this_thread::sleep_until(t0 + 2500ms);
  const double failing_cpu = cpu_seconds() - c0;
  const double cpu = idle_cpu();

  // The receiver closes its descriptor when it goes: give it one it owns
  const int devnull = ::open("/dev/null", O_RDONLY);
  REQUIRE(::dup2(devnull, fd) == fd);
  ::close(devnull);
  const double stop_s = seconds_of([&] { r->stop(); });
  r.reset();

  const std::string text = log.text();
  INFO(
      "socket " << fd << " closed: given up after " << gave_up << " s, CPU "
                << failing_cpu << " s in 2.5 s, then " << cpu << " s in 1 s; stop "
                << stop_s << " s; log:\n"
                << text);
  CHECK(failing_cpu < 0.5);
  CHECK(cpu < 0.25);
  CHECK(stop_s < 2.);
  CHECK(text.find("given up") != std::string::npos);
  CHECK(gave_up >= 1.);
  CHECK(gave_up < 2.5);
}
