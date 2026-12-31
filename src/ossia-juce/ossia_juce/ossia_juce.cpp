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
#include <ossia/network/base/bundle.hpp>
#include <ossia/network/base/message_origin_identifier.hpp>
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

#include <boost/asio/error.hpp>
#include <boost/asio/post.hpp>
#include <boost/system/system_error.hpp>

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
#include <string_view>
#include <thread>
#include <unordered_map>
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
  static bool listened(const trigger_base& t) { return t.m_listened; }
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
    case 6:
      return ossia::val_type::LIST;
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
    case 6: {
      std::vector<ossia::value> l;
      for(const auto& s : std::get<6>(v))
        l.emplace_back(s);
      r = std::move(l);
      break;
    }
    default:
      return {};
  }
  if(r.get_type() != t)
    r = ossia::convert(r, t);
  return r;
}

// Whether a node declared with that initial value is a list of strings
bool holds_strings(const value& v)
{
  return v.index() == 6;
}

// The elements of a list, or of the array a client wrote as one argument
std::vector<ossia::value> elements_of(const ossia::value& v)
{
  auto l = ossia::convert<std::vector<ossia::value>>(v);
  if(l.size() == 1)
    if(auto* inner = l[0].target<std::vector<ossia::value>>())
      return std::vector<ossia::value>(*inner);
  return l;
}

std::vector<std::string> strings_of(const std::vector<ossia::value>& l)
{
  std::vector<std::string> r;
  r.reserve(l.size());
  for(const auto& x : l)
    r.push_back(ossia::convert<std::string>(x));
  return r;
}

// What a client wrote, by its own type
value as_written(const ossia::value& v)
{
  auto floats = [](const auto& a) { return std::vector<float>(a.begin(), a.end()); };
  switch(v.get_type())
  {
    case ossia::val_type::FLOAT:
      return *v.target<float>();
    case ossia::val_type::INT:
      return *v.target<int>();
    case ossia::val_type::BOOL:
      return *v.target<bool>();
    case ossia::val_type::STRING:
      return *v.target<std::string>();
    case ossia::val_type::VEC2F:
      return floats(*v.target<ossia::vec2f>());
    case ossia::val_type::VEC3F:
      return floats(*v.target<ossia::vec3f>());
    case ossia::val_type::VEC4F:
      return floats(*v.target<ossia::vec4f>());
    case ossia::val_type::LIST: {
      const auto l = elements_of(v);
      std::vector<float> f;
      for(const auto& x : l)
      {
        if(auto* a = x.target<float>())
          f.push_back(*a);
        else if(auto* i = x.target<int>())
          f.push_back(float(*i));
        else
          return strings_of(l);
      }
      return f;
    }
    default:
      return {};
  }
}

// A value of ossia, as the plugin receives it for a node of type t; strings:
// the node is a list of strings
value from_ossia(const ossia::value& v, ossia::val_type t, bool strings = false)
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
      const auto l = elements_of(v);
      if(strings)
        return strings_of(l);
      std::vector<float> r;
      for(const auto& x : l)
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

// RANGE, VALS and DESCRIPTION of a node declared with a node_info
void describe(
    ossia::net::node_base& node, ossia::net::parameter_base& param, ossia::val_type type,
    const node_info& info)
{
  if(info.min && info.max)
  {
    if(type == ossia::val_type::FLOAT)
    {
      param.set_domain(ossia::make_domain(*info.min, *info.max));
      param.set_bounding(ossia::bounding_mode::CLIP);
    }
    else if(type == ossia::val_type::INT)
    {
      param.set_domain(ossia::make_domain(int(*info.min), int(*info.max)));
      param.set_bounding(ossia::bounding_mode::CLIP);
    }
  }
  if(type == ossia::val_type::STRING && !info.values.empty())
    param.set_domain(ossia::make_domain(info.values));
  if(!info.description.empty())
    ossia::net::set_description(node, info.description.c_str());
}

