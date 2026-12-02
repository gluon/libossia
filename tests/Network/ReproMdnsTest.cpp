// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// mDNS announcements of an OSCQuery server and of a Minuit device. These two
// tests need OSSIA_DNSSD=ON and announce on the local network for a few
// seconds; they listen on UDP 5353 next to the system's responder.
#include "ReproCommon.hpp"

#include <ossia/network/minuit/minuit.hpp>

#include "client_mirror.hpp"
#include "include_catch.hpp"

#include <functional>

#include <servus/servus.h>

#include <ifaddrs.h>
#include <net/if.h>

#include <optional>

#if defined(__APPLE__)
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

using namespace repro;

namespace
{
// A passive mDNS listener: joins 224.0.0.251:5353 on every IPv4 interface and
// records, with their time, the PTR records that name a service instance.
// TTL 0 is a goodbye.
struct mdns_watch
{
  struct record
  {
    std::chrono::steady_clock::time_point t;
    uint32_t ttl;
  };

  explicit mdns_watch(std::string instance)
      : instance{std::move(instance)}
  {
    fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(5353);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    ok = ::bind(fd, (sockaddr*)&addr, sizeof(addr)) == 0;
    ifaddrs* ifs = nullptr;
    if(ok && ::getifaddrs(&ifs) == 0)
    {
      for(auto* i = ifs; i; i = i->ifa_next)
      {
        if(!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK))
          continue;
        ip_mreq m{};
        m.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
        m.imr_interface = ((sockaddr_in*)i->ifa_addr)->sin_addr;
        ::setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof(m));
      }
      ::freeifaddrs(ifs);
    }
    timeval tv{0, 100000};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    thread = std::thread([this] { run(); });
  }
  ~mdns_watch()
  {
    done = true;
    thread.join();
    ::close(fd);
  }

  std::optional<std::chrono::steady_clock::time_point>
  first(bool goodbye, std::chrono::steady_clock::time_point since)
  {
    std::lock_guard lock{mutex};
    for(auto& r : records)
      if(r.t >= since && (r.ttl == 0) == goodbye)
        return r.t;
    return std::nullopt;
  }

  std::string instance;
  int fd{-1};
  bool ok{};
  std::atomic_bool done{false};
  std::mutex mutex;
  std::vector<record> records;
  std::thread thread;

private:
  static bool name_at(const unsigned char* d, std::size_t n, std::size_t& off, std::string& out)
  {
    std::size_t pos = off;
    bool jumped = false;
    for(int guard = 0; guard < 64 && pos < n; guard++)
    {
      const unsigned len = d[pos];
      if((len & 0xC0) == 0xC0)
      {
        if(pos + 1 >= n)
          return false;
        if(!jumped)
          off = pos + 2;
        pos = ((len & 0x3F) << 8) | d[pos + 1];
        jumped = true;
        continue;
      }
      if(len == 0)
      {
        if(!jumped)
          off = pos + 1;
        return true;
      }
      if(pos + 1 + len > n)
        return false;
      out.append((const char*)d + pos + 1, len);
      out += '.';
      pos += 1 + len;
    }
    return false;
  }

  void parse(const unsigned char* d, std::size_t n)
  {
    if(n < 12 || !(d[2] & 0x80)) // responses only
      return;
    const unsigned qd = (d[4] << 8) | d[5];
    const unsigned rr = ((d[6] << 8) | d[7]) + ((d[8] << 8) | d[9]) + ((d[10] << 8) | d[11]);
    std::size_t off = 12;
    for(unsigned i = 0; i < qd; i++)
    {
      std::string q;
      if(!name_at(d, n, off, q) || off + 4 > n)
        return;
      off += 4;
    }
    const auto now = std::chrono::steady_clock::now();
    for(unsigned i = 0; i < rr; i++)
    {
      std::string name;
      if(!name_at(d, n, off, name) || off + 10 > n)
        return;
      const unsigned type = (d[off] << 8) | d[off + 1];
      const uint32_t ttl
          = (uint32_t(d[off + 4]) << 24) | (d[off + 5] << 16) | (d[off + 6] << 8) | d[off + 7];
      const unsigned len = (d[off + 8] << 8) | d[off + 9];
      off += 10;
      if(off + len > n)
        return;
      if(type == 12)
      {
        std::size_t p = off;
        std::string target;
        if(name_at(d, n, p, target) && target.rfind(instance + ".", 0) == 0)
        {
          std::lock_guard lock{mutex};
          records.push_back({now, ttl});
        }
      }
      off += len;
    }
  }

  void run()
  {
    unsigned char buf[9000];
    while(!done)
    {
      const auto n = ::recv(fd, buf, sizeof(buf), 0);
      if(n > 0)
        parse(buf, static_cast<std::size_t>(n));
    }
  }
};
}

