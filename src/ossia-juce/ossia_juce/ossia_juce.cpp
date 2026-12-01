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

#include "ossia_juce.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace ossia::juce
{
namespace
{
std::int64_t now_ns() noexcept
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// What the module publishes of a JUCE parameter
enum class kind
{
  floating,  // AudioParameterFloat: its value, in its unit
  integer,   // AudioParameterInt
  boolean,   // AudioParameterBool
  choice,    // AudioParameterChoice: the name of the choice; internally its index
  normalised // any other parameter: getValue(), from 0 to 1
};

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
}

struct parameter_server::impl final
    : shared_threads::sender
    , ::juce::AsyncUpdater
    , ::juce::Timer
{
  struct published
  {
    ::juce::AudioProcessorParameter* param{};
    kind k{};
    bool writable{};
    ossia::net::parameter_base* node{};
    // The value last offered to the cap (sent or held), as read: a float, an
    // int (the index of a choice) or a bool. The send thread and the message
    // thread touch it under m_mutex.
    ossia::value offered;
  };

  ::juce::AudioProcessor& m_processor;
  options m_options;

  // While it runs
  std::shared_ptr<shared_threads> m_threads;
  std::unique_ptr<ossia::net::generic_device> m_device;
  ossia::oscquery_asio::oscquery_server_protocol* m_server{};
  std::string m_name;
  std::atomic<uint16_t> m_osc_port{};
  std::atomic<uint16_t> m_ws_port{};
  bool m_running{};

  // The send thread and the message thread
  std::mutex m_mutex;
  std::vector<published> m_params;
  ossia::rate_cap<ossia::value> m_cap{0};

  // What clients wrote, from the network thread to the message thread
  std::mutex m_incoming_mutex;
  std::vector<std::pair<int, ossia::value>> m_incoming;

  impl(::juce::AudioProcessor& p, options o)
      : m_processor{p}
      , m_options{std::move(o)}
  {
    if(m_options.start_when_used)
      startTimer(100);
  }

  ~impl() override
  {
    stopTimer();
    stop();
    cancelPendingUpdate();
  }

  // Choice 3 of the PRD: nothing at construction, nor while a host scans the
  // plugin; the server starts at the first prepareToPlay, or when the editor
  // opens.
  void timerCallback() override
  {
    if(m_running)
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

  // The value of a parameter, as the module keeps it: no allocation
  static ossia::value read(const published& p)
  {
    switch(p.k)
    {
      case kind::floating:
        return static_cast<::juce::AudioParameterFloat*>(p.param)->get();
      case kind::integer:
        return static_cast<::juce::AudioParameterInt*>(p.param)->get();
      case kind::boolean:
        return static_cast<::juce::AudioParameterBool*>(p.param)->get();
      case kind::choice:
        return static_cast<::juce::AudioParameterChoice*>(p.param)->getIndex();
      case kind::normalised:
        return p.param->getValue();
    }
    return {};
  }

  // The value clients see: the name of a choice
  static ossia::value to_published(const published& p, const ossia::value& v)
  {
    if(p.k == kind::choice)
    {
      auto& c = *static_cast<::juce::AudioParameterChoice*>(p.param);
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
  from_client(const published& p, const ossia::value& v)
  {
    switch(p.k)
    {
      case kind::floating: {
        auto& f = *static_cast<::juce::AudioParameterFloat*>(p.param);
        const float x = ossia::convert<float>(v);
        return std::pair{ossia::value{x}, f.convertTo0to1(x)};
      }
      case kind::integer: {
        auto& f = *static_cast<::juce::AudioParameterInt*>(p.param);
        const int x = ossia::convert<int>(v);
        return std::pair{ossia::value{x}, f.convertTo0to1(float(x))};
      }
      case kind::boolean: {
        const bool x = ossia::convert<bool>(v);
        return std::pair{ossia::value{x}, x ? 1.f : 0.f};
      }
      case kind::choice: {
        auto& c = *static_cast<::juce::AudioParameterChoice*>(p.param);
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
    }
    return std::nullopt;
  }

  // Two values of a parameter, as the module keeps them, that clients would
  // take for the same: a float that went through the normalised value of JUCE
  // and back may differ from the one written by a few ulps
  static bool same(const published& p, const ossia::value& a, const ossia::value& b)
  {
    if(p.k != kind::floating && p.k != kind::normalised)
      return a == b;
    if(a.get_type() != ossia::val_type::FLOAT || b.get_type() != ossia::val_type::FLOAT)
      return false;
    float length = 1.f;
    if(p.k == kind::floating)
    {
      auto& r = static_cast<::juce::AudioParameterFloat*>(p.param)->range;
      length = std::abs(r.end - r.start);
    }
    return std::abs(*a.target<float>() - *b.target<float>()) <= 1e-6f * std::max(length, 1.f);
  }

  void build_tree(ossia::net::node_base& root)
  {
    std::set<std::string> used;
    const auto& params = m_processor.getParameters();
    m_params.clear();
    m_params.reserve(std::size_t(params.size()));
    for(int index = 0; index < params.size(); index++)
    {
      auto* p = params[index];
      std::string address;
      if(auto* hosted = dynamic_cast<::juce::HostedAudioProcessorParameter*>(p))
        address = address_of(hosted->getParameterID());
      if(address.empty())
        address = "param_" + std::to_string(index);
      // Two IDs that differ only by a character an address cannot hold
      for(int n = 2; used.count(address); n++)
        address = address_of(::juce::String{address}) + "_" + std::to_string(n);
      used.insert(address);

      published pub;
      pub.param = p;
      pub.k = kind_of(*p);
      pub.writable = !is_meter(*p);

      auto& node = ossia::net::create_node(root, address);
      ossia::net::parameter_base* param{};
      switch(pub.k)
      {
        case kind::floating: {
          auto& f = *static_cast<::juce::AudioParameterFloat*>(p);
          param = node.create_parameter(ossia::val_type::FLOAT);
          param->set_domain(ossia::make_domain(f.range.start, f.range.end));
          param->set_bounding(ossia::bounding_mode::CLIP);
          if(auto u = unit_of(p->getLabel()))
            param->set_unit(*u);
          break;
        }
        case kind::integer: {
          auto& f = *static_cast<::juce::AudioParameterInt*>(p);
          param = node.create_parameter(ossia::val_type::INT);
          param->set_domain(ossia::make_domain(f.getRange().getStart(), f.getRange().getEnd()));
          param->set_bounding(ossia::bounding_mode::CLIP);
          break;
        }
        case kind::boolean:
          param = node.create_parameter(ossia::val_type::BOOL);
          break;
        case kind::choice: {
          auto& c = *static_cast<::juce::AudioParameterChoice*>(p);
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
      }
      param->set_access(pub.writable ? ossia::access_mode::BI : ossia::access_mode::GET);
      ossia::net::set_description(node, p->getName(1024).toStdString().c_str());
      pub.node = param;
      pub.offered = read(pub);
      param->set_value_quiet(to_published(pub, pub.offered));

      // A value a client wrote, applied by the server on the network thread
      param->add_callback([this, index](const ossia::value& v) { on_client_value(index, v); });
      m_params.push_back(std::move(pub));
    }
    m_cap.resize(int(m_params.size()));
  }

  void start()
  {
    JUCE_ASSERT_MESSAGE_THREAD
    if(m_running)
      return;

    m_threads = shared_threads::acquire();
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
      {
        std::lock_guard lock{m_mutex};
        build_tree(m_device->get_root_node());
      }

      auto server = std::make_unique<ossia::oscquery_asio::oscquery_server_protocol>(
          m_threads->context(), m_options.osc_port, m_options.ws_port);
      m_server = server.get();
      mp.expose_to(std::move(server));
      m_osc_port = uint16_t(m_server->get_osc_port());
      m_ws_port = uint16_t(m_server->get_ws_port());
    }
    catch(...)
    {
      m_server = nullptr;
      m_device.reset();
      names_in_use::give_back(m_name);
      m_name.clear();
      m_threads.reset();
      throw;
    }

    m_running = true;
    m_threads->add(*this);
  }

  void stop()
  {
    if(!m_running)
      return;
    m_running = false;
    // From here on the send thread no longer reads this server
    m_threads->remove(*this);
    // Closes the sockets: no value of a client is applied once it returns
    m_device.reset();
    m_server = nullptr;
    {
      std::lock_guard lock{m_mutex};
      m_params.clear();
      m_cap.resize(0);
    }
    {
      std::lock_guard lock{m_incoming_mutex};
      m_incoming.clear();
    }
    names_in_use::give_back(m_name);
    m_name.clear();
    m_osc_port = 0;
    m_ws_port = 0;
    m_threads.reset();
  }

  // The send thread, every tick: what changed goes through the cap
  void tick(std::int64_t now) override
  {
    std::lock_guard lock{m_mutex};
    auto send = [this](int i, const ossia::value& v) {
      auto& p = m_params[std::size_t(i)];
      p.node->set_value_quiet(to_published(p, v));
      p.node->push_value();
    };
    for(int i = 0; i < int(m_params.size()); i++)
    {
      auto& p = m_params[std::size_t(i)];
      auto v = read(p);
      if(v != p.offered)
      {
        p.offered = v;
        m_cap.offer(i, std::move(v), now, send);
      }
    }
    m_cap.due(now, send);
  }

  // The network thread: the server applied a value a client wrote
  void on_client_value(int index, const ossia::value& v)
  {
    {
      std::lock_guard lock{m_incoming_mutex};
      m_incoming.emplace_back(index, v);
    }
    triggerAsyncUpdate();
  }

  // The message thread: each value written is applied as a gesture; of several
  // values written to a parameter since the last time, the last one
  void handleAsyncUpdate() override
  {
    std::vector<std::pair<int, ossia::value>> incoming;
    {
      std::lock_guard lock{m_incoming_mutex};
      incoming.swap(m_incoming);
    }
    if(incoming.empty())
      return;

    std::vector<int> order;
    std::map<int, ossia::value> last;
    for(auto& [i, v] : incoming)
    {
      if(!last.count(i))
        order.push_back(i);
      last[i] = std::move(v);
    }

    std::lock_guard lock{m_mutex};
    for(int i : order)
    {
      if(i < 0 || i >= int(m_params.size()))
        continue;
      auto& p = m_params[std::size_t(i)];
      if(!p.writable)
        continue;
      auto written = from_client(p, last[i]);
      if(!written)
        continue;
      p.param->beginChangeGesture();
      p.param->setValueNotifyingHost(written->second);
      p.param->endChangeGesture();

      // The server already sent the value written to the other clients (R1).
      // What the clients hold is the value of the node: nothing more leaves if
      // the parameter holds it too. If it took another one (an int rounded, a
      // value out of its range), that one leaves for every client, the writer
      // included (R2). A local value held by the cap is older than this
      // write: it is dropped.
      const auto now = read(p);
      const auto held = from_client(p, p.node->value());
      m_cap.reset(i);
      if(held && same(p, now, held->first))
        p.offered = now;
      else
        p.offered = held ? held->first : ossia::value{};
    }
  }
};

parameter_server::parameter_server(::juce::AudioProcessor& processor, options opts)
    : m_impl{std::make_unique<impl>(processor, std::move(opts))}
{
}

parameter_server::~parameter_server() = default;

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
  const auto& o = m_impl->m_options;
  if(o.name == opts.name && o.osc_port == opts.osc_port && o.ws_port == opts.ws_port
     && o.start_when_used == opts.start_when_used)
    return;
  const bool was_running = m_impl->m_running;
  m_impl->stop();
  m_impl->m_options = std::move(opts);
  if(was_running)
    m_impl->start();
  else if(m_impl->m_options.start_when_used)
    m_impl->startTimer(100);
}

const options& parameter_server::get_options() const noexcept
{
  return m_impl->m_options;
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
}
