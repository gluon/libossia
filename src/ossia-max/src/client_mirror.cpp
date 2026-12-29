// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#include "client_mirror.hpp"

#include <ossia/detail/logger.hpp>
#include <ossia/network/minuit/minuit.hpp>

#include <servus/listener.h>
#include <servus/servus.h>

#include <boost/asio/connect.hpp>
#include <ossia/network/context_functions.hpp>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <map>

#if defined(_WIN32)
#include <process.h>  // _getpid
#include <winsock2.h> // gethostname
#else
#include <unistd.h>
#endif

namespace ossia
{
namespace max_binding
{

std::unique_ptr<ossia::net::generic_device> make_minuit_listener_device(
    const std::string& instance, const std::string& ip, uint16_t remote_port,
    uint16_t local_port)
{
  // Not announced: the listener would see the announcement as a new instance,
  // and build a device for it, which would announce itself in turn.
  return std::make_unique<ossia::net::generic_device>(
      std::make_unique<ossia::net::minuit_protocol>(
          instance, ip, remote_port, local_port, false),
      instance);
}

bool oscquery_server_reachable(std::string_view ws_url, int timeout_ms)
{
  // ws://host:port, with or without the scheme
  std::string_view rest = ws_url;
  if(auto scheme = rest.find("://"); scheme != std::string_view::npos)
    rest.remove_prefix(scheme + 3);
  if(auto slash = rest.find('/'); slash != std::string_view::npos)
    rest.remove_suffix(rest.size() - slash);
  std::string host{rest}, port{"80"};
  if(auto colon = rest.find_last_of(':'); colon != std::string_view::npos)
  {
    host = std::string(rest.substr(0, colon));
    port = std::string(rest.substr(colon + 1));
  }
  if(host.empty())
    return false;

  try
  {
    ossia::net::start_winsock();
    boost::asio::io_context ctx;
    boost::asio::ip::tcp::resolver resolver{ctx};
    boost::asio::ip::tcp::socket socket{ctx};
    bool connected = false;
    resolver.async_resolve(
        host, port,
        [&](const boost::system::error_code& ec,
            boost::asio::ip::tcp::resolver::results_type results) {
      if(ec)
        return;
      boost::asio::async_connect(
          socket, results,
          [&](const boost::system::error_code& ec, const boost::asio::ip::tcp::endpoint&) {
        connected = !ec;
          });
        });
    ctx.run_for(std::chrono::milliseconds(timeout_ms));
    if(socket.is_open())
    {
      boost::system::error_code ignored;
      socket.close(ignored);
    }
    return connected;
  }
  catch(...)
  {
    return false;
  }
}

namespace
{
struct device_releaser
{
  struct job
  {
    std::thread thread;
    std::shared_ptr<std::atomic_bool> done;
  };
  std::mutex mutex;
  std::vector<job> jobs;