// stop() alone, the server still alive, withdraws the announcement (goodbye,
// TTL 0) within 2 s, as ossia-max's "stop" keeps the device.
TEST_CASE("mDNS: a stopped server withdraws its announcement", "[mdns-withdraw]")
{
  const std::string name = "repro_withdraw_" + std::to_string(getpid());
  mdns_watch watch{name};
  REQUIRE(watch.ok);
  auto ctx = ossia::net::create_network_context();
  ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), name};
  add_float(dev.get_root_node(), "/foo/bar", 0.f);
  auto& multiplex = static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol());
  auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
      ctx, free_port(false), free_port(true), false);
  auto* exposed = server.get();
  const auto announced_from = std::chrono::steady_clock::now();
  multiplex.expose_to(std::move(server));
  std::thread net([&] { ctx->run(); });

  bool announced = false;
  for(int i = 0; i < 100 && !announced; i++)
  {
    announced = watch.first(false, announced_from).has_value();
    std::this_thread::sleep_for(50ms);
  }
  REQUIRE(announced);

  const auto t0 = std::chrono::steady_clock::now();
  exposed->stop();
  std::optional<std::chrono::steady_clock::time_point> goodbye;
  for(int i = 0; i < 40 && !goodbye; i++)
  {
    goodbye = watch.first(true, t0);
    std::this_thread::sleep_for(50ms);
  }
  std::printf("mdns-withdraw: goodbye %s after stop()\n",
              goodbye ? (std::to_string(int(std::chrono::duration<double, std::milli>(*goodbye - t0).count())) + " ms").c_str()
                      : "not seen within 2 s");
  multiplex.stop_expose_to(*exposed);
  ossia::net::stop_network_context(*ctx);
  net.join();
  CHECK(goodbye);
}

// A server announced on two interfaces and withdrawn from one of them (a VM
// stopped, the Wi-Fi off, the cable kept) is still there. The system's
// browser reports an instance once per interface, and its withdrawal too:
// given here as Servus gives them to the directory of ossia-max, without a
// gesture on the network.
TEST_CASE("mDNS: a server withdrawn from one of its interfaces is kept", "[mdns-one-interface]")
{
  const std::string name = "repro_one_if_" + std::to_string(getpid());
  auto ctx = ossia::net::create_network_context();
  ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), name};
  add_float(dev.get_root_node(), "/foo/bar", 0.f);
  auto& multiplex = static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol());
  const auto ws = free_port(true);
  // On 127.0.0.1: not announced, the test gives the announcements
  auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
      ctx, free_port(false), ws, false, "127.0.0.1");
  auto* exposed = server.get();
  multiplex.expose_to(std::move(server));
  std::thread net([&] { ctx->run(); });

  std::vector<std::string> removed;
  {
    ossia::max_binding::oscquery_directory dir;
    // What a browse of the system would say: announced while on one
    // interface at least
    auto announced = std::make_shared<std::atomic_bool>(true);
    dir.set_presence_check([announced](const std::string&) { return announced->load(); });
    auto was_removed
        = [&] { return std::find(removed.begin(), removed.end(), name) != removed.end(); };
    // Polled every 100 ms as the browse clock of ossia-max polls it, the
    // name asked for as ossia.client asks for it
    auto poll_until = [&](int ms, const std::function<bool()>& done) {
      for(int t = 0; t <= ms; t += 100)
      {
        dir.request(name);
        auto ch = dir.poll();
        removed.insert(removed.end(), ch.removed.begin(), ch.removed.end());
        if(done())
          return true;
        std::this_thread::sleep_for(100ms);
      }
      return false;
    };

    // Seen on two interfaces
    dir.inject(true, name, "127.0.0.1", std::to_string(ws));
    dir.inject(true, name, "127.0.0.1", std::to_string(ws));
    REQUIRE(poll_until(10000, [&] { return dir.find(name) != nullptr; }));

    // Withdrawn from one
    dir.inject(false, name);
    poll_until(1000, [] { return false; });
    const bool kept = dir.find(name) != nullptr && !was_removed();

    // Withdrawn from the other
    *announced = false;
    dir.inject(false, name);
    const bool gone
        = poll_until(2000, [&] { return was_removed() && dir.find(name) == nullptr; });
    std::printf(
        "mdns-one-interface: withdrawn from one of two interfaces: kept %d; from both: "
        "gone %d\n",
        int(kept), int(gone));
    CHECK(kept);
    CHECK(gone);
  }

  multiplex.stop_expose_to(*exposed);
  ossia::net::stop_network_context(*ctx);
  net.join();
}

