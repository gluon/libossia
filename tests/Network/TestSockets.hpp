// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
// The sockets the tests open themselves, without the library, to act as a
// peer it does not know (a client, a sender, a program that holds a port), on
// macOS, Linux and Windows.
//
// A socket is kept in an int, as on POSIX. A Winsock SOCKET is a handle that
// fits in one; INVALID_SOCKET becomes -1, which the tests check.
//
// - close_socket, shutdown_socket: close and shutdown(SHUT_RDWR), or
//   closesocket and shutdown(SD_BOTH)
// - set_option: setsockopt with a value of any type
// - set_timeout: SO_RCVTIMEO or SO_SNDTIMEO in milliseconds, a timeval on
//   POSIX and a DWORD on Windows
// - set_nonblocking, last_error (errno or WSAGetLastError)
// - connects_within: whether a TCP connection is accepted within a delay
// - ipv4_interfaces: the IPv4 addresses of the machine and their interface,
//   from getifaddrs or GetAdaptersAddresses
//
// On Windows, getpid() is the alias <process.h> declares for _getpid().
#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <process.h>
#if defined(_MSC_VER)
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
#endif
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include <cerrno>
#include <cstdint>
#include <string>
#include <vector>

namespace test_sockets
{
#if defined(_WIN32)
// Winsock started before the first socket a test opens. Each file that
// includes the sockets of asio starts it too.
struct winsock_started
{
  winsock_started()
  {
    WSADATA data;
    ::WSAStartup(MAKEWORD(2, 2), &data);
  }
  ~winsock_started() { ::WSACleanup(); }
};
inline const winsock_started winsock{};

inline SOCKET native(int fd)
{
  return static_cast<SOCKET>(fd);
}
#endif

inline int close_socket(int fd)
{
#if defined(_WIN32)
  return ::closesocket(native(fd));
#else
  return ::close(fd);
#endif
}

inline int shutdown_socket(int fd)
{
#if defined(_WIN32)
  return ::shutdown(native(fd), SD_BOTH);
#else
  return ::shutdown(fd, SHUT_RDWR);
#endif
}

template <typename T>
inline int set_option(int fd, int level, int name, const T& value)
{
  return ::setsockopt(
      fd, level, name, reinterpret_cast<const char*>(&value), sizeof(value));
}

// option: SO_RCVTIMEO or SO_SNDTIMEO
inline int set_timeout(int fd, int option, int ms)
{
#if defined(_WIN32)
  const DWORD value = DWORD(ms);
#else
  const timeval value{ms / 1000, (ms % 1000) * 1000};
#endif
  return set_option(fd, SOL_SOCKET, option, value);
}

inline void set_nonblocking(int fd)
{
#if defined(_WIN32)
  u_long on = 1;
  ::ioctlsocket(native(fd), FIONBIO, &on);
#else
  ::fcntl(fd, F_SETFL, O_NONBLOCK);
#endif
}

inline int last_error()
{
#if defined(_WIN32)
  return ::WSAGetLastError();
#else
  return errno;
#endif
}

// Whether a TCP connection to ip:port is accepted within ms
inline bool connects_within(const std::string& ip, uint16_t port, int ms)
{
  int fd = int(::socket(AF_INET, SOCK_STREAM, 0));
  set_nonblocking(fd);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  ::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr);
  bool ok = ::connect(fd, (sockaddr*)&addr, sizeof(addr)) == 0;
#if defined(_WIN32)
  const bool waiting = !ok && last_error() == WSAEWOULDBLOCK;
#else
  const bool waiting = !ok && last_error() == EINPROGRESS;
#endif
  if(waiting)
  {
    fd_set w, e;
    FD_ZERO(&w);
    FD_ZERO(&e);
#if defined(_WIN32)
    // Windows tells a connection refused in the set of exceptions
    FD_SET(native(fd), &w);
    FD_SET(native(fd), &e);
#else
    FD_SET(fd, &w);
    FD_SET(fd, &e);
#endif
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    if(::select(fd + 1, nullptr, &w, &e, &tv) >= 1)
    {
      int err = 0;
      socklen_t len = sizeof(err);
      ::getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
      ok = err == 0;
    }
  }
  close_socket(fd);
  return ok;
}

struct ipv4_interface
{
  std::string name;
  std::string address;   // dotted
  uint32_t host_order{}; // the address in host order
  bool up{}, running{}, loopback{};
};

// The IPv4 addresses of the machine, in the order the system gives them
inline std::vector<ipv4_interface> ipv4_interfaces()
{
  std::vector<ipv4_interface> out;
  auto add = [&](std::string name, const sockaddr* sa, bool up, bool running, bool loopback) {
    ipv4_interface i;
    i.name = std::move(name);
    const auto& in = reinterpret_cast<const sockaddr_in*>(sa)->sin_addr;
    char text[INET_ADDRSTRLEN]{};
    ::inet_ntop(AF_INET, &in, text, sizeof(text));
    i.address = text;
    i.host_order = ntohl(in.s_addr);
    i.up = up;
    i.running = running;
    i.loopback = loopback;
    out.push_back(std::move(i));
  };
#if defined(_WIN32)
  ULONG size = 16 * 1024;
  std::vector<unsigned char> buffer;
  ULONG result = ERROR_BUFFER_OVERFLOW;
  for(int tries = 0; tries < 4 && result == ERROR_BUFFER_OVERFLOW; tries++)
  {
    buffer.resize(size);
    result = ::GetAdaptersAddresses(
        AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
        nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
  }
  if(result != NO_ERROR)
    return out;
  for(auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next)
  {
    std::string name;
    if(a->FriendlyName)
    {
      char text[256]{};
      ::WideCharToMultiByte(
          CP_UTF8, 0, a->FriendlyName, -1, text, sizeof(text) - 1, nullptr, nullptr);
      name = text;
    }
    const bool up = a->OperStatus == IfOperStatusUp;
    const bool loopback = a->IfType == IF_TYPE_SOFTWARE_LOOPBACK;
    for(auto* u = a->FirstUnicastAddress; u; u = u->Next)
      if(u->Address.lpSockaddr && u->Address.lpSockaddr->sa_family == AF_INET)
        add(name, u->Address.lpSockaddr, up, up, loopback);
  }
#else
  ifaddrs* addrs{};
  if(::getifaddrs(&addrs) != 0)
    return out;
  for(auto* a = addrs; a; a = a->ifa_next)
    if(a->ifa_addr && a->ifa_addr->sa_family == AF_INET)
      add(a->ifa_name, a->ifa_addr, a->ifa_flags & IFF_UP, a->ifa_flags & IFF_RUNNING,
          a->ifa_flags & IFF_LOOPBACK);
  ::freeifaddrs(addrs);
#endif
  return out;
}
}
