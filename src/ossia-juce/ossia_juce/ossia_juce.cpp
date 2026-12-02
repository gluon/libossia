// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#ifdef OSSIA_JUCE_H_INCLUDED
/* Compile this file on its own, as JUCE does with the .cpp of a module: it
   includes the headers it needs. */
#error "Incorrect use of the ossia_juce module: compile ossia_juce.cpp on its own"
#endif

// The ossia headers come first: on Windows, Boost.Asio needs winsock2.h before
// windows.h.
#include <ossia/detail/rate_cap.hpp>
#include <ossia/network/base/node_attributes.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/context.hpp>
#include <ossia/network/context_functions.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>
#include <ossia/network/value/value_conversion.hpp>
#include <ossia/protocols/oscquery/oscquery_server_asio.hpp>

#include <boost/asio/post.hpp>

#include "ossia_juce.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace ossia::juce
{
namespace detail
{
// The parts of value_node and trigger_base that only the module uses
struct access_to
{
  static std::unique_ptr<value_node> make_value(
      std::string path, value initial, access a, std::function<void(const value&)> on_write,
      node_info info)
  {
    std::unique_ptr<value_node> n{new value_node};
    n->m_path = std::move(path);
    n->m_access = a;
    n->m_on_write = std::move(on_write);
    n->m_info = std::move(info);
    n->m_value = std::move(initial);
    return n;
  }
  static const std::string& path(const value_node& n) { return n.m_path; }
  static access access_of(const value_node& n) { return n.m_access; }
  static const node_info& info(const value_node& n) { return n.m_info; }
  static const std::function<void(const value&)>& on_write(const value_node& n)
  {
    return n.m_on_write;
  }
  static void store(value_node& n, value v)
  {
    std::lock_guard lock{n.m_mutex};
    n.m_value = std::move(v);
  }
  static const std::string& path(const trigger_base& t) { return t.m_path; }
  static int arity(const trigger_base& t) { return t.m_arity; }
};
}

void value_node::set(value v)
{
  std::lock_guard lock{m_mutex};
  m_value = std::move(v);
}

value value_node::get() const
{
  std::lock_guard lock{m_mutex};
  return m_value;
}

namespace
{
using detail::access_to;

std::int64_t now_ns() noexcept
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// What the module publishes
enum class kind
{
  floating,       // AudioParameterFloat: its value, in its unit
  integer,        // AudioParameterInt
  boolean,        // AudioParameterBool
  choice,         // AudioParameterChoice: the name of the choice; internally its index
  normalised,     // any other parameter: getValue(), from 0 to 1
  declared,       // a value_node of the plugin
  meta_instance,  // /ossia-juce/instance
  meta_publisher, // /ossia-juce/publisher
  meta_dropped    // /ossia-juce/dropped
};

bool is_parameter(kind k) noexcept
{
  return k <= kind::normalised;
}
bool is_meta(kind k) noexcept
{
  return k >= kind::meta_instance;
}

kind kind_of(::juce::AudioProcessorParameter& p)
{
  if(dynamic_cast<::juce::AudioParameterFloat*>(&p))
    return kind::floating;
  if(dynamic_cast<::juce::AudioParameterInt*>(&p))
    return kind::integer;
  if(dynamic_cast<::juce::AudioParameterBool*>(&p))
    return kind::boolean;
  if(dynamic_cast<::juce::AudioParameterChoice*>(&p))
    return kind::choice;
  return kind::normalised;
}

bool is_meter(const ::juce::AudioProcessorParameter& p)
{
  return (int(p.getCategory()) >> 16) == 2;
}

// An OSC address allows none of " #*,/?[]{}" in a name: each becomes '_'.
// A '/' of an ID separates two levels of the tree.
std::string address_of(const ::juce::String& id)
{
  std::string s = id.toStdString();
  std::string out;
  out.reserve(s.size() + 1);
  for(char c : s)
  {
    switch(c)
    {
      case ' ': case '#': case '*': case ',': case '?':
      case '[': case ']': case '{': case '}':
        out.push_back('_');
        break;
      default:
        out.push_back(c);
    }
  }
  while(!out.empty() && out.back() == '/')
    out.pop_back();
  std::size_t first = out.find_first_not_of('/');
  out = first == std::string::npos ? std::string{} : out.substr(first);
  return out;
}

// The nodes of the module live under /ossia-juce: an address of the plugin
// there is moved to /_ossia-juce
constexpr const char* reserved = "ossia-juce";
std::string outside_reserved(std::string address)
{
  const std::string r = reserved;
  if(address == r || address.rfind(r + "/", 0) == 0)
    return "_" + address;
  return address;
}

// The unit of ossia a JUCE label names, if any: R14 refuses a unit that does
// not go with the type, so an unknown label gives none.
std::optional<ossia::unit_t> unit_of(const ::juce::String& label)
{
  const auto l = label.trim();
  const char* pretty = nullptr;
  if(l == "dB")
    pretty = "gain.db";
  else if(l == "Hz")
    pretty = "time.hz";
  else if(l == "ms")
    pretty = "time.ms";
  if(!pretty)
    return std::nullopt;
  auto u = ossia::parse_pretty_unit(pretty);
  if(!u)
    return std::nullopt;
  return u;
}

// The type of a node the plugin declares, from its initial value
ossia::val_type type_of(const value& v)
{
  switch(v.index())
  {
    case 1:
      return ossia::val_type::FLOAT;
    case 2:
      return ossia::val_type::INT;
    case 3:
      return ossia::val_type::BOOL;
    case 4:
      return ossia::val_type::STRING;
    case 5:
      switch(std::get<5>(v).size())
      {
        case 2:
          return ossia::val_type::VEC2F;
        case 3:
          return ossia::val_type::VEC3F;
        case 4:
          return ossia::val_type::VEC4F;
        default:
          return ossia::val_type::LIST;
      }
    default:
      throw std::invalid_argument{"ossia-juce: a node needs an initial value with a type"};
  }
}

// A value of the plugin, as a value of ossia of the type of its node
ossia::value to_ossia(const value& v, ossia::val_type t)
{
  ossia::value r;
  switch(v.index())
  {
    case 1:
      r = std::get<1>(v);
      break;
    case 2:
      r = std::get<2>(v);
      break;
    case 3:
      r = std::get<3>(v);
      break;
    case 4:
      r = std::get<4>(v);
      break;
    case 5: {
      const auto& f = std::get<5>(v);
      auto at = [&](std::size_t i) { return i < f.size() ? f[i] : 0.f; };
      switch(t)
      {
        case ossia::val_type::VEC2F:
          return ossia::vec2f{at(0), at(1)};
        case ossia::val_type::VEC3F:
          return ossia::vec3f{at(0), at(1), at(2)};
        case ossia::val_type::VEC4F:
          return ossia::vec4f{at(0), at(1), at(2), at(3)};
        default: {
          std::vector<ossia::value> l;
          l.reserve(f.size());
          for(float x : f)
            l.emplace_back(x);
          r = std::move(l);
        }
      }
      break;
    }
    default:
      return {};
  }
  if(r.get_type() != t)
    r = ossia::convert(r, t);
  return r;
}

// A value of ossia, as the plugin receives it for a node of type t
value from_ossia(const ossia::value& v, ossia::val_type t)
{
  auto floats = [](const auto& a) { return std::vector<float>(a.begin(), a.end()); };
  switch(t)
  {
    case ossia::val_type::FLOAT:
      return ossia::convert<float>(v);
    case ossia::val_type::INT:
      return ossia::convert<int>(v);
    case ossia::val_type::BOOL:
      return ossia::convert<bool>(v);
    case ossia::val_type::STRING:
      return ossia::convert<std::string>(v);
    case ossia::val_type::VEC2F:
      return floats(ossia::convert<ossia::vec2f>(v));
    case ossia::val_type::VEC3F:
      return floats(ossia::convert<ossia::vec3f>(v));
    case ossia::val_type::VEC4F:
      return floats(ossia::convert<ossia::vec4f>(v));
    case ossia::val_type::LIST: {
      std::vector<float> r;
      for(const auto& x : ossia::convert<std::vector<ossia::value>>(v))
        r.push_back(ossia::convert<float>(x));
      return r;
    }
    default:
      return {};
  }
}

// The floats of a trigger a client wrote: 0 for an impulse, at most 4
int floats_of(const ossia::value& v, float* out) noexcept
{
  switch(v.get_type())
  {
    case ossia::val_type::FLOAT:
      out[0] = *v.target<float>();
      return 1;
    case ossia::val_type::INT:
      out[0] = float(*v.target<int>());
      return 1;
    case ossia::val_type::BOOL:
      out[0] = *v.target<bool>() ? 1.f : 0.f;
      return 1;
    case ossia::val_type::VEC2F:
      std::copy_n(v.target<ossia::vec2f>()->data(), 2, out);
      return 2;
    case ossia::val_type::VEC3F:
      std::copy_n(v.target<ossia::vec3f>()->data(), 3, out);
      return 3;
    case ossia::val_type::VEC4F:
      std::copy_n(v.target<ossia::vec4f>()->data(), 4, out);
      return 4;
    case ossia::val_type::LIST: {
      const auto& l = *v.target<std::vector<ossia::value>>();
      const int n = int(std::min<std::size_t>(l.size(), 4));
      for(int i = 0; i < n; i++)
      {
        const auto& x = l[std::size_t(i)];
        if(auto f = x.target<float>())
          out[i] = *f;
        else if(auto k = x.target<int>())
          out[i] = float(*k);
        else
          out[i] = 0.f;
      }
      return n;
    }
    default:
      return 0;
  }
}

const char* publisher_name(publisher p) noexcept
{
  switch(p)
  {
    case publisher::plugin:
      return "plugin";
    case publisher::host:
      return "host";
    case publisher::plugin_and_host:
      return "plugin+host";
    case publisher::none:
      break;
  }
  return "none";
}

const char* publish_name(publish p) noexcept
{
  switch(p)
  {
    case publish::yes:
      return "yes";
    case publish::no:
      return "no";
    case publish::automatic:
      break;
  }
  return "auto";
}

publish publish_from(const ::juce::String& s) noexcept
{
  if(s == "yes")
    return publish::yes;
  if(s == "no")
    return publish::no;
  return publish::automatic;
}

// An instance ID: 32 hexadecimal digits, lower case; empty if s is not one
std::string instance_from(const ::juce::String& s)
{
  std::string r = s.toLowerCase().toStdString();
  if(r.size() != 32)
    return {};
  for(char c : r)
    if(!std::isxdigit((unsigned char)c))
      return {};
  return r;
}

// The threads shared by every server of this binary: the network context and
// its thread, and the send thread, which reads the parameters of each server
// every tick and sends what changed.
class shared_threads
{
public:
  struct sender
  {
    virtual ~sender() = default;
    virtual void tick(std::int64_t now) = 0;
  };

  static std::shared_ptr<shared_threads> acquire()
  {
    static std::mutex m;
    static std::weak_ptr<shared_threads> current;
    std::lock_guard lock{m};
    auto s = current.lock();
    if(!s)
    {
      s = std::shared_ptr<shared_threads>(new shared_threads);
      current = s;
    }
    return s;
  }

  ~shared_threads()
  {
    {
      std::lock_guard lock{m_mutex};
      m_quit = true;
    }
    m_wake.notify_all();
    if(m_send.joinable())
      m_send.join();
    ossia::net::stop_network_context(*m_context);
    if(m_net.joinable())
      m_net.join();
  }

  const ossia::net::network_context_ptr& context() const noexcept { return m_context; }

  void add(sender& s)
  {
    std::lock_guard lock{m_mutex};
    m_senders.push_back(&s);
  }

  // Once it returns, the send thread no longer runs s, and never will
  void remove(sender& s)
  {
    std::lock_guard lock{m_mutex};
    m_senders.erase(std::remove(m_senders.begin(), m_senders.end(), &s), m_senders.end());
  }

  // Runs f on the network thread, which also runs the servers, and returns
  // once it ran: a tree changed there is never read by a server meanwhile.
  // Throws what f threw.
  void run_on_network(const std::function<void()>& f)
  {
    if(std::this_thread::get_id() == m_net.get_id())
    {
      f();
      return;
    }
    std::promise<void> done;
    auto result = done.get_future();
    boost::asio::post(m_context->context, [&f, &done] {
      try
      {
        f();
        done.set_value();
      }
      catch(...)
      {
        done.set_exception(std::current_exception());
      }
    });
    result.get();
  }

  static constexpr auto tick_period = std::chrono::milliseconds{2};

private:
  // On Windows, sockets need WSAStartup, which libossia leaves to the
  // application: a DAW has often called it, a standalone of JUCE has not.
  // Counted by Windows, balanced by WSACleanup.
  struct winsock
  {
#if defined(_WIN32)
    winsock()
    {
      WSADATA data;
      ::WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~winsock() { ::WSACleanup(); }
#endif
  } m_winsock;

  shared_threads()
      : m_context{ossia::net::create_network_context()}
  {
    m_net = std::thread{[ctx = m_context] { ctx->run(); }};
    m_send = std::thread{[this] { run(); }};
  }

  void run()
  {
    std::unique_lock lock{m_mutex};
    while(!m_quit)
    {
      const auto now = now_ns();
      for(auto* s : m_senders)
        s->tick(now);
      m_wake.wait_for(lock, tick_period, [this] { return m_quit; });
    }
  }

  ossia::net::network_context_ptr m_context;
  std::thread m_net;
  std::thread m_send;
  std::mutex m_mutex;
  std::condition_variable m_wake;
  std::vector<sender*> m_senders;
  bool m_quit{};
};

// The names in use in this binary: "Gain", then "Gain 2", "Gain 3"...
class names_in_use
{
public:
  static std::string take(const std::string& base)
  {
    std::lock_guard lock{mutex()};
    auto& used = set();
    std::string name = base;
    for(int n = 2; used.count(name); n++)
      name = base + " " + std::to_string(n);
    used.insert(name);
    return name;
  }
  static void give_back(const std::string& name)
  {
    std::lock_guard lock{mutex()};
    auto& used = set();
    if(auto it = used.find(name); it != used.end())
      used.erase(it);
  }

private:
  static std::mutex& mutex()
  {
    static std::mutex m;
    return m;
  }
  static std::multiset<std::string>& set()
  {
    static std::multiset<std::string> s;
    return s;
  }
};

// Where a host's tree may change, and what the host does once a plugin left
// it
struct mount_host
{
  virtual ~mount_host() = default;
  // Runs f where the tree may change, and returns once it ran
  virtual void change_tree(const std::function<void()>& f) = 0;
  // The plugin's nodes are gone from under the node it was mounted on
  virtual void unmounted(const ::juce::AudioProcessor&) { }
};

// mount(): the host changes its tree where it calls mount
struct direct_host final : mount_host
{
  void change_tree(const std::function<void()>& f) override { f(); }
};

direct_host& the_direct_host()
{
  static direct_host h;
  return h;
}

// The servers of this binary, by processor: how a host of the same program
// finds the server of a processor it built. The message thread.
std::mutex& registry_mutex()
{
  static std::mutex m;
  return m;
}
std::map<const ::juce::AudioProcessor*, parameter_server::impl*>& registry()
{
  static std::map<const ::juce::AudioProcessor*, parameter_server::impl*> r;
  return r;
}
parameter_server::impl* find_registered(const ::juce::AudioProcessor& p)
{
  std::lock_guard lock{registry_mutex()};
  auto it = registry().find(&p);
  return it == registry().end() ? nullptr : it->second;
}
}

struct parameter_server::impl final
    : shared_threads::sender
    , ::juce::AsyncUpdater
    , ::juce::Timer
{
  // What a client sees of the processor: a node per entry, in each tree
  struct entry
  {
    kind k{};
    ::juce::AudioProcessorParameter* param{}; // a parameter of JUCE
    value_node* declared{};                   // a value node of the plugin
    ossia::val_type type{};                   // of a value node
    std::string address;
    bool writable{};
    // The value last offered to the cap (sent or held), as read: a float, an
    // int (the index of a choice) or a bool for a parameter. The send thread
    // and the message thread touch it under m_mutex.
    ossia::value offered;
  };

  // A tree that publishes the processor: the plugin's own device, or the
  // device of a host, under a node of it
  struct tree
  {
    int id{};
    ossia::net::node_base* root{};
    std::vector<ossia::net::parameter_base*> nodes; // by entry
    std::vector<std::string> created;               // the children of root it made
  };

  struct incoming
  {
    int tree{};
    int index{};
    ossia::value v;
  };

  ::juce::AudioProcessor& m_processor;
  options m_options;

  // Declared by the plugin, before it is published
  std::vector<std::unique_ptr<value_node>> m_values;
  std::vector<ossia::val_type> m_value_types;
  std::vector<std::unique_ptr<detail::trigger_base>> m_triggers;

  // While published, by its own server or a host: the send thread runs this
  // server. The message thread.
  std::shared_ptr<shared_threads> m_threads;
  bool m_published{};

  // The plugin's own server
  std::unique_ptr<ossia::net::generic_device> m_device;
  ossia::oscquery_asio::oscquery_server_protocol* m_server{};
  int m_own_tree{};
  std::string m_name;
  std::atomic<uint16_t> m_osc_port{};
  std::atomic<uint16_t> m_ws_port{};
  std::atomic<bool> m_running{};

  // A host's mount
  mount_host* m_host{};
  int m_mount_tree{};
  std::atomic<bool> m_mounted{};
  bool m_destroying{};

  // The send thread, the message thread, and the thread a tree changes on
  std::mutex m_mutex;
  std::string m_instance;
  std::vector<entry> m_entries;
  std::vector<detail::trigger_base*> m_published_triggers;
  std::vector<std::string> m_trigger_addresses;
  std::vector<tree> m_trees;
  int m_next_tree{};
  ossia::rate_cap<ossia::value> m_cap{0};

  // What clients wrote, from the network threads to the message thread
  std::mutex m_incoming_mutex;
  std::vector<incoming> m_incoming;

  impl(::juce::AudioProcessor& p, options o)
      : m_processor{p}
      , m_options{std::move(o)}
      , m_instance{::juce::Uuid{}.toString().toLowerCase().toStdString()}
  {
    {
      std::lock_guard lock{registry_mutex()};
      registry()[&m_processor] = this;
    }
    if(m_options.start_when_used && may_run_own())
      startTimer(100);
  }

  ~impl() override
  {
    m_destroying = true;
    {
      std::lock_guard lock{registry_mutex()};
      if(auto it = registry().find(&m_processor); it != registry().end() && it->second == this)
        registry().erase(it);
    }
    stopTimer();
    unmount();
    stop();
    cancelPendingUpdate();
  }

  // Whether the plugin's own server may run now
  bool may_run_own() const noexcept
  {
    switch(m_options.publish_mode)
    {
      case publish::no:
        return false;
      case publish::automatic:
        return !m_mounted;
      case publish::yes:
        break;
    }
    return true;
  }

  publisher who() const noexcept
  {
    const bool own = m_running, host = m_mounted;
    if(own && host)
      return publisher::plugin_and_host;
    if(own)
      return publisher::plugin;
    if(host)
      return publisher::host;
    return publisher::none;
  }

  int dropped_total() const noexcept
  {
    std::uint64_t n = 0;
    for(auto* t : m_published_triggers)
      n += t->dropped();
    return int(std::min<std::uint64_t>(n, std::uint64_t(std::numeric_limits<int>::max())));
  }

  // Choice 3 of the PRD: nothing at construction, nor while a host scans the
  // plugin; the server starts at the first prepareToPlay, or when the editor
  // opens.
  void timerCallback() override
  {
    if(m_running || !may_run_own())
    {
      stopTimer();
      return;
    }
    if(m_processor.getSampleRate() > 0. || m_processor.getActiveEditor() != nullptr)
    {
      stopTimer();
      try
      {
        start();
      }
      catch(const std::exception& e)
      {
        ::juce::Logger::writeToLog(::juce::String{"ossia-juce: the server did not start: "} + e.what());
      }
    }
  }

  // The value of an entry, as the module keeps it. Under m_mutex.
  ossia::value read(const entry& e) const
  {
    switch(e.k)
    {
      case kind::floating:
        return static_cast<::juce::AudioParameterFloat*>(e.param)->get();
      case kind::integer:
        return static_cast<::juce::AudioParameterInt*>(e.param)->get();
      case kind::boolean:
        return static_cast<::juce::AudioParameterBool*>(e.param)->get();
      case kind::choice:
        return static_cast<::juce::AudioParameterChoice*>(e.param)->getIndex();
      case kind::normalised:
        return e.param->getValue();
      case kind::declared:
        return to_ossia(e.declared->get(), e.type);
      case kind::meta_instance:
        return m_instance;
      case kind::meta_publisher:
        return std::string{publisher_name(who())};
      case kind::meta_dropped:
        return dropped_total();
    }
    return {};
  }

  // The value clients see: the name of a choice
  static ossia::value to_published(const entry& e, const ossia::value& v)
  {
    if(e.k == kind::choice)
    {
      auto& c = *static_cast<::juce::AudioParameterChoice*>(e.param);
      const int i = ossia::convert<int>(v);
      if(i >= 0 && i < c.choices.size())
        return c.choices[i].toStdString();
      return std::string{};
    }
    return v;
  }

  // A value a client wrote, as the module keeps it (the index of a choice),
  // and as a normalised value for JUCE; nullopt when it means nothing
  static std::optional<std::pair<ossia::value, float>>
  from_client(const entry& e, const ossia::value& v)
  {
    switch(e.k)
    {
      case kind::floating: {
        auto& f = *static_cast<::juce::AudioParameterFloat*>(e.param);
        const float x = ossia::convert<float>(v);
        return std::pair{ossia::value{x}, f.convertTo0to1(x)};
      }
      case kind::integer: {
        auto& f = *static_cast<::juce::AudioParameterInt*>(e.param);
        const int x = ossia::convert<int>(v);
        return std::pair{ossia::value{x}, f.convertTo0to1(float(x))};
      }
      case kind::boolean: {
        const bool x = ossia::convert<bool>(v);
        return std::pair{ossia::value{x}, x ? 1.f : 0.f};
      }
      case kind::choice: {
        auto& c = *static_cast<::juce::AudioParameterChoice*>(e.param);
        const auto name = ossia::convert<std::string>(v);
        const int i = c.choices.indexOf(::juce::String{name});
        if(i < 0)
          return std::nullopt;
        return std::pair{ossia::value{i}, c.convertTo0to1(float(i))};
      }
      case kind::normalised: {
        const float x = std::clamp(ossia::convert<float>(v), 0.f, 1.f);
        return std::pair{ossia::value{x}, x};
      }
      case kind::declared:
        return std::pair{v.get_type() == e.type ? v : ossia::convert(v, e.type), 0.f};
      default:
        return std::nullopt;
    }
  }

  // Two values of an entry, as the module keeps them, that clients would take
  // for the same: a float that went through the normalised value of JUCE and
  // back may differ from the one written by a few ulps
  static bool same(const entry& e, const ossia::value& a, const ossia::value& b)
  {
    if(e.k != kind::floating && e.k != kind::normalised)
      return a == b;
    if(a.get_type() != ossia::val_type::FLOAT || b.get_type() != ossia::val_type::FLOAT)
      return false;
    float length = 1.f;
    if(e.k == kind::floating)
    {
      auto& r = static_cast<::juce::AudioParameterFloat*>(e.param)->range;
      length = std::abs(r.end - r.start);
    }
    return std::abs(*a.target<float>() - *b.target<float>()) <= 1e-6f * std::max(length, 1.f);
  }

  // The entries: the parameters, the value nodes, the nodes of the module;
  // and the addresses of the triggers. Under m_mutex.
  void build_entries()
  {
    std::set<std::string> used{reserved};
    auto take = [&](std::string address) {
      address = outside_reserved(std::move(address));
      const std::string base = address;
      // Two IDs that differ only by a character an address cannot hold
      for(int n = 2; used.count(address); n++)
        address = base + "_" + std::to_string(n);
      used.insert(address);
      return address;
    };

    m_entries.clear();
    m_published_triggers.clear();
    m_trigger_addresses.clear();
    const auto& params = m_processor.getParameters();
    m_entries.reserve(std::size_t(params.size()) + m_values.size() + 3);
    for(int index = 0; index < params.size(); index++)
    {
      auto* p = params[index];
      std::string address;
      if(auto* hosted = dynamic_cast<::juce::HostedAudioProcessorParameter*>(p))
        address = address_of(hosted->getParameterID());
      if(address.empty())
        address = "param_" + std::to_string(index);

      entry e;
      e.k = kind_of(*p);
      e.param = p;
      e.address = take(std::move(address));
      e.writable = !is_meter(*p);
      m_entries.push_back(std::move(e));
    }
    for(std::size_t i = 0; i < m_values.size(); i++)
    {
      auto& n = *m_values[i];
      std::string address = address_of(::juce::String{access_to::path(n)});
      if(address.empty())
        address = "value_" + std::to_string(i);
      entry e;
      e.k = kind::declared;
      e.declared = &n;
      e.type = m_value_types[i];
      e.address = take(std::move(address));
      e.writable = access_to::access_of(n) != access::read;
      m_entries.push_back(std::move(e));
    }
    for(auto [k, name] : {std::pair{kind::meta_instance, "instance"},
                          std::pair{kind::meta_publisher, "publisher"},
                          std::pair{kind::meta_dropped, "dropped"}})
    {
      entry e;
      e.k = k;
      e.address = std::string{reserved} + "/" + name;
      m_entries.push_back(std::move(e));
    }
    for(std::size_t i = 0; i < m_triggers.size(); i++)
    {
      std::string address = address_of(::juce::String{access_to::path(*m_triggers[i])});
      if(address.empty())
        address = "trigger_" + std::to_string(i);
      m_published_triggers.push_back(m_triggers[i].get());
      m_trigger_addresses.push_back(take(std::move(address)));
    }
    for(auto& e : m_entries)
      e.offered = read(e);
    m_cap.resize(int(m_entries.size()));
  }

  ossia::net::parameter_base*
  make_parameter(ossia::net::node_base& root, const entry& e, int tree_id, int index)
  {
    auto& node = ossia::net::create_node(root, e.address);
    ossia::net::parameter_base* param{};
    switch(e.k)
    {
      case kind::floating: {
        auto& f = *static_cast<::juce::AudioParameterFloat*>(e.param);
        param = node.create_parameter(ossia::val_type::FLOAT);
        param->set_domain(ossia::make_domain(f.range.start, f.range.end));
        param->set_bounding(ossia::bounding_mode::CLIP);
        if(auto u = unit_of(e.param->getLabel()))
          param->set_unit(*u);
        break;
      }
      case kind::integer: {
        auto& f = *static_cast<::juce::AudioParameterInt*>(e.param);
        param = node.create_parameter(ossia::val_type::INT);
        param->set_domain(ossia::make_domain(f.getRange().getStart(), f.getRange().getEnd()));
        param->set_bounding(ossia::bounding_mode::CLIP);
        break;
      }
      case kind::boolean:
        param = node.create_parameter(ossia::val_type::BOOL);
        break;
      case kind::choice: {
        auto& c = *static_cast<::juce::AudioParameterChoice*>(e.param);
        param = node.create_parameter(ossia::val_type::STRING);
        std::vector<std::string> names;
        for(const auto& s : c.choices)
          names.push_back(s.toStdString());
        param->set_domain(ossia::make_domain(std::move(names)));
        break;
      }
      case kind::normalised:
        param = node.create_parameter(ossia::val_type::FLOAT);
        param->set_domain(ossia::make_domain(0.f, 1.f));
        param->set_bounding(ossia::bounding_mode::CLIP);
        break;
      case kind::declared: {
        param = node.create_parameter(e.type);
        const auto& info = access_to::info(*e.declared);
        if(info.min && info.max)
        {
          if(e.type == ossia::val_type::FLOAT)
          {
            param->set_domain(ossia::make_domain(*info.min, *info.max));
            param->set_bounding(ossia::bounding_mode::CLIP);
          }
          else if(e.type == ossia::val_type::INT)
          {
            param->set_domain(ossia::make_domain(int(*info.min), int(*info.max)));
            param->set_bounding(ossia::bounding_mode::CLIP);
          }
        }
        if(e.type == ossia::val_type::STRING && !info.values.empty())
          param->set_domain(ossia::make_domain(info.values));
        if(!info.description.empty())
          ossia::net::set_description(node, info.description.c_str());
        break;
      }
      case kind::meta_instance:
        param = node.create_parameter(ossia::val_type::STRING);
        ossia::net::set_description(node, "The ID of this instance, kept in its state");
        break;
      case kind::meta_publisher:
        param = node.create_parameter(ossia::val_type::STRING);
        param->set_domain(ossia::make_domain(std::vector<std::string>{"none", "plugin", "host", "plugin+host"}));
        ossia::net::set_description(node, "Who publishes this instance");
        break;
      case kind::meta_dropped:
        param = node.create_parameter(ossia::val_type::INT);
        ossia::net::set_description(node, "Triggers dropped since the instance was built: a full queue");
        break;
    }

    if(is_parameter(e.k))
    {
      param->set_access(e.writable ? ossia::access_mode::BI : ossia::access_mode::GET);
      ossia::net::set_description(node, e.param->getName(1024).toStdString().c_str());
    }
    else if(e.k == kind::declared)
    {
      switch(access_to::access_of(*e.declared))
      {
        case access::read:
          param->set_access(ossia::access_mode::GET);
          break;
        case access::write:
          param->set_access(ossia::access_mode::SET);
          break;
        case access::read_write:
          param->set_access(ossia::access_mode::BI);
          break;
      }
    }
    else
    {
      param->set_access(ossia::access_mode::GET);
    }
    param->set_value_quiet(to_published(e, e.offered));

    // A value a client wrote, applied by the server on the network thread
    if(!is_meta(e.k))
      param->add_callback([this, tree_id, index](const ossia::value& v) { on_client_value(tree_id, index, v); });
    return param;
  }

  static void
  make_trigger(ossia::net::node_base& root, detail::trigger_base& t, const std::string& address)
  {
    auto& node = ossia::net::create_node(root, address);
    ossia::val_type type{};
    switch(access_to::arity(t))
    {
      case 0:
        type = ossia::val_type::IMPULSE;
        break;
      case 1:
        type = ossia::val_type::FLOAT;
        break;
      case 2:
        type = ossia::val_type::VEC2F;
        break;
      case 3:
        type = ossia::val_type::VEC3F;
        break;
      default:
        type = ossia::val_type::VEC4F;
        break;
    }
    auto* param = node.create_parameter(type);
    param->set_access(ossia::access_mode::SET);
    // Each message written is a trigger, pushed by the network thread that
    // received it: nothing waits, nothing is merged
    param->add_callback([&t](const ossia::value& v) {
      float f[4]{};
      const int n = floats_of(v, f);
      t.push(f, n);
    });
  }

  // A tree of the processor under root. On the thread the tree changes on.
  int create_tree(ossia::net::node_base& root)
  {
    std::lock_guard lock{m_mutex};
    tree t;
    t.id = ++m_next_tree;
    t.root = &root;
    std::set<std::string> tops;
    auto top_of = [](const std::string& a) { return a.substr(0, a.find('/')); };
    try
    {
      for(int i = 0; i < int(m_entries.size()); i++)
      {
        auto& e = m_entries[std::size_t(i)];
        tops.insert(top_of(e.address));
        t.nodes.push_back(make_parameter(root, e, t.id, i));
      }
      for(std::size_t i = 0; i < m_published_triggers.size(); i++)
      {
        tops.insert(top_of(m_trigger_addresses[i]));
        make_trigger(root, *m_published_triggers[i], m_trigger_addresses[i]);
      }
    }
    catch(...)
    {
      for(auto& name : tops)
        root.remove_child(name);
      throw;
    }
    t.created.assign(tops.begin(), tops.end());
    m_trees.push_back(std::move(t));
    return m_trees.back().id;
  }

  // Takes a tree out: the send thread and the message thread no longer touch
  // its nodes. Under m_mutex.
  std::optional<tree> take_tree(int id)
  {
    for(auto it = m_trees.begin(); it != m_trees.end(); ++it)
    {
      if(it->id == id)
      {
        tree t = std::move(*it);
        m_trees.erase(it);
        return t;
      }
    }
    return std::nullopt;
  }

  tree* find_tree(int id)
  {
    for(auto& t : m_trees)
      if(t.id == id)
        return &t;
    return nullptr;
  }

  // Under m_mutex
  void push_to(tree& t, int i, const ossia::value& v)
  {
    auto* node = t.nodes[std::size_t(i)];
    node->set_value_quiet(to_published(m_entries[std::size_t(i)], v));
    node->push_value();
  }
  void send_all(int i, const ossia::value& v)
  {
    for(auto& t : m_trees)
      push_to(t, i, v);
  }

  // The first tree: the entries are built, the send thread runs this server
  void prepare_publish()
  {
    if(m_published)
      return;
    m_threads = shared_threads::acquire();
    {
      std::lock_guard lock{m_mutex};
      build_entries();
    }
    m_threads->add(*this);
    m_published = true;
  }

  // No tree left: the send thread no longer runs this server
  void release_if_unpublished()
  {
    if(!m_published)
      return;
    {
      std::lock_guard lock{m_mutex};
      if(!m_trees.empty())
        return;
    }
    m_threads->remove(*this);
    {
      std::lock_guard lock{m_mutex};
      m_entries.clear();
      m_published_triggers.clear();
      m_trigger_addresses.clear();
      m_cap.resize(0);
    }
    {
      std::lock_guard lock{m_incoming_mutex};
      m_incoming.clear();
    }
    m_published = false;
    m_threads.reset();
  }

  // The nodes of the module that changed leave at once: who publishes, the
  // instance ID
  void refresh_now()
  {
    std::lock_guard lock{m_mutex};
    for(int i = 0; i < int(m_entries.size()); i++)
    {
      auto& e = m_entries[std::size_t(i)];
      if(!is_meta(e.k))
        continue;
      auto v = read(e);
      if(v != e.offered)
      {
        e.offered = v;
        m_cap.reset(i);
        send_all(i, v);
      }
    }
  }

  void start()
  {
    JUCE_ASSERT_MESSAGE_THREAD
    if(m_running || !may_run_own())
      return;

    prepare_publish();
    std::string base = m_options.name.empty() ? m_processor.getName().toStdString() : m_options.name;
    if(base.empty())
      base = "JUCE";
    m_name = names_in_use::take(base);

    try
    {
      auto multiplex = std::make_unique<ossia::net::multiplex_protocol>();
      auto& mp = *multiplex;
      m_device = std::make_unique<ossia::net::generic_device>(std::move(multiplex), m_name);
      m_device->set_echo(true);
      m_own_tree = create_tree(m_device->get_root_node());

      auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
          m_threads->context(), m_options.osc_port, m_options.ws_port);
      m_server = server.get();
      mp.expose_to(std::move(server));
      m_osc_port = uint16_t(m_server->get_osc_port());
      m_ws_port = uint16_t(m_server->get_ws_port());
    }
    catch(...)
    {
      {
        std::lock_guard lock{m_mutex};
        take_tree(m_own_tree);
      }
      m_own_tree = 0;
      m_server = nullptr;
      m_device.reset();
      names_in_use::give_back(m_name);
      m_name.clear();
      release_if_unpublished();
      throw;
    }

    m_running = true;
    refresh_now();
  }

  void stop()
  {
    if(!m_running)
      return;
    m_running = false;
    // From here on the send thread no longer pushes into the plugin's device
    {
      std::lock_guard lock{m_mutex};
      take_tree(m_own_tree);
    }
    m_own_tree = 0;
    // Closes the sockets: no value of a client is received once it returns
    m_device.reset();
    m_server = nullptr;
    names_in_use::give_back(m_name);
    m_name.clear();
    m_osc_port = 0;
    m_ws_port = 0;
    release_if_unpublished();
    if(!m_destroying)
      refresh_now();
  }

  bool mount(ossia::net::node_base& under, mount_host& host)
  {
    JUCE_ASSERT_MESSAGE_THREAD
    if(m_host)
      return false;
    prepare_publish();
    int id{};
    try
    {
      host.change_tree([&] { id = create_tree(under); });
    }
    catch(...)
    {
      release_if_unpublished();
      throw;
    }
    m_host = &host;
    m_mount_tree = id;
    m_mounted = true;
    // Auto: the host publishes the plugin, its own server does not
    if(m_options.publish_mode == publish::automatic)
    {
      stopTimer();
      stop();
    }
    refresh_now();
    return true;
  }

  void unmount()
  {
    if(!m_host)
      return;
    std::optional<tree> t;
    {
      std::lock_guard lock{m_mutex};
      t = take_tree(m_mount_tree);
    }
    auto* host = m_host;
    m_host = nullptr;
    m_mount_tree = 0;
    m_mounted = false;
    if(t)
    {
      host->change_tree([&] {
        for(auto& name : t->created)
          t->root->remove_child(name);
      });
    }
    release_if_unpublished();
    host->unmounted(m_processor);
    if(!m_destroying)
    {
      refresh_now();
      // Auto: the plugin publishes again when it is used
      if(m_options.start_when_used && may_run_own() && !m_running)
        startTimer(100);
    }
  }

  // The send thread, every tick: what changed goes through the cap
  void tick(std::int64_t now) override
  {
    std::lock_guard lock{m_mutex};
    auto send = [this](int i, const ossia::value& v) { send_all(i, v); };
    for(int i = 0; i < int(m_entries.size()); i++)
    {
      auto& e = m_entries[std::size_t(i)];
      auto v = read(e);
      if(v != e.offered)
      {
        e.offered = v;
        m_cap.offer(i, std::move(v), now, send);
      }
    }
    m_cap.due(now, send);
  }

  // A network thread: a server applied a value a client wrote
  void on_client_value(int tree_id, int index, const ossia::value& v)
  {
    {
      std::lock_guard lock{m_incoming_mutex};
      m_incoming.push_back({tree_id, index, v});
    }
    triggerAsyncUpdate();
  }

  // Under m_mutex, after a value written by a client was applied to entry i.
  // The writer's server already sent the value written to its other clients
  // (R1); the other trees have not seen it, it goes to them at once. What the
  // writer's clients hold is the value of its node: nothing more leaves if the
  // entry holds it too. If it took another one (an int rounded, a value out of
  // its range), that one leaves for every client, the writer included (R2). A
  // local value held by the cap is older than this write: it is dropped.
  void settle(int i, int writer)
  {
    auto& e = m_entries[std::size_t(i)];
    const auto now = read(e);
    std::optional<std::pair<ossia::value, float>> held;
    if(auto* t = find_tree(writer))
      held = from_client(e, t->nodes[std::size_t(i)]->value());
    for(auto& t : m_trees)
      if(t.id != writer)
        push_to(t, i, now);
    m_cap.reset(i);
    if(held && same(e, now, held->first))
      e.offered = now;
    else
      e.offered = held ? held->first : ossia::value{};
  }

  // The message thread: each value written is applied, a parameter as a
  // gesture; of several values written to an entry since the last time, the
  // last one
  void handleAsyncUpdate() override
  {
    std::vector<incoming> received;
    {
      std::lock_guard lock{m_incoming_mutex};
      received.swap(m_incoming);
    }
    if(received.empty())
      return;

    std::vector<int> order;
    std::map<int, std::pair<int, ossia::value>> last;
    for(auto& w : received)
    {
      if(!last.count(w.index))
        order.push_back(w.index);
      last[w.index] = std::pair{w.tree, std::move(w.v)};
    }

    // The callbacks of the plugin run once the lock is released: they may
    // call set(), or anything else of the server
    std::vector<std::pair<const std::function<void(const value&)>*, value>> callbacks;
    {
      std::lock_guard lock{m_mutex};
      for(int i : order)
      {
        if(i < 0 || i >= int(m_entries.size()))
          continue;
        auto& e = m_entries[std::size_t(i)];
        auto& [writer, v] = last[i];
        if(!e.writable)
        {
          // A node clients may not write, pushed by a host's own code: its
          // value goes back to the one the plugin holds
          settle(i, writer);
          continue;
        }
        auto written = from_client(e, v);
        if(!written)
          continue;
        if(e.k == kind::declared)
        {
          auto stored = from_ossia(written->first, e.type);
          access_to::store(*e.declared, stored);
          if(const auto& f = access_to::on_write(*e.declared))
            callbacks.emplace_back(&f, std::move(stored));
        }
        else
        {
          e.param->beginChangeGesture();
          e.param->setValueNotifyingHost(written->second);
          e.param->endChangeGesture();
        }
        settle(i, writer);
      }
    }
    for(auto& [f, v] : callbacks)
      (*f)(v);
  }
};

parameter_server::parameter_server(::juce::AudioProcessor& processor, options opts)
    : m_impl{std::make_unique<impl>(processor, std::move(opts))}
{
}

parameter_server::~parameter_server() = default;

value_node& parameter_server::add_value(
    std::string path, value initial, access a, std::function<void(const value&)> on_write,
    node_info info)
{
  const auto type = type_of(initial);
  auto n = access_to::make_value(std::move(path), std::move(initial), a, std::move(on_write), std::move(info));
  auto& r = *n;
  m_impl->m_values.push_back(std::move(n));
  m_impl->m_value_types.push_back(type);
  return r;
}

void parameter_server::add_trigger_base(std::unique_ptr<detail::trigger_base> t)
{
  m_impl->m_triggers.push_back(std::move(t));
}

void parameter_server::start()
{
  m_impl->start();
}

void parameter_server::stop()
{
  m_impl->stop();
}

bool parameter_server::running() const noexcept
{
  return m_impl->m_running;
}

void parameter_server::set_options(options opts)
{
  auto& d = *m_impl;
  const auto& o = d.m_options;
  const bool restart = o.name != opts.name || o.osc_port != opts.osc_port
                       || o.ws_port != opts.ws_port || o.start_when_used != opts.start_when_used;
  if(!restart && o.publish_mode == opts.publish_mode)
    return;
  if(!restart)
  {
    // The publish mode alone: the server keeps its ports if it may run
    d.m_options.publish_mode = opts.publish_mode;
    if(d.m_running && !d.may_run_own())
      d.stop();
    else if(!d.m_running && d.m_options.start_when_used && d.may_run_own())
      d.startTimer(100);
    d.refresh_now();
    return;
  }
  const bool was_running = d.m_running;
  d.stop();
  d.m_options = std::move(opts);
  if(was_running && d.may_run_own())
    d.start();
  else if(d.m_options.start_when_used && d.may_run_own())
    d.startTimer(100);
  else
    d.stopTimer();
}

const options& parameter_server::get_options() const noexcept
{
  return m_impl->m_options;
}

void parameter_server::save_state(::juce::ValueTree& state) const
{
  const ::juce::Identifier tag{reserved};
  auto child = state.getChildWithName(tag);
  if(!child.isValid())
  {
    child = ::juce::ValueTree{tag};
    state.appendChild(child, nullptr);
  }
  const auto& o = m_impl->m_options;
  child.setProperty("instance", ::juce::String{instance_id()}, nullptr);
  child.setProperty("publish", ::juce::String{publish_name(o.publish_mode)}, nullptr);
  child.setProperty("name", ::juce::String{o.name}, nullptr);
  child.setProperty("oscPort", int(o.osc_port), nullptr);
  child.setProperty("wsPort", int(o.ws_port), nullptr);
}

void parameter_server::restore_state(const ::juce::ValueTree& state)
{
  auto child = state.getChildWithName(::juce::Identifier{reserved});
  if(!child.isValid())
    return;
  auto& d = *m_impl;

  // The ID of the state, unless another instance of this binary has it: a
  // track duplicated in a DAW copies the state, the copy keeps its own ID
  if(auto id = instance_from(child.getProperty("instance").toString()); !id.empty())
  {
    bool in_use = false;
    {
      std::lock_guard lock{registry_mutex()};
      for(auto& [p, other] : registry())
        if(other != &d && other->m_instance == id)
          in_use = true;
    }
    if(!in_use)
    {
      std::lock_guard lock{d.m_mutex};
      d.m_instance = std::move(id);
    }
  }

  auto o = d.m_options;
  o.publish_mode = publish_from(child.getProperty("publish").toString());
  o.name = child.getProperty("name").toString().toStdString();
  o.osc_port = uint16_t(int(child.getProperty("oscPort", 0)));
  o.ws_port = uint16_t(int(child.getProperty("wsPort", 0)));
  set_options(std::move(o));
  d.refresh_now();
}

std::string parameter_server::instance_id() const
{
  std::lock_guard lock{m_impl->m_mutex};
  return m_impl->m_instance;
}

publisher parameter_server::who_publishes() const noexcept
{
  return m_impl->who();
}

std::string parameter_server::name() const
{
  return m_impl->m_name;
}

uint16_t parameter_server::osc_port() const noexcept
{
  return m_impl->m_osc_port;
}

uint16_t parameter_server::ws_port() const noexcept
{
  return m_impl->m_ws_port;
}

bool mount(::juce::AudioProcessor& processor, ossia::net::node_base& under)
{
  auto* s = find_registered(processor);
  if(!s)
    return false;
  return s->mount(under, the_direct_host());
}

void unmount(::juce::AudioProcessor& processor)
{
  if(auto* s = find_registered(processor))
    s->unmount();
}

struct graph_server::impl final : mount_host
{
  options m_options;
  std::unique_ptr<ossia::net::generic_device> m_device;
  ossia::net::multiplex_protocol* m_mp{};
  std::shared_ptr<shared_threads> m_threads;
  ossia::oscquery_asio::oscquery_server_protocol* m_server{};
  std::string m_name;
  std::atomic<uint16_t> m_osc_port{};
  std::atomic<uint16_t> m_ws_port{};
  std::atomic<bool> m_running{};
  // What it mounted: the name of the node of each processor
  std::map<const ::juce::AudioProcessor*, std::string> m_mounted;

  explicit impl(options o)
      : m_options{std::move(o)}
  {
    auto multiplex = std::make_unique<ossia::net::multiplex_protocol>();
    m_mp = multiplex.get();
    m_device = std::make_unique<ossia::net::generic_device>(std::move(multiplex), base_name());
    m_device->set_echo(true);
  }

  ~impl() override
  {
    std::vector<const ::juce::AudioProcessor*> mounted;
    for(auto& [p, name] : m_mounted)
      mounted.push_back(p);
    for(auto* p : mounted)
      remove(*p);
    stop();
    m_device.reset();
  }

  std::string base_name() const
  {
    return m_options.name.empty() ? std::string{"ossia-juce host"} : m_options.name;
  }

  // While the server runs, the tree changes on its network thread, between
  // two requests of clients
  void change_tree(const std::function<void()>& f) override
  {
    if(m_running)
      m_threads->run_on_network(f);
    else
      f();
  }

  void unmounted(const ::juce::AudioProcessor& p) override
  {
    auto it = m_mounted.find(&p);
    if(it == m_mounted.end())
      return;
    const auto name = it->second;
    m_mounted.erase(it);
    change_tree([&] { m_device->get_root_node().remove_child(name); });
  }

  bool taken(const std::string& name) const
  {
    for(auto& [p, n] : m_mounted)
      if(n == name)
        return true;
    return false;
  }

  std::string add(::juce::AudioProcessor& p, std::string name)
  {
    JUCE_ASSERT_MESSAGE_THREAD
    if(auto it = m_mounted.find(&p); it != m_mounted.end())
      return "/" + it->second;
    auto* s = find_registered(p);
    if(!s)
      return {};

    std::string base = address_of(::juce::String{name});
    std::replace(base.begin(), base.end(), '/', '_');
    if(base.empty())
      base = "node";
    std::string n = base;
    for(int k = 2; taken(n); k++)
      n = base + "_" + std::to_string(k);

    ossia::net::node_base* under{};
    change_tree([&] { under = &ossia::net::create_node(m_device->get_root_node(), n); });
    n = under->get_name();
    m_mounted[&p] = n;
    bool ok = false;
    try
    {
      ok = s->mount(*under, *this);
    }
    catch(...)
    {
      ok = false;
    }
    if(!ok)
    {
      m_mounted.erase(&p);
      change_tree([&] { m_device->get_root_node().remove_child(n); });
      return {};
    }
    return "/" + n;
  }

  void remove(const ::juce::AudioProcessor& p)
  {
    JUCE_ASSERT_MESSAGE_THREAD
    if(!m_mounted.count(&p))
      return;
    if(auto* s = find_registered(p); s && s->m_host == this)
      s->unmount(); // calls unmounted()
    else
      unmounted(p);
  }

  void start()
  {
    JUCE_ASSERT_MESSAGE_THREAD
    if(m_running)
      return;
    m_threads = shared_threads::acquire();
    m_name = names_in_use::take(base_name());
    try
    {
      m_device->set_name(m_name);
      auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
          m_threads->context(), m_options.osc_port, m_options.ws_port);
      m_server = server.get();
      m_mp->expose_to(std::move(server));
      m_osc_port = uint16_t(m_server->get_osc_port());
      m_ws_port = uint16_t(m_server->get_ws_port());
    }
    catch(...)
    {
      m_server = nullptr;
      names_in_use::give_back(m_name);
      m_name.clear();
      m_threads.reset();
      throw;
    }
    m_running = true;
  }

  void stop()
  {
    if(!m_running)
      return;
    // Closes the sockets; then what the server still had queued on the
    // network thread runs before the tree changes elsewhere
    m_mp->stop_expose_to(*m_server);
    m_server = nullptr;
    m_threads->run_on_network([] { });
    m_running = false;
    names_in_use::give_back(m_name);
    m_name.clear();
    m_osc_port = 0;
    m_ws_port = 0;
    m_threads.reset();
  }
};

graph_server::graph_server(options opts)
    : m_impl{std::make_unique<impl>(std::move(opts))}
{
}

graph_server::~graph_server() = default;

void graph_server::start()
{
  m_impl->start();
}

void graph_server::stop()
{
  m_impl->stop();
}

bool graph_server::running() const noexcept
{
  return m_impl->m_running;
}

std::string graph_server::add(::juce::AudioProcessor& processor, std::string name)
{
  return m_impl->add(processor, std::move(name));
}

void graph_server::remove(::juce::AudioProcessor& processor)
{
  m_impl->remove(processor);
}

std::string graph_server::name() const
{
  return m_impl->m_name;
}

uint16_t graph_server::osc_port() const noexcept
{
  return m_impl->m_osc_port;
}

uint16_t graph_server::ws_port() const noexcept
{
  return m_impl->m_ws_port;
}
}