ossia::access_mode access_mode_of(access a) noexcept
{
  switch(a)
  {
    case access::read:
      return ossia::access_mode::GET;
    case access::write:
      return ossia::access_mode::SET;
    case access::read_write:
      break;
  }
  return ossia::access_mode::BI;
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

// What start() throws when a port cannot be listened on: one line a host can
// show. That of libossia carries the text of the system, which on Windows does
// not say that the port is in use, and the source line of Boost.
[[noreturn]] void rethrow_start_error(const options& o)
{
  try
  {
    throw;
  }
  catch(const boost::system::system_error& e)
  {
    const auto& ec = e.code();
    bool held = ec == boost::asio::error::address_in_use;
#if defined(_WIN32)
    // The port of a server that asked for its exclusive use, or one that
    // Windows keeps
    held = held || ec == boost::asio::error::access_denied;
#endif
    if(!held)
      throw;
    const bool ws = std::string_view{e.what()}.find("WebSocket") != std::string_view::npos;
    throw std::runtime_error{
        "port " + std::to_string(ws ? o.ws_port : o.osc_port)
        + (ws ? " (WebSocket and HTTP)" : " (OSC)")
        + " is in use by another server or program"};
  }
}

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

// A node of a processor mounted with a hook, as its host sees it
struct hooked_node
{
  ossia::net::parameter_base* param{};
  bool trigger{};  // its writes are triggers
  bool writable{}; // clients may write it: their writes go to the hook
  bool strings{};  // a list of strings
};

// Where a host's tree may change, and what the host does once a plugin left
// it
struct mount_host
{
  virtual ~mount_host() = default;
  // Runs f where the tree may change, and returns once it ran
  virtual void change_tree(const std::function<void()>& f) = 0;
  // A plugin mounted with a hook: its nodes, once built, on the thread the
  // tree changes on, before any client can write them
  virtual void hooked(const ::juce::AudioProcessor&, const std::vector<hooked_node>&) { }
  // The plugin's nodes are about to leave the tree
  virtual void leaving(const ::juce::AudioProcessor&) { }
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
    bool strings{};                           // a value node, a list of strings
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
    std::vector<ossia::net::parameter_base*> nodes;    // by entry
    std::vector<ossia::net::parameter_base*> triggers; // by published trigger
    std::vector<std::string> created;                  // the children of root it made
    // The callbacks of the module on those nodes, which use this server and
    // its triggers
    std::vector<std::pair<ossia::net::parameter_base*, ossia::net::parameter_base::callback_index>>
        callbacks;

    // Returns once none of them runs, and none will: libossia may still apply
    // to a node a message that came before the node left its tree
    void remove_callbacks()
    {
      for(auto& [param, it] : callbacks)
        param->remove_callback(it);
      callbacks.clear();
    }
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
  std::vector<bool> m_value_strings;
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
  // Mounted with a hook: the host alone writes the tree and judges what
  // clients write; the send thread reads only the nodes of the module
  std::atomic<bool> m_hooked{};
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
    // A host with a hook judges every write: no server may bypass it
    if(m_hooked)
      return false;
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
      e.strings = m_value_strings[i];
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
    apply_interval();
  }

  // Under m_mutex: options::send_interval_ms, to every entry
  void apply_interval()
  {
    const auto ns = std::int64_t(std::max(0, m_options.send_interval_ms)) * 1'000'000;
    for(int i = 0; i < m_cap.keys(); i++)
      m_cap.set_interval(i, ns);
  }

  ossia::net::parameter_base*
  make_parameter(ossia::net::node_base& root, const entry& e, tree& t, int index, bool hooked)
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
        describe(node, *param, e.type, access_to::info(*e.declared));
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

    // A value a client wrote, applied by the server on the network thread. In
    // a tree with a hook, it goes to the hook of the host instead
    if(!is_meta(e.k) && !hooked)
      t.callbacks.emplace_back(param, param->add_callback([this, id = t.id, index](const ossia::value& v) {
        on_client_value(id, index, v);
      }));
    return param;
  }

  static ossia::net::parameter_base* make_trigger(
      ossia::net::node_base& root, detail::trigger_base& t, const std::string& address, tree& in,
      bool hooked)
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
    // R20 of spec/: a call, sent on to the other clients that listen. Before
    // it can be written: a client may write while a host mounts
    ossia::net::set_listen_calls(node, access_to::listened(t));
    param->set_access(ossia::access_mode::SET);
    // Each message written is a trigger, pushed by the network thread that
    // received it: nothing waits, nothing is merged. In a tree with a hook,
    // it goes to the hook of the host instead
    if(!hooked)
    {
      in.callbacks.emplace_back(param, param->add_callback([&t](const ossia::value& v) {
        float f[4]{};
        const int n = floats_of(v, f);
        t.push(f, n);
      }));
    }
    return param;
  }

  // A tree of the processor under root. On the thread the tree changes on.
  int create_tree(ossia::net::node_base& root, bool hooked = false)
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
        t.nodes.push_back(make_parameter(root, e, t, i, hooked));
      }
      for(std::size_t i = 0; i < m_published_triggers.size(); i++)
      {
        tops.insert(top_of(m_trigger_addresses[i]));
        t.triggers.push_back(
            make_trigger(root, *m_published_triggers[i], m_trigger_addresses[i], t, hooked));
      }
    }
    catch(...)
    {
      t.remove_callbacks();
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

  // The nodes of a tree a host with a hook judges and writes: all but those
  // of the module
  std::vector<hooked_node> hooked_nodes(int id)
  {
    std::lock_guard lock{m_mutex};
    std::vector<hooked_node> r;
    auto* t = find_tree(id);
    if(!t)
      return r;
    for(std::size_t i = 0; i < m_entries.size(); i++)
      if(!is_meta(m_entries[i].k))
        r.push_back({t->nodes[i], false, m_entries[i].writable, m_entries[i].strings});
    for(auto* p : t->triggers)
      r.push_back({p, true, true, false});
    return r;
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
      rethrow_start_error(m_options);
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

  bool mount(ossia::net::node_base& under, mount_host& host, bool hooked = false)
  {
    JUCE_ASSERT_MESSAGE_THREAD
    if(m_host)
      return false;
    // Before the tree exists: the send thread never reads into it what the
    // host alone writes
    m_hooked = hooked;
    prepare_publish();
    int id{};
    try
    {
      host.change_tree([&] {
        id = create_tree(under, hooked);
        if(hooked)
          host.hooked(m_processor, hooked_nodes(id));
      });
    }
    catch(...)
    {
      m_hooked = false;
      release_if_unpublished();
      throw;
    }
    m_host = &host;
    m_mount_tree = id;
    m_mounted = true;
    if(hooked)
    {
      // A value read before the mount and held by the cap is not sent
      std::lock_guard lock{m_mutex};
      for(int i = 0; i < int(m_entries.size()); i++)
        if(!is_meta(m_entries[std::size_t(i)].k))
          m_cap.reset(i);
    }
    // Auto, or a hook: the host publishes the plugin, its own server does not
    if(m_options.publish_mode == publish::automatic || hooked)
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
    m_host->leaving(m_processor);
    std::optional<tree> t;
    {
      std::lock_guard lock{m_mutex};
      t = take_tree(m_mount_tree);
    }
    auto* host = m_host;
    m_host = nullptr;
    m_mount_tree = 0;
    m_mounted = false;
    m_hooked = false;
    if(t)
    {
      host->change_tree([&] {
        t->remove_callbacks();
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
    // A host with a hook writes the tree: only the nodes of the module are read
    const bool hooked = m_hooked;
    for(int i = 0; i < int(m_entries.size()); i++)
    {
      auto& e = m_entries[std::size_t(i)];
      if(hooked && !is_meta(e.k))
        continue;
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
  // local value held by the cap is older than this write: it is dropped. The
  // interval of the last value that left goes on: the next value of the host
  // waits for its end, as if the write had not come (R17).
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
    m_cap.drop(i);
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
          auto stored = from_ossia(written->first, e.type, e.strings);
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
  const bool strings = holds_strings(initial);
  auto n = access_to::make_value(std::move(path), std::move(initial), a, std::move(on_write), std::move(info));
  auto& r = *n;
  m_impl->m_values.push_back(std::move(n));
  m_impl->m_value_types.push_back(type);
  m_impl->m_value_strings.push_back(strings);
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
  if(o.send_interval_ms != opts.send_interval_ms)
  {
    std::lock_guard lock{d.m_mutex};
    d.m_options.send_interval_ms = opts.send_interval_ms;
    d.apply_interval();
  }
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

namespace
{
// What graph_server does with a value a client wrote, before the server sends
// it to its other clients
struct echo_interceptor
{
  virtual ~echo_interceptor() = default;
  // The network thread, once the device applied the value: true when the
  // module takes it, and the other clients do not get it now
  virtual bool intercept(
      const ossia::net::message_origin_identifier& id, const ossia::net::parameter_base& p,
      const ossia::value& v)
      = 0;
};

// The protocol of the device of graph_server: the multiplex of libossia, which
// is final, wrapped. Everything goes through to it but the echo of a value a
// client wrote, which the interceptor may take: the one place where libossia
// says which client wrote it. Without a hook, it takes nothing.
class echo_gate final : public ossia::net::protocol_base
{
public:
  echo_gate(std::unique_ptr<ossia::net::multiplex_protocol> inner, echo_interceptor& owner)
      : m_inner{std::move(inner)}
      , m_owner{owner}
  {
  }

  bool echo_incoming_message(
      const ossia::net::message_origin_identifier& id, const ossia::net::parameter_base& p,
      const ossia::value& v) override
  {
    if(m_owner.intercept(id, p, v))
      return true;
    return m_inner->echo_incoming_message(id, p, v);
  }

  bool pull(ossia::net::parameter_base& p) override { return m_inner->pull(p); }
  std::future<void> pull_async(ossia::net::parameter_base& p) override
  {
    return m_inner->pull_async(p);
  }
  void request(ossia::net::parameter_base& p) override { m_inner->request(p); }
  bool push(const ossia::net::parameter_base& p, const ossia::value& v) override
  {
    return m_inner->push(p, v);
  }
  // Through the base: the overloads multiplex_protocol does not override are
  // hidden by those it does
  bool push(const ossia::net::parameter_base& p, ossia::value&& v) override
  {
    return base().push(p, std::move(v));
  }
  bool push_bundle(const std::vector<const ossia::net::parameter_base*>& b) override
  {
    return m_inner->push_bundle(b);
  }
  bool push_bundle(std::span<ossia::bundle_element> b) override { return base().push_bundle(b); }
  bool push_bundle_bounded(std::span<ossia::bundle_element> b) override
  {
    return m_inner->push_bundle_bounded(b);
  }
  bool push_raw(const ossia::net::full_parameter_data& d) override { return m_inner->push_raw(d); }
  bool push_raw_bundle(const std::vector<ossia::net::full_parameter_data>& d) override
  {
    return m_inner->push_raw_bundle(d);
  }
  bool observe(ossia::net::parameter_base& p, bool b) override { return m_inner->observe(p, b); }
  bool observe_quietly(ossia::net::parameter_base& p, bool b) override
  {
    return m_inner->observe_quietly(p, b);
  }
  bool publish(const ossia::net::parameter_base& p) override { return m_inner->publish(p); }
  bool unpublish(const ossia::net::parameter_base& p) override { return m_inner->unpublish(p); }
  std::future<void> update_async(ossia::net::node_base& n) override
  {
    return m_inner->update_async(n);
  }
  bool update(ossia::net::node_base& n) override { return m_inner->update(n); }
  void set_device(ossia::net::device_base& d) override { m_inner->set_device(d); }
  void set_logger(const ossia::net::network_logger& l) override { m_inner->set_logger(l); }
  const ossia::net::network_logger& get_logger() const noexcept override
  {
    return m_inner->get_logger();
  }
  bool connected() const noexcept override { return m_inner->connected(); }
  void connect() override { m_inner->connect(); }
  void start_execution() override { m_inner->start_execution(); }
  void stop_execution() override { m_inner->stop_execution(); }
  void stop() override { m_inner->stop(); }
  void pre_tick(std::size_t n) override { m_inner->pre_tick(n); }
  void set_feedback(bool f) override { m_inner->set_feedback(f); }

private:
  ossia::net::protocol_base& base() noexcept { return *m_inner; }

  std::unique_ptr<ossia::net::multiplex_protocol> m_inner;
  echo_interceptor& m_owner;
};
}

namespace
{
using oscquery_server = ossia::oscquery_asio::oscquery_server_protocol_base;
using judged_calls = ossia::oscquery::detail::judged_calls;
}

struct graph_server::impl final
    : mount_host
    , echo_interceptor
    , ::juce::AsyncUpdater
{
  // A processor it mounted: the name of its node, its hook if any
  struct mounted
  {
    std::string name;
    std::shared_ptr<const write_hook> hook;
  };

  // A node whose writes go to a hook
  struct target
  {
    ossia::net::parameter_base* param{};
    // Tells this node from one built later at the same place in memory
    std::uint64_t serial{};
    const ::juce::AudioProcessor* processor{}; // none: a node of the host
    std::shared_ptr<const write_hook> hook;
    bool trigger{};
    bool strings{}; // a list of strings
    std::string address;
    ossia::val_type type{};
    // The value of the node for every client: the last one the module sent
    // to all, or a client wrote and the hook accepted
    ossia::value mirror;
    // How many times the module sent the node to all
    std::uint64_t sent{};
  };

  // A node the host writes by set(), or a trigger it sends by emit()
  struct settable
  {
    ossia::net::parameter_base* param{};
    const ::juce::AudioProcessor* processor{}; // none: a node of the host
    bool trigger{};
  };

  // A write that waits for its hook
  struct pending
  {
    const ossia::net::parameter_base* param{};
    std::uint64_t serial{};
    ossia::value v;
    // Who wrote it: a client of a server, while that server runs
    ossia::net::protocol_base* protocol{};
    uintptr_t origin{};
    std::uint64_t generation{};
    // target::sent when it arrived
    std::uint64_t sent{};
    // As the client wrote it, when that is not v
    std::optional<value> written;
    std::string client;
    std::chrono::steady_clock::time_point arrived;
    // A trigger: the call the server keeps for the answer of the hook
    std::uint64_t call{};
  };

  options m_options;
  std::size_t m_capacity{};
  std::unique_ptr<ossia::net::generic_device> m_device;
  ossia::net::multiplex_protocol* m_mp{};
  std::shared_ptr<shared_threads> m_threads;
  ossia::oscquery_asio::oscquery_server_protocol* m_server{};
  std::string m_name;
  std::atomic<uint16_t> m_osc_port{};
  std::atomic<uint16_t> m_ws_port{};
  std::atomic<bool> m_running{};
  // What it mounted. The message thread; the network thread too, while the
  // message thread waits for it in change_tree
  std::map<const ::juce::AudioProcessor*, mounted> m_mounted;

  // The hooks: the network thread queues the writes, the message thread
  // drains them, set() writes from any thread
  std::mutex m_hook_mutex;
  std::unordered_map<const ossia::net::parameter_base*, target> m_targets;
  std::map<std::string, settable, std::less<>> m_settable;
  std::vector<pending> m_pending;
  std::set<const ossia::net::parameter_base*> m_restore; // writes dropped: their nodes go back
  std::map<std::string, std::chrono::steady_clock::time_point> m_logged;
  std::uint64_t m_serial{};
  std::uint64_t m_generation{1}; // of the server: one more at each stop
  std::atomic<std::uint64_t> m_dropped{};

  explicit impl(options o)
      : m_options{std::move(o)}
      , m_capacity{std::size_t(std::max(1, m_options.write_queue))}
  {
    auto multiplex = std::make_unique<ossia::net::multiplex_protocol>();
    m_mp = multiplex.get();
    m_device = std::make_unique<ossia::net::generic_device>(
        std::make_unique<echo_gate>(std::move(multiplex), *this), base_name());
    m_device->set_echo(true);
  }

  ~impl() override
  {
    std::vector<const ::juce::AudioProcessor*> mounted;
    for(auto& [p, m] : m_mounted)
      mounted.push_back(p);
    for(auto* p : mounted)
      remove(*p);
    stop();
    cancelPendingUpdate();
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

  // A processor mounted with a hook: its nodes go to the hook and to set()
  void hooked(const ::juce::AudioProcessor& p, const std::vector<hooked_node>& nodes) override
  {
    auto it = m_mounted.find(&p);
    if(it == m_mounted.end() || !it->second.hook)
      return;
    std::lock_guard lock{m_hook_mutex};
    for(const auto& n : nodes)
    {
      const auto& address = n.param->get_node().osc_address();
      m_settable[address] = {n.param, &p, n.trigger};
      if(n.writable)
      {
        target t;
        t.param = n.param;
        t.serial = ++m_serial;
        t.processor = &p;
        t.hook = it->second.hook;
        t.trigger = n.trigger;
        t.strings = n.strings;
        t.address = address;
        t.type = n.param->get_value_type();
        t.mirror = n.param->value();
        m_targets[n.param] = std::move(t);
      }
    }
  }

  // Under m_hook_mutex: the nodes of p, and those of the host under its name,
  // leave the hooks and set(), with the writes that wait for them
  void forget(const ::juce::AudioProcessor& p, const std::string& name)
  {
    const std::string prefix = "/" + name + "/";
    auto under_name = [&](const std::string& a) { return a.rfind(prefix, 0) == 0; };
    std::set<const ossia::net::parameter_base*> gone;
    for(auto it = m_targets.begin(); it != m_targets.end();)
    {
      if(it->second.processor == &p || under_name(it->second.address))
      {
        gone.insert(it->first);
        it = m_targets.erase(it);
      }
      else
        ++it;
    }
    for(auto it = m_settable.begin(); it != m_settable.end();)
    {
      if(it->second.processor == &p || under_name(it->first))
        it = m_settable.erase(it);
      else
        ++it;
    }
    std::erase_if(m_pending, [&](const pending& w) { return gone.count(w.param) != 0; });
    for(auto* g : gone)
      m_restore.erase(g);
  }

  // Before the nodes of p leave the tree: set() no longer finds them
  void leaving(const ::juce::AudioProcessor& p) override
  {
    auto it = m_mounted.find(&p);
    if(it == m_mounted.end())
      return;
    std::lock_guard lock{m_hook_mutex};
    forget(p, it->second.name);
  }

  void unmounted(const ::juce::AudioProcessor& p) override
  {
    auto it = m_mounted.find(&p);
    if(it == m_mounted.end())
      return;
    const auto name = it->second.name;
    {
      std::lock_guard lock{m_hook_mutex};
      forget(p, name);
    }
    m_mounted.erase(it);
    change_tree([&] { m_device->get_root_node().remove_child(name); });
  }

  bool taken(const std::string& name) const
  {
    for(auto& [p, m] : m_mounted)
      if(m.name == name)
        return true;
    return false;
  }

  std::string add(::juce::AudioProcessor& p, std::string name, write_hook hook)
  {
    JUCE_ASSERT_MESSAGE_THREAD
    if(auto it = m_mounted.find(&p); it != m_mounted.end())
      return "/" + it->second.name;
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
    auto& m = m_mounted[&p];
    m.name = n;
    if(hook)
      m.hook = std::make_shared<const write_hook>(std::move(hook));
    bool ok = false;
    try
    {
      ok = s->mount(*under, *this, m.hook != nullptr);
    }
    catch(...)
    {
      ok = false;
    }
    if(!ok)
    {
      {
        std::lock_guard lock{m_hook_mutex};
        forget(p, n);
      }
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
      s->unmount(); // calls leaving() and unmounted()
    else
      unmounted(p);
  }

  void add_value(std::string path, value initial, access a, write_hook hook, node_info info)
  {
    JUCE_ASSERT_MESSAGE_THREAD
    const auto type = type_of(initial);
    const bool strings = holds_strings(initial);
    const std::string relative = address_of(::juce::String{path});
    if(relative.empty())
      throw std::invalid_argument{"ossia-juce: add_value needs a path"};
    std::shared_ptr<const write_hook> shared;
    if(hook && a != access::read)
      shared = std::make_shared<const write_hook>(std::move(hook));
    const auto v = to_ossia(initial, type);
    change_tree([&] {
      auto& root = m_device->get_root_node();
      if(auto* n = ossia::net::find_node(root, "/" + relative); n && n->get_parameter())
        throw std::invalid_argument{"ossia-juce: a node is at " + path + " already"};
      auto& node = ossia::net::find_or_create_node(root, relative);
      auto* param = node.create_parameter(type);
      describe(node, *param, type, info);
      param->set_access(access_mode_of(a));
      param->set_value_quiet(v);
      const auto& address = node.osc_address();
      std::lock_guard lock{m_hook_mutex};
      m_settable[address] = {param, nullptr};
      if(shared)
      {
        target t;
        t.param = param;
        t.serial = ++m_serial;
        t.hook = shared;
        t.address = address;
        t.type = type;
        t.strings = strings;
        t.mirror = v;
        m_targets[param] = std::move(t);
      }
    });
  }

  // The network thread: a value a client wrote to a node with a hook waits
  // for the hook; the other clients get it once the hook accepts it
  bool intercept(
      const ossia::net::message_origin_identifier& id, const ossia::net::parameter_base& p,
      const ossia::value& v) override
  {
    const auto now = std::chrono::steady_clock::now();
    auto* server = dynamic_cast<oscquery_server*>(&id.protocol);
    std::string client = server ? server->client_endpoint(id.identifier) : std::string{};
    {
      std::lock_guard lock{m_hook_mutex};
      auto it = m_targets.find(&p);
      if(it == m_targets.end())
        return false;
      auto& t = it->second;
      // A trigger went to its hook before it was applied: see judge()
      if(t.trigger)
        return true;
      if(m_pending.size() >= m_capacity)
      {
        drop();
        m_restore.insert(&p);
      }
      else
      {
        pending w{&p, t.serial, v, &id.protocol, id.identifier, m_generation, t.sent};
        // 3 and 3.f are equal: the type tells them apart
        if(id.written && (id.written->get_type() != v.get_type() || *id.written != v))
          w.written = as_written(*id.written);
        w.client = std::move(client);
        w.arrived = now;
        m_pending.push_back(std::move(w));
      }
    }
    triggerAsyncUpdate();
    return true;
  }

  // Under m_hook_mutex
  void drop()
  {
    m_dropped.fetch_add(1, std::memory_order_relaxed);
    log_once("/", "a write dropped: " + std::to_string(m_capacity) + " wait for the host");
  }

  // The network thread: a trigger with a hook is a call that the server keeps
  // until the hook answers, neither applied nor sent on (R20)
  bool judges(const ossia::net::parameter_base& p)
  {
    std::lock_guard lock{m_hook_mutex};
    auto it = m_targets.find(&p);
    return it != m_targets.end() && it->second.trigger;
  }
  void judge(oscquery_server& server, const judged_calls::call& c)
  {
    std::string client = server.client_endpoint(c.client);
    bool kept = false;
    {
      std::lock_guard lock{m_hook_mutex};
      auto s = m_settable.find(c.address);
      auto it = s == m_settable.end() ? m_targets.end() : m_targets.find(s->second.param);
      if(it != m_targets.end())
      {
        kept = m_pending.size() < m_capacity;
        if(kept)
        {
          pending w{it->first, it->second.serial, c.arguments, &server, c.client, m_generation};
          w.client = std::move(client);
          w.arrived = c.arrived;
          w.call = c.id;
          m_pending.push_back(std::move(w));
        }
        else
          drop();
      }
    }
    if(kept)
      triggerAsyncUpdate();
    else
      server.refuse_call(c.id);
  }

  // Under m_hook_mutex: at most a line a second for an address
  void log_once(const std::string& address, const std::string& what)
  {
    const auto now = std::chrono::steady_clock::now();
    auto [it, first] = m_logged.try_emplace(address, now);
    if(!first && now - it->second < std::chrono::seconds{1})
      return;
    it->second = now;
    ::juce::Logger::writeToLog(::juce::String{"ossia-juce: "} + address + ": " + what);
  }

  // Under m_hook_mutex: every client that listens gets the node again, at the
  // value it had for them; its writer too
  static void send_back(target& t)
  {
    t.param->set_value_quiet(t.mirror);
    t.param->push_value();
    t.sent++;
  }

  // The message thread: each write that waits goes to its hook, in order
  void handleAsyncUpdate() override
  {
    std::vector<pending> writes;
    std::set<const ossia::net::parameter_base*> restore;
    {
      std::lock_guard lock{m_hook_mutex};
      writes.swap(m_pending);
      restore.swap(m_restore);
    }

    for(auto& w : writes)
    {
      std::shared_ptr<const write_hook> hook;
      std::string address;
      ossia::val_type type{};
      bool strings{};
      std::uint64_t before{}; // target::sent when the hook is called
      if(w.call && std::chrono::steady_clock::now() - w.arrived >= judged_calls::time_to_answer)
      {
        // The server refused it already: the hook must not act on it
        std::lock_guard lock{m_hook_mutex};
        m_dropped.fetch_add(1, std::memory_order_relaxed);
        log_once("/", "a trigger dropped: it waited 5 s for the host");
        continue;
      }
      {
        std::lock_guard lock{m_hook_mutex};
        auto it = m_targets.find(w.param);
        if(it == m_targets.end() || it->second.serial != w.serial)
          continue;
        hook = it->second.hook;
        address = it->second.address;
        type = it->second.type;
        strings = it->second.strings;
        before = it->second.sent;
      }

      // Outside the lock: the hook may call set(), add() or remove()
      std::optional<std::string> refused;
      try
      {
        const auto v = from_ossia(w.v, type, strings);
        refused = (*hook)(write{address, v, w.written ? *w.written : v, w.client, w.arrived});
      }
      catch(const std::exception& e)
      {
        refused = std::string{"the hook threw: "} + e.what();
      }
      catch(...)
      {
        refused = std::string{"the hook threw"};
      }

      if(w.call)
      {
        // Without the lock: an accepted call is applied, then comes to
        // intercept(). The hook may have stopped the server.
        if(w.generation == m_generation && m_server)
        {
          if(refused)
            m_server->refuse_call(w.call);
          else
            m_server->accept_call(w.call);
        }
        if(refused)
        {
          std::lock_guard lock{m_hook_mutex};
          log_once(address, "refused by the host: " + *refused);
        }
        continue;
      }

      std::lock_guard lock{m_hook_mutex};
      auto it = m_targets.find(w.param);
      if(it == m_targets.end() || it->second.serial != w.serial)
        continue; // the hook removed it
      auto& t = it->second;
      if(refused)
        log_once(address, "refused by the host: " + *refused);
      // The hook wrote the node by set(): the value of the host stands, and
      // every client that listens has it already
      if(t.sent != before)
        continue;
      if(refused)
      {
        // No other client saw it; the node takes back the value it had
        send_back(t);
        continue;
      }
      t.mirror = w.v;
      t.param->set_value_quiet(w.v);
      if(t.sent != w.sent)
      {
        // The module sent the node to all after this write arrived, its
        // writer included: this value goes to all as well
        t.param->push_value();
        t.sent++;
        continue;
      }
      // Accepted: to the other clients, as the server would have sent it (R1)
      if(w.generation == m_generation && m_server)
      {
        const ossia::net::message_origin_identifier id{*w.protocol, w.origin};
        m_mp->echo_incoming_message(id, *t.param, w.v);
      }
    }

    // The writes dropped came after those that waited
    std::lock_guard lock{m_hook_mutex};
    for(auto* p : restore)
      if(auto it = m_targets.find(p); it != m_targets.end())
        send_back(it->second);
  }

  bool set(std::string_view address, const value& v)
  {
    std::lock_guard lock{m_hook_mutex};
    auto it = m_settable.find(address);
    if(it == m_settable.end() || it->second.trigger)
      return false;
    auto* param = it->second.param;
    auto ov = to_ossia(v, param->get_value_type());
    if(!ov.valid())
      return false;
    param->set_value_quiet(ov);
    param->push_value();
    if(auto t = m_targets.find(param); t != m_targets.end())
    {
      t->second.mirror = ov;
      t->second.sent++;
    }
    return true;
  }

  bool emit(std::string_view address, const value& v)
  {
    std::vector<float> f;
    switch(v.index())
    {
      case 0:
        break;
      case 1:
        f.push_back(std::get<1>(v));
        break;
      case 2:
        f.push_back(float(std::get<2>(v)));
        break;
      case 5:
        f = std::get<5>(v);
        break;
      default:
        return false;
    }
    std::lock_guard lock{m_hook_mutex};
    auto it = m_settable.find(address);
    if(it == m_settable.end() || !it->second.trigger)
      return false;
    auto* param = it->second.param;
    if(!ossia::net::get_listen_calls(param->get_node()).value_or(false))
      return false;
    const auto n = f.size();
    ossia::value call;
    switch(param->get_value_type())
    {
      case ossia::val_type::IMPULSE:
        if(n == 0)
          call = ossia::impulse{};
        break;
      case ossia::val_type::FLOAT:
        if(n == 1)
          call = f[0];
        break;
      case ossia::val_type::VEC2F:
        if(n == 2)
          call = ossia::vec2f{f[0], f[1]};
        break;
      case ossia::val_type::VEC3F:
        if(n == 3)
          call = ossia::vec3f{f[0], f[1], f[2]};
        break;
      case ossia::val_type::VEC4F:
        if(n == 4)
          call = ossia::vec4f{f[0], f[1], f[2], f[3]};
        break;
      default:
        break;
    }
    if(!call.valid())
      return false;
    // To the clients alone: the node keeps no value
    m_mp->push(*param, call);
    return true;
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
      m_server->set_call_judge(
          [this, s = m_server](const judged_calls::call& c) { judge(*s, c); },
          [this](const ossia::net::parameter_base& p) { return judges(p); });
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
      rethrow_start_error(m_options);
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
    {
      // The writes that wait came from clients of that server: dropped, their
      // nodes back to the values they had, with no one to send them to
      std::lock_guard lock{m_hook_mutex};
      m_generation++;
      for(auto& w : m_pending)
        if(auto it = m_targets.find(w.param); it != m_targets.end() && !it->second.trigger)
          it->second.param->set_value_quiet(it->second.mirror);
      for(auto* p : m_restore)
        if(auto it = m_targets.find(p); it != m_targets.end())
          it->second.param->set_value_quiet(it->second.mirror);
      m_pending.clear();
      m_restore.clear();
    }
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

std::string graph_server::add(::juce::AudioProcessor& processor, std::string name, write_hook hook)
{
  return m_impl->add(processor, std::move(name), std::move(hook));
}

void graph_server::remove(::juce::AudioProcessor& processor)
{
  m_impl->remove(processor);
}

void graph_server::add_value(
    std::string path, value initial, access a, write_hook hook, node_info info)
{
  m_impl->add_value(std::move(path), std::move(initial), a, std::move(hook), std::move(info));
}

bool graph_server::set(std::string_view address, value v)
{
  return m_impl->set(address, v);
}

bool graph_server::emit(std::string_view address, value v)
{
  return m_impl->emit(address, v);
}

std::uint64_t graph_server::dropped_writes() const noexcept
{
  return m_impl->m_dropped.load(std::memory_order_relaxed);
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