  // The last device released is joined only by the next release or by
  // join_released_devices(): a process that exits without either destroys
  // this static with a joinable thread, and std::thread then terminates it
  ~device_releaser()
  {
    for(auto& j : jobs)
      if(j.thread.joinable())
        j.thread.join();
  }
};
device_releaser& releaser()
{
  static device_releaser r;
  return r;
}
}

void release_device(std::shared_ptr<ossia::net::generic_device> dev)
{
  if(!dev || dev.use_count() > 1)
    return;
  auto& r = releaser();
  std::lock_guard lock{r.mutex};
  // Those done are joined now
  std::erase_if(r.jobs, [](device_releaser::job& j) {
    if(!*j.done)
      return false;
    j.thread.join();
    return true;
  });
  auto done = std::make_shared<std::atomic_bool>(false);
  r.jobs.push_back({std::thread([d = std::move(dev), done]() mutable {
    d.reset();
    *done = true;
  }), done});
}

void join_released_devices()
{
  std::vector<device_releaser::job> jobs;
  {
    auto& r = releaser();
    std::lock_guard lock{r.mutex};
    jobs.swap(r.jobs);
  }
  for(auto& j : jobs)
    if(j.thread.joinable())
      j.thread.join();
}

oscquery_connect_attempt::oscquery_connect_attempt(
    std::string ws_url, std::string device_name, std::string client_name, bool probe,
    std::size_t max_tree_bytes)
{
  // The thread holds the state, not this object: a build given up can end
  // after the attempt is gone
  m_thread = std::thread([st = m_state, url = std::move(ws_url), name = std::move(device_name),
                          client = std::move(client_name), probe, max_tree_bytes]() mutable {
    try
    {
      // A server that just closed, still announced: its port refuses, and a
      // mirror built on it would log the refusals of its HTTP requests
      if(probe && !oscquery_server_reachable(url, probe_ms))
      {
        ossia::logger().debug("{}: the server does not answer on its port, not mirrored", url);
        st->error = url + " does not answer";
        st->done = true;
        return;
      }
      auto mirror = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(url);
      mirror->set_client_name(std::move(client));
      if(max_tree_bytes)
        mirror->set_max_tree_bytes(max_tree_bytes);
      auto* proto = mirror.get();
      auto dev = std::make_shared<ossia::net::generic_device>(std::move(mirror), name);
      if(!st->cancelled)
      {
        auto tree = proto->update_async(dev->get_root_node());
        bool ready = false;
        while(!st->cancelled && proto->tree_silence() < tree_timeout)
          if(tree.wait_for(std::chrono::milliseconds(20)) == std::future_status::ready)
          {
            ready = true;
            break;
          }
        if(st->cancelled)
          st->error = "given up";
        else if(!ready)
          st->error = "nothing came of the tree of " + url + " for "
                      + std::to_string(tree_timeout.count()) + " s";
        else
        {
          tree.get(); // the reading failed: throws why
          st->device = std::move(dev);
        }
      }
      // Given up: the mirror is destroyed here, its HTTP requests dropped
      // unanswered (its network context stops before any handler runs)
    }
    catch(const std::exception& e)
    {
      st->error = st->cancelled ? std::string{"given up"} : e.what();
    }
    catch(...)
    {
      st->error = st->cancelled ? "given up" : "could not connect to " + url;
    }
    st->done = true;
  });
}

bool oscquery_connect_attempt::wait_until(std::chrono::steady_clock::time_point deadline) const
{
  while(!m_state->done && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  return m_state->done;
}

void oscquery_connect_attempt::abandon()
{
  m_state->cancelled = true;
  if(!m_thread.joinable())
    return;
  if(m_state->done)
    m_thread.join();
  else
    m_thread.detach();
}

oscquery_connect_attempt::~oscquery_connect_attempt()
{
  if(!m_thread.joinable())
    return;
  cancel();
  wait_until(std::chrono::steady_clock::now() + abandon_after);
  abandon();
}

std::shared_ptr<ossia::net::generic_device> oscquery_connect_attempt::take()
{
  if(!m_state->done)
    return {};
  if(m_thread.joinable())
    m_thread.join();
  return std::move(m_state->device);
}

namespace
{
// Whether the instance is announced now, on any interface: a browse of its
// own, ended after check_ms with nothing new
bool announced_now(const std::string& name)
{
  try
  {
    servus::Servus browser{"_oscjson._tcp"};
    const auto names
        = browser.discover(servus::Interface::IF_ALL, oscquery_directory::check_ms);
    return std::find(names.begin(), names.end(), name) != names.end();
  }
  catch(...)
  {
    // Not known: kept, as before the check
    return true;
  }
}
}

struct oscquery_directory::impl final : servus::Listener
{
  using clock = std::chrono::steady_clock;
  // Whether an instance is announced now, asked on a thread of its own: the
  // thread that polls does not wait for it
  struct presence_check
  {
    struct state
    {
      std::atomic_bool done{false};
      bool present{true};
    };
    std::shared_ptr<state> st = std::make_shared<state>();
    std::thread thread;
    // The events of the entry when it was asked: a later one makes it stale
    unsigned gen{};

    presence_check(
        std::function<bool(const std::string&)> announced, std::string name,
        unsigned asked_at)
        : gen{asked_at}
    {
      thread = std::thread([s = st, f = std::move(announced), n = std::move(name)] {
        bool present = true;
        try
        {
          present = f(n);
        }
        catch(...)
        {
        }
        s->present = present;
        s->done = true;
      });
    }
    bool done() const { return st->done; }
    bool present() const { return st->present; }
    // A check not done is left to end on its own: it holds its state
    ~presence_check()
    {
      if(!thread.joinable())
        return;
      if(st->done)
        thread.join();
      else
        thread.detach();
    }
  };

  struct entry
  {
    std::string host;
    std::string port;
    std::string url;
    std::shared_ptr<ossia::net::generic_device> device;
    ossia::oscquery::oscquery_mirror_protocol* mirror{};
    std::unique_ptr<oscquery_connect_attempt> attempt;
    clock::time_point next_try{};
    // Asked for: mirrored while announced
    bool wanted{};
    // The largest tree its mirror reads, 0 for the mirror's default
    std::size_t max_tree_bytes{};
    // The last build failed
    bool failed{};
    // The interfaces it is announced on: the system's browser reports an
    // instance once per interface, its addition as its withdrawal. A server
    // withdrawn from one (a VM stopped, the Wi-Fi off) and still announced
    // on another is still there.
    int interfaces{};
    // Withdrawn while still counted on some interface: Servus may have
    // counted one announcement twice, so it is checked (set_presence_check)
    bool suspect{};
    // Announcements and withdrawals seen
    unsigned gen{};
    std::unique_ptr<presence_check> check;
  };

  servus::Servus service{"_oscjson._tcp"};
  // The name each mirror gives a server that lists its clients: the client
  // is this process, not the device it mirrors.
#if defined(_WIN32)
  const std::string client_name = "max_client_" + std::to_string(_getpid());
#else
  const std::string client_name = "max_client_" + std::to_string(getpid());
#endif
  // Filled by Servus during browse, read by poll.
  struct event
  {
    bool added{};
    std::string name, host, port;
  };
  std::mutex events_mutex;
  std::vector<event> events;
  // The mirrors, read by find and devices from any thread.
  mutable std::mutex mutex;
  std::map<std::string, entry> entries;
  // Builds that ended their use (device removed or announced elsewhere):
  // released once their thread is done.
  std::vector<std::pair<std::string, std::unique_ptr<oscquery_connect_attempt>>> abandoned;
  // Whether an instance is announced now (set_presence_check)
  std::function<bool(const std::string&)> presence = announced_now;
  // Checks whose entry went: released once done, never waited for by poll
  std::vector<std::unique_ptr<presence_check>> abandoned_checks;
  // Set by shutdown: no build starts or ends any more.
  bool stopped{};

  impl()
  {
    for(const auto& i : service.getInstances())
      instanceAdded(i);
    service.addListener(this);
    service.beginBrowsing(servus::Interface::IF_ALL);
  }

  ~impl() override
  {
    service.removeListener(this);
    service.endBrowsing();
  }

  void instanceAdded(const std::string& instance) override
  {
    std::lock_guard lock{events_mutex};
    events.push_back({true, instance});
  }

  // A build abandoned while its device was announced again at the same
  // address is taken back: else both connect, and the first is dropped.
  std::unique_ptr<oscquery_connect_attempt> take_abandoned(const std::string& url)
  {
    auto it = std::find_if(abandoned.begin(), abandoned.end(), [&](const auto& a) {
      return a.first == url;
    });
    if(it == abandoned.end())
      return {};
    auto attempt = std::move(it->second);
    abandoned.erase(it);
    return attempt;
  }

  void instanceRemoved(const std::string& instance) override
  {
    std::lock_guard lock{events_mutex};
    events.push_back({false, instance});
  }

  void abandon(entry& e)
  {
    if(e.attempt)
      abandoned.emplace_back(e.url, std::move(e.attempt));
    if(e.check)
      abandoned_checks.push_back(std::move(e.check));
  }
};

oscquery_directory::oscquery_directory()
    : m_impl{std::make_unique<impl>()}
{
}

oscquery_directory::~oscquery_directory() = default;

oscquery_directory::changes oscquery_directory::poll()
{
  auto& d = *m_impl;
  changes out;
  try
  {
    d.service.browse(0);
  }
  catch(...)
  {
  }

  std::vector<impl::event> events;
  {
    std::lock_guard lock{d.events_mutex};
    events.swap(d.events);
  }

  const auto now = impl::clock::now();
  // The devices let go are destroyed on threads of their own, after the lock
  struct release_after
  {
    std::vector<std::shared_ptr<ossia::net::generic_device>> devices;
    ~release_after()
    {
      for(auto& dev : devices)
        release_device(std::move(dev));
    }
  } released;
  std::lock_guard lock{d.mutex};
  if(d.stopped)
    return out;
  for(const auto& [added, name, given_host, given_port] : events)
  {
    if(added)
    {
      // The address of the SRV record, resolved by the system when the
      // WebSocket connects, as the mirror of ossia.client always did.
      std::string host = given_host;
      if(host.empty())
        host = d.service.get(name, "servus_ip");
      if(host.empty())
        host = d.service.get(name, "servus_host");
      const std::string port
          = given_port.empty() ? d.service.get(name, "servus_port") : given_port;
      if(host.empty() || port.empty())
        continue;
      const std::string url = "ws://" + host + ":" + port;
      auto& e = d.entries[name];
      if(e.url != url)
      {
        d.abandon(e);
        const bool wanted = e.wanted;
        const auto max_tree_bytes = e.max_tree_bytes;
        released.devices.push_back(std::move(e.device));
        e = impl::entry{};
        e.wanted = wanted;
        e.max_tree_bytes = max_tree_bytes;
        e.host = host;
        e.port = port;
        e.url = url;
        e.next_try = now;
        e.attempt = d.take_abandoned(url);
      }
      e.interfaces++;
      e.gen++;
    }
    else if(auto it = d.entries.find(name); it != d.entries.end())
    {
      // Gone once withdrawn from every interface it was announced on; still
      // counted on one, checked
      auto& e = it->second;
      e.gen++;
      if(--e.interfaces > 0)
      {
        e.suspect = true;
        continue;
      }
      d.abandon(e);
      released.devices.push_back(std::move(e.device));
      d.entries.erase(it);
      out.removed.push_back(name);
    }
  }

  // The withdrawals checked: a device no longer announced anywhere goes. A
  // check asked before the last event of its entry is asked again.
  std::vector<std::string> absent;
  for(auto& [name, e] : d.entries)
  {
    if(e.check && e.check->done())
    {
      const bool current = e.check->gen == e.gen;
      const bool present = e.check->present();
      e.check.reset();
      if(current)
      {
        e.suspect = false;
        if(!present)
          absent.push_back(name);
      }
    }
    if(e.suspect && !e.check)
      e.check = std::make_unique<impl::presence_check>(d.presence, name, e.gen);
  }
  for(const auto& name : absent)
  {
    auto it = d.entries.find(name);
    d.abandon(it->second);
    released.devices.push_back(std::move(it->second.device));
    d.entries.erase(it);
    out.removed.push_back(name);
  }

  for(auto& [name, e] : d.entries)
  {
    if(e.attempt)
    {
      if(!e.attempt->done())
        continue;
      auto dev = e.attempt->take();
      e.attempt.reset();
      if(dev)
      {
        e.mirror = polled_oscquery_mirror(*dev);
        e.device = std::move(dev);
        e.failed = false;
      }
      else
      {
        e.next_try = now + std::chrono::milliseconds(retry_ms);
        e.failed = true;
      }
    }
    else if(e.device)
    {
      // The WebSocket went down: the server stopped, or its process died,
      // still announced. Dropped now, built again when it answers.
      if(e.mirror && !e.mirror->connected())
      {
        released.devices.push_back(std::move(e.device));
        e.mirror = nullptr;
        e.next_try = now + std::chrono::milliseconds(retry_ms);
        out.lost.push_back(name);
      }
    }
    else if(e.wanted && now >= e.next_try)
    {
      e.attempt = std::make_unique<oscquery_connect_attempt>(
          e.url, name, d.client_name, true, e.max_tree_bytes);
    }
  }

  std::erase_if(d.abandoned, [](const auto& a) { return a.second->done(); });
  std::erase_if(d.abandoned_checks, [](const auto& c) { return c->done(); });
  return out;
}

void oscquery_directory::shutdown()
{
  auto& d = *m_impl;
  std::vector<std::unique_ptr<oscquery_connect_attempt>> attempts;
  std::vector<std::shared_ptr<ossia::net::generic_device>> devices;
  std::vector<std::unique_ptr<impl::presence_check>> checks;
  {
    std::lock_guard lock{d.mutex};
    if(d.stopped)
      return;
    d.stopped = true;
    for(auto& [name, e] : d.entries)
    {
      if(e.attempt)
        attempts.push_back(std::move(e.attempt));
      if(e.device)
        devices.push_back(e.device);
      if(e.check)
        checks.push_back(std::move(e.check));
    }
    for(auto& a : d.abandoned)
      attempts.push_back(std::move(a.second));
    d.abandoned.clear();
    for(auto& c : d.abandoned_checks)
      checks.push_back(std::move(c));
    d.abandoned_checks.clear();
  }
  // The builds stop while the devices do; given up after abandon_after
  // together, not each in turn
  for(auto& a : attempts)
    a->cancel();
  // A client connected by name shares the device: stopped for it too
  for(auto& dev : devices)
    dev->get_protocol().stop();
  const auto deadline
      = std::chrono::steady_clock::now() + oscquery_connect_attempt::abandon_after;
  for(auto& a : attempts)
  {
    a->wait_until(deadline);
    a->abandon();
  }
  attempts.clear();
  // The checks of withdrawals too: one not done by then is left to end on its own
  for(auto& c : checks)
    while(!c->done() && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  checks.clear();
}

void oscquery_directory::set_presence_check(std::function<bool(const std::string&)> announced)
{
  std::lock_guard lock{m_impl->mutex};
  m_impl->presence = std::move(announced);
}

void oscquery_directory::inject(bool added, std::string name, std::string host, std::string port)
{
  std::lock_guard lock{m_impl->events_mutex};
  m_impl->events.push_back({added, std::move(name), std::move(host), std::move(port)});
}

std::shared_ptr<ossia::net::generic_device>
oscquery_directory::find(const std::string& name) const
{
  std::lock_guard lock{m_impl->mutex};
  auto it = m_impl->entries.find(name);
  return it != m_impl->entries.end() ? it->second.device : nullptr;
}

namespace
{
// The first label of a host name, in lower case: "Julien4" for the SRV target
// "julien4.local.", as for gethostname's "Julien4" or "Julien4.local".
std::string host_label(std::string_view host)
{
  std::string out{host.substr(0, host.find('.'))};
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return std::tolower(c); });
  return out;
}
}

std::optional<std::string> oscquery_directory::announced_name(int ws_port) const
{
  char buf[256]{};
  if(::gethostname(buf, sizeof(buf) - 1) != 0)
    return std::nullopt;
  const auto self = host_label(buf);
  const auto port = std::to_string(ws_port);
  std::lock_guard lock{m_impl->mutex};
  for(const auto& [name, e] : m_impl->entries)
    if(e.port == port && host_label(e.host) == self)
      return name;
  return std::nullopt;
}

std::optional<std::string>
oscquery_directory::announced_name(int ws_port, std::string_view asked) const
{
  char buf[256]{};
  if(::gethostname(buf, sizeof(buf) - 1) != 0)
    return std::nullopt;
  const auto self = host_label(buf);
  const auto port = std::to_string(ws_port);
  std::lock_guard lock{m_impl->mutex};
  std::optional<std::string> renamed;
  for(const auto& [name, e] : m_impl->entries)
  {
    if(e.port != port || host_label(e.host) != self)
      continue;
    if(name == asked)
      return name;
    if(name.size() > asked.size() + 2 && name.compare(0, asked.size(), asked) == 0
       && name.compare(asked.size(), 2, " (") == 0)
      renamed = name;
  }
  return renamed;
}

std::vector<std::string> oscquery_directory::names() const
{
  std::lock_guard lock{m_impl->mutex};
  std::vector<std::string> out;
  for(const auto& [name, e] : m_impl->entries)
    out.push_back(name);
  return out;
}

std::shared_ptr<ossia::net::generic_device>
oscquery_directory::request(
    const std::string& name, status* out, std::size_t max_tree_bytes)
{
  std::lock_guard lock{m_impl->mutex};
  auto it = m_impl->entries.find(name);
  status st = status::absent;
  std::shared_ptr<ossia::net::generic_device> dev;
  if(it != m_impl->entries.end())
  {
    auto& e = it->second;
    e.wanted = true;
    if(max_tree_bytes)
    {
      e.max_tree_bytes = max_tree_bytes;
      if(e.mirror)
        e.mirror->set_max_tree_bytes(max_tree_bytes);
    }
    dev = e.device;
    st = dev ? status::ready : (e.failed && !e.attempt ? status::failed : status::building);
  }
  if(out)
    *out = st;
  return dev;
}

void oscquery_directory::request_all()
{
  std::lock_guard lock{m_impl->mutex};
  for(auto& [name, e] : m_impl->entries)
    e.wanted = true;
}

std::vector<std::shared_ptr<ossia::net::generic_device>> oscquery_directory::devices() const
{
  std::lock_guard lock{m_impl->mutex};
  std::vector<std::shared_ptr<ossia::net::generic_device>> out;
  for(const auto& [name, e] : m_impl->entries)
    if(e.device)
      out.push_back(e.device);
  return out;
}

oscquery_link::oscquery_link(host h)
    : m_host{std::move(h)}
{
}

oscquery_link::~oscquery_link()
{
  std::lock_guard lock{m_mutex};
  m_attempting = false;
  unwatch();
}

void oscquery_link::watch(ossia::net::device_base& dev, std::string ws_url, int poll_ms)
{
  std::lock_guard lock{m_mutex};
  m_mirror = polled_oscquery_mirror(dev);
  m_url = std::move(ws_url);
  m_poll_ms = poll_ms > 0 ? poll_ms : 1;
  if(!m_mirror)
  {
    m_state = state::idle;
    return;
  }
  m_state = state::connected;
  if(m_host.cancel)
    m_host.cancel();
  if(m_host.schedule)
    m_host.schedule(1);
}

void oscquery_link::unwatch()
{
  // Waits for a tick running on another thread.
  std::lock_guard lock{m_mutex};
  if(m_attempting)
    return;
  m_mirror = nullptr;
  m_state = state::idle;
  if(m_host.cancel)
    m_host.cancel();
}

void oscquery_link::tick()
{
  std::lock_guard lock{m_mutex};
  switch(m_state)
  {
    case state::idle:
      return;

    case state::connected:
      if(m_mirror->connected())
      {
        const bool more = m_mirror->run_commands_for(main_thread_budget);
        if(m_host.schedule)
          m_host.schedule(more ? 1 : m_poll_ms);
        return;
      }
      // The WebSocket went down: the device stays until the first attempt
      // replaces it, one second from now.
      m_state = state::lost;
      m_mirror = nullptr;
      if(m_host.lost)
        m_host.lost();
      if(!m_reconnect)
      {
        m_state = state::idle;
        return;
      }
      if(m_host.schedule)
        m_host.schedule(retry_ms);
      return;

    case state::lost: {
      // An attempt. Building a mirror on a server that is down blocks for
      // 1.5 s: the port is probed first, for 100 ms at most.
      if(!m_probe.valid())
      {
        m_probe_url = m_url;
        m_probe = std::async(std::launch::async, [url = m_url] {
          return oscquery_server_reachable(url, probe_ms);
        });
      }
      if(m_probe.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      {
        if(m_host.schedule)
          m_host.schedule(probe_poll_ms);
        return;
      }
      // An answer about another server than the one watched now says nothing
      const bool reachable = m_probe.get() && m_probe_url == m_url;
      m_attempting = true;
      bool ok = reachable && m_host.reconnect && m_host.reconnect();
      m_attempting = false;
      // On success the host called watch(), which scheduled the poll.
      if(!ok || m_state != state::connected)
      {
        m_state = state::lost;
        if(m_host.schedule)
          m_host.schedule(retry_ms);
      }
      return;
    }
  }
}

}
}