// Servus reports an announcement once per answer of its resolution, and
// macOS gives two for the local-only interface: a server announced on lo0,
// on en0 and on the local-only interface is reported four times, and
// withdrawn three times. Counted only, it stayed listed once withdrawn
// everywhere (seen through the system's browser, [mdns-one-interface-live],
// 2026-12-02): the withdrawals that leave it counted are checked, and it goes
// once no longer announced.
TEST_CASE(
    "mDNS: a server whose announcement was counted twice goes once withdrawn everywhere",
    "[mdns-counted-twice]")
{
  const std::string name = "repro_twice_" + std::to_string(getpid());
  auto ctx = ossia::net::create_network_context();
  ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), name};
  add_float(dev.get_root_node(), "/foo/bar", 0.f);
  auto& multiplex = static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol());
  const auto ws = free_port(true);
  // On 127.0.0.1: not announced, the test gives the announcements
  auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
      ctx, free_port(false), ws, false, "127.0.0.1");
  auto* exposed = server.get();
  multiplex.expose_to(std::move(server));
  std::thread net([&] { ctx->run(); });

  std::vector<std::string> removed;
  {
    ossia::max_binding::oscquery_directory dir;
    auto announced = std::make_shared<std::atomic_bool>(true);
    auto asked = std::make_shared<std::atomic_int>(0);
    dir.set_presence_check([announced, asked](const std::string&) {
      ++*asked;
      return announced->load();
    });
    auto was_removed
        = [&] { return std::find(removed.begin(), removed.end(), name) != removed.end(); };
    auto poll_until = [&](int ms, const std::function<bool()>& done) {
      for(int t = 0; t <= ms; t += 100)
      {
        dir.request(name);
        auto ch = dir.poll();
        removed.insert(removed.end(), ch.removed.begin(), ch.removed.end());
        if(done())
          return true;
        std::this_thread::sleep_for(100ms);
      }
      return false;
    };

    // lo0, en0, and the local-only interface reported twice
    for(int i = 0; i < 4; i++)
      dir.inject(true, name, "127.0.0.1", std::to_string(ws));
    REQUIRE(poll_until(10000, [&] { return dir.find(name) != nullptr; }));

    // Withdrawn from the local-only interface: still announced on the others
    dir.inject(false, name);
    poll_until(1000, [] { return false; });
    const bool kept = dir.find(name) != nullptr && !was_removed();

    // Withdrawn from lo0 and en0: counted once more, no longer announced
    *announced = false;
    dir.inject(false, name);
    dir.inject(false, name);
    const bool gone
        = poll_until(3000, [&] { return was_removed() && dir.find(name) == nullptr; });
    const auto names = dir.names();
    const bool listed = std::find(names.begin(), names.end(), name) != names.end();
    std::printf(
        "mdns-counted-twice: withdrawn from the local-only interface: kept %d; from all: "
        "gone %d, still listed %d; checks asked %d\n",
        int(kept), int(gone), int(listed), asked->load());
    CHECK(kept);
    CHECK(gone);
    CHECK(!listed);
  }

  multiplex.stop_expose_to(*exposed);
  ossia::net::stop_network_context(*ctx);
  net.join();
}

#if defined(__APPLE__)
// The same through the system's browser, nothing injected. The server
// announces itself, and macOS reports a server of this machine on lo0 and on
// each network interface; dns-sd -lo announces it once more, on the
// local-only interface of mDNSResponder, which stands for a second network.
// That registration ended, the server is withdrawn from that interface alone,
// as when a VM stops or the Wi-Fi goes off and the cable stays. No interface
// is cut. Servus reports the local-only announcement twice, as
// [mdns-counted-twice] gives it. Hidden: it needs dns-sd and announces on the
// local network for a few seconds; run by name.
TEST_CASE(
    "mDNS: a server withdrawn from one of its interfaces is kept, by the system's browser",
    "[.][mdns-one-interface-live]")
{
  const std::string name = "repro_one_if_live_" + std::to_string(getpid());
  // What the system's browser reports for that name, and when (ms)
  struct count final : servus::Listener
  {
    std::string name;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    std::atomic_int added{}, removed{};
    std::string events;
    void note(char c)
    {
      events += c;
      events += std::to_string(
          std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
              .count());
      events += ' ';
    }
    void instanceAdded(const std::string& i) override
    {
      if(i == name)
      {
        added++;
        note('+');
      }
    }
    void instanceRemoved(const std::string& i) override
    {
      if(i == name)
      {
        removed++;
        note('-');
      }
    }
  } seen;
  seen.name = name;
  servus::Servus browser{"_oscjson._tcp"};
  browser.addListener(&seen);
  browser.beginBrowsing(servus::Interface::IF_ALL);

  auto ctx = ossia::net::create_network_context();
  ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), name};
  add_float(dev.get_root_node(), "/foo/bar", 0.f);
  auto& multiplex = static_cast<ossia::net::multiplex_protocol&>(dev.get_protocol());
  const auto ws = free_port(true);
  // On every interface: announced by itself
  auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
      ctx, free_port(false), ws, false);
  auto* exposed = server.get();
  multiplex.expose_to(std::move(server));
  std::thread net([&] { ctx->run(); });

  // dns-sd -lo -R, ended when the case ends whatever happens
  struct child
  {
    pid_t pid{-1};
    ~child() { stop(); }
    void stop()
    {
      if(pid > 0)
      {
        ::kill(pid, SIGTERM);
        ::waitpid(pid, nullptr, 0);
        pid = -1;
      }
    }
  } lo;

  int own = 0, gone_ms = -1;
  bool mirrored = false, second = false, withdrawn = false, kept = false, gone = false,
       listed = false;
  std::vector<std::string> removed;
  {
    ossia::max_binding::oscquery_directory dir;
    auto was_removed
        = [&] { return std::find(removed.begin(), removed.end(), name) != removed.end(); };
    auto poll_until = [&](int ms, const std::function<bool()>& done) {
      for(int t = 0; t <= ms; t += 100)
      {
        browser.browse(0);
        dir.request(name);
        auto ch = dir.poll();
        removed.insert(removed.end(), ch.removed.begin(), ch.removed.end());
        if(done())
          return true;
        std::this_thread::sleep_for(100ms);
      }
      return false;
    };

    // Announced by itself and mirrored; every interface reported
    mirrored = poll_until(10000, [&] { return dir.find(name) != nullptr && seen.added > 0; });
    if(mirrored)
    {
      poll_until(1500, [] { return false; });
      own = seen.added;
      const std::string port = std::to_string(ws);
      const char* argv[]
          = {"dns-sd", "-lo", "-R", name.c_str(), "_oscjson._tcp", "local", port.c_str(), nullptr};
      posix_spawn_file_actions_t out;
      posix_spawn_file_actions_init(&out);
      posix_spawn_file_actions_addopen(&out, 1, "/dev/null", O_WRONLY, 0);
      posix_spawn_file_actions_addopen(&out, 2, "/dev/null", O_WRONLY, 0);
      if(::posix_spawnp(&lo.pid, "dns-sd", &out, nullptr, const_cast<char* const*>(argv), environ)
         != 0)
        lo.pid = -1;
      posix_spawn_file_actions_destroy(&out);
      second = lo.pid > 0 && poll_until(5000, [&] { return seen.added > own; });
    }
    if(second)
    {
      // Withdrawn from the local-only interface alone
      lo.stop();
      withdrawn = poll_until(5000, [&] { return seen.removed > 0; });
      poll_until(1000, [] { return false; });
      kept = withdrawn && dir.find(name) != nullptr && !was_removed();

      // The server withdraws its own announcement from the others
      const auto stopped = std::chrono::steady_clock::now();
      exposed->stop();
      gone = poll_until(15000, [&] { return was_removed() && dir.find(name) == nullptr; });
      if(gone)
        gone_ms = int(std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - stopped)
                          .count());
      // What comes after
      poll_until(1000, [] { return false; });
      const auto names = dir.names();
      listed = std::find(names.begin(), names.end(), name) != names.end();
    }
    std::printf(
        "mdns-one-interface-live: mirrored %d; reported by the system on %d interfaces, "
        "then on one more by dns-sd -lo: %d; withdrawn from that one: %d, kept %d; the "
        "server stopped: gone %d (%d ms), still listed %d; system's browser: %d added, %d "
        "removed: %s\n",
        int(mirrored), own, int(second), int(withdrawn), int(kept), int(gone), gone_ms,
        int(listed), int(seen.added), int(seen.removed), seen.events.c_str());
  }
  lo.stop();
  browser.removeListener(&seen);
  browser.endBrowsing();
  multiplex.stop_expose_to(*exposed);
  ossia::net::stop_network_context(*ctx);
  net.join();

  REQUIRE(mirrored);
  REQUIRE(second);
  REQUIRE(withdrawn);
  CHECK(kept);
  CHECK(gone);
  CHECK(!listed);
}
#endif

// Builds a Minuit device and looks for its announcement for 3 s. Returns the
// instance name seen on the network, empty when none was.
static std::string minuit_announcement(
    const std::string& instance,
    const std::function<std::unique_ptr<ossia::net::generic_device>()>& build, const char* how)
{
  const auto start = std::chrono::steady_clock::now();
  auto dev = build();
  const auto build_ms
      = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

  servus::Servus browser{"_minuit._tcp"};
  browser.beginBrowsing(servus::Interface::IF_ALL);
  std::string seen;
  for(int i = 0; i < 300 && seen.empty(); i++)
  {
    browser.browse(10);
    for(const auto& s : browser.getInstances())
      if(s.rfind(instance, 0) == 0)
        seen = s;
  }
  browser.endBrowsing();
  std::printf("minuit-announce: %s: built in %lld ms; seen on the network as \"%s\"\n", how,
              (long long)build_ms, seen.c_str());
  return seen;
}

// ossia-max's Minuit listener builds a device for each Minuit device it finds
// (ZeroconfMinuitListener.cpp), with make_minuit_listener_device
// (client_mirror.cpp, which does not need the Max SDK). If that device
// announced itself, the listener would find it as a new device, build one
// more, and so on. The first case checks that a device built with the
// protocol's defaults is seen, so that "not seen" in the second one means
// something.
TEST_CASE("mDNS: a Minuit device built to follow another one does not announce itself", "[minuit-announce]")
{
  const std::string instance = "repro_minuit_" + std::to_string(getpid());
  const std::string announced = instance + "_announced", follower = instance + "_follower";
  REQUIRE(!minuit_announcement(announced, [&] {
    return std::make_unique<ossia::net::generic_device>(
        std::make_unique<ossia::net::minuit_protocol>(
            announced, "127.0.0.1", free_port(false), free_port(false)),
        announced);
  }, "minuit_protocol with its defaults").empty());
  CHECK(minuit_announcement(follower, [&] {
    return ossia::max_binding::make_minuit_listener_device(
        follower, "127.0.0.1", free_port(false), free_port(false));
  }, "make_minuit_listener_device").empty());
}
