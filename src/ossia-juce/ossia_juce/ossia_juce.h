// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

/*******************************************************************************
 The block below describes the module to JUCE's tools.

 BEGIN_JUCE_MODULE_DECLARATION

  ID:                 ossia_juce
  vendor:             ossia
  version:            0.3.0
  name:               ossia-juce
  description:        Publishes the parameters of a JUCE AudioProcessor over OSCQuery, with libossia
  website:            https://ossia.io
  license:            LGPLv3

  minimumCppStandard: 20
  dependencies:       juce_audio_processors_headless juce_data_structures juce_events

 END_JUCE_MODULE_DECLARATION

*******************************************************************************/

#pragma once
#define OSSIA_JUCE_H_INCLUDED

#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_events/juce_events.h>

#include "ossia_juce_queue.h"

#include <array>
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace ossia::net
{
class node_base;
}

namespace ossia::juce
{
//! Whether the plugin's own server publishes it
enum class publish
{
  //! The plugin publishes, unless a host of the same program mounted it
  automatic,
  //! The plugin publishes, mounted or not
  yes,
  //! The plugin never publishes by its own server; a host may mount it
  no
};

//! What clients may do with a node
enum class access
{
  read,
  write,
  read_write
};

//! Who publishes an instance
enum class publisher
{
  none,
  plugin,
  host,
  plugin_and_host
};

//! How a server is named and reached
struct options
{
  //! The name of the server (NAME of HOST_INFO, the mDNS instance). Empty:
  //! the name of the processor, with " 2", " 3"... for the next instances of
  //! the same binary that run at the same time.
  std::string name;
  //! The OSC (UDP) port and the WebSocket and HTTP port. 0: chosen by the
  //! system, then announced over mDNS and in HOST_INFO.
  uint16_t osc_port = 0;
  uint16_t ws_port = 0;
  //! true: the server starts when the plugin is used, at its first
  //! prepareToPlay or when its editor opens, never while a host scans it.
  //! false: it starts at start() only.
  bool start_when_used = true;
  //! Whether the plugin's own server publishes it. Ignored by graph_server.
  publish publish_mode = publish::automatic;
  //! At most one value of a parameter or node goes to the clients per this
  //! many milliseconds: the first value of a burst at once, the last one
  //! always. A value a client writes does not restart it: the next value of
  //! the host waits for its end. 0: each change leaves when the send thread
  //! reads it, every 2 ms. Ignored by graph_server: the processors it mounts
  //! keep their own.
  int send_interval_ms = 10;
  //! graph_server only: how many writes of clients may wait for the hooks of
  //! the host. A write beyond is dropped and counted (dropped_writes()).
  int write_queue = 4096;
};

//! The value of a node the plugin declares: what its callback receives, what
//! set() takes. The alternative of the initial value is the type of the node:
//! float (f), int (i), bool (T/F), string (s), floats (ff, fff, ffff for 2 to 4
//! floats, a list otherwise), strings (a list of s).
using value = std::variant<
    std::monostate, float, int, bool, std::string, std::vector<float>, std::vector<std::string>>;

//! What a node the plugin declares publishes besides its type and value
struct node_info
{
  //! RANGE of a float or an int
  std::optional<float> min, max;
  //! VALS of a string
  std::vector<std::string> values;
  std::string description;
};

//! A write of a client, as a hook gets it. It lives as long as that call.
struct write
{
  //! The full address: "/bol/gain"
  std::string_view address;
  //! What the node takes if the hook accepts: converted to its type, clipped
  //! to its RANGE; an impulse as std::monostate
  const value& v;
  //! What the client wrote, neither converted nor clipped: 20.f for a gain
  //! that stops at 6, an int or a string for a float. Several arguments are
  //! floats if all are numbers, strings otherwise. For a trigger, the same as v.
  const value& written;
  //! Who wrote it: "address:port" of its WebSocket connection, IP and PORT of
  //! ?PEERS. Two clients never have the same at once. Empty for a sender over
  //! UDP that is no client of the server, or a client that left already.
  std::string_view client;
  //! When the server received it, before it waited for the message thread
  std::chrono::steady_clock::time_point arrived;
};

//! What a host with a hub answers to a write of a client (graph_server): no
//! value accepts it, a string refuses it and says why. A function of the
//! write, or of its address and its v:
//!
//!     [](const write& w) -> std::optional<std::string> { ... }
//!     [](std::string_view address, const value& v) -> std::optional<std::string> { ... }
class write_hook
{
public:
  using verdict = std::optional<std::string>;

  write_hook() = default;
  write_hook(std::nullptr_t) { }

  template <typename F>
    requires(
        !std::same_as<std::remove_cvref_t<F>, write_hook>
        && std::is_invocable_r_v<verdict, std::decay_t<F>&, const write&>)
  write_hook(F&& f)
      : m_f{std::forward<F>(f)}
  {
  }

  template <typename F>
    requires(
        !std::same_as<std::remove_cvref_t<F>, write_hook>
        && !std::is_invocable_r_v<verdict, std::decay_t<F>&, const write&>
        && std::is_invocable_r_v<verdict, std::decay_t<F>&, std::string_view, const value&>)
  write_hook(F&& f)
  {
    // An empty std::function is no hook
    std::function<verdict(std::string_view, const value&)> g{std::forward<F>(f)};
    if(g)
      m_f = [g = std::move(g)](const write& w) { return g(w.address, w.v); };
  }

  explicit operator bool() const noexcept { return bool(m_f); }
  verdict operator()(const write& w) const { return m_f(w); }

private:
  std::function<verdict(const write&)> m_f;
};

namespace detail
{
struct access_to;

// What the module sees of a trigger, whatever its payload
class trigger_base
{
public:
  virtual ~trigger_base() = default;
  trigger_base(const trigger_base&) = delete;
  trigger_base& operator=(const trigger_base&) = delete;

  //! The triggers refused because the queue was full, since construction
  std::uint64_t dropped() const noexcept { return m_dropped.load(std::memory_order_relaxed); }

  //! A producer (the network thread of a server): one trigger, n floats. false
  //! when the queue was full: the trigger is counted in dropped().
  virtual bool push(const float* v, int n) noexcept = 0;

protected:
  trigger_base(std::string path, int arity, bool listened)
      : m_path{std::move(path)}
      , m_arity{arity}
      , m_listened{listened}
  {
  }
  std::atomic<std::uint64_t> m_dropped{0};

private:
  friend struct access_to;
  std::string m_path;
  int m_arity;
  bool m_listened;
};
}

/**
 * @brief A node the plugin declares, with a value: published as a parameter
 *
 * A value a client writes reaches the callback given to add_value on the
 * message thread; of several values written between two passes of the message
 * loop, the last one. set() changes the value clients see.
 */
class value_node final
{
public:
  //! Any thread but the audio thread: the value clients see, sent by the send
  //! thread under the same cap as the parameters. Not sent while a host with a
  //! hook publishes the plugin (graph_server): the host alone writes its tree.
  void set(value v);
  //! The value: the last one set() gave or a client wrote
  value get() const;

  value_node(const value_node&) = delete;
  value_node& operator=(const value_node&) = delete;

private:
  friend struct detail::access_to;
  value_node() = default;
  std::string m_path;
  access m_access{access::read_write};
  std::function<void(const value&)> m_on_write;
  node_info m_info;
  mutable std::mutex m_mutex;
  value m_value;
};

/**
 * @brief A node whose writes are triggers, delivered to the audio thread
 *
 * Each message a client writes is one trigger, never merged with another. It
 * goes through a queue of fixed size, chosen at declaration: nothing
 * allocates or waits after it. A full queue refuses the trigger and counts it
 * (dropped(), and the node /ossia-juce/dropped).
 *
 * It is a function of OSCQuery (LISTEN_CALLS): each trigger a client writes
 * goes to the other clients that listen to it, in order, never merged, and
 * leaves no value to read.
 *
 * N: 0 for an impulse (TYPE I), 1 to 4 floats (f, ff, fff, ffff).
 */
template <int N>
class trigger final : public detail::trigger_base
{
  static_assert(N >= 0 && N <= 4, "an impulse, or 1 to 4 floats");

public:
  using payload = std::array<float, std::size_t(N)>;

  trigger(std::string path, int capacity, bool listened = true)
      : trigger_base{std::move(path), N, listened}
      , m_queue{std::size_t(capacity < 2 ? 2 : capacity)}
  {
  }

  //! The audio thread (one consumer): f(const payload&) for each trigger, in
  //! the order they arrived. No allocation.
  template <typename F>
  void drain(F&& f) noexcept
  {
    payload p{};
    while(m_queue.try_pop(p))
      f(std::as_const(p));
  }

  std::size_t capacity() const noexcept { return m_queue.capacity(); }

  bool push(const float* v, int n) noexcept override
  {
    payload p{};
    for(int i = 0; i < N && i < n; i++)
      p[std::size_t(i)] = v[i];
    if(m_queue.try_push(p))
      return true;
    m_dropped.fetch_add(1, std::memory_order_relaxed);
    return false;
  }

private:
  bounded_mpsc_queue<payload> m_queue;
};

/**
 * @brief Publishes the parameters of an AudioProcessor over OSCQuery
 *
 * One line, a member of the processor, declared after what owns the
 * parameters (an AudioProcessorValueTreeState):
 *
 *     ossia::juce::parameter_server oscquery{*this};
 *
 * Each parameter of the processor (getParameters()) is a node whose path is
 * its parameter ID. A float, int or bool parameter is published in its own
 * unit, with its range; a choice as a string with VALS; any other parameter
 * normalised, from 0 to 1. A meter is read-only. Next to them: the nodes the
 * plugin declares (add_value, add_trigger) and those of the module,
 * /ossia-juce/instance, /ossia-juce/publisher and /ossia-juce/dropped.
 *
 * Threads. The audio thread runs no code of this class, but trigger::drain. A
 * thread per binary reads the parameters every 2 ms and sends what changed,
 * at most one value per parameter every 10 ms, the last one always. A value a
 * client writes is applied on the message thread, as a gesture
 * (beginChangeGesture, setValueNotifyingHost, endChangeGesture): the host
 * sees it as if someone turned the knob, and can record it.
 *
 * Build it, start it, stop it and destroy it on the message thread. The
 * parameters and the declared nodes are read when the processor is published
 * (its server starts, or a host mounts it): add them before.
 */
class parameter_server
{
public:
  explicit parameter_server(::juce::AudioProcessor& processor, options opts = {});
  ~parameter_server();
  parameter_server(const parameter_server&) = delete;
  parameter_server& operator=(const parameter_server&) = delete;

  //! A node with a value, at path. on_write receives, on the message thread,
  //! what clients write; a read node never calls it. Throws for a monostate.
  value_node& add_value(
      std::string path, value initial, access a = access::read_write,
      std::function<void(const value&)> on_write = {}, node_info info = {});

  //! A node whose writes are triggers for the audio thread. listened: whether
  //! clients may listen to it (LISTEN_CALLS): each then gets every trigger the
  //! others write, and those of graph_server::emit().
  template <int N>
  trigger<N>& add_trigger(std::string path, int capacity = 64, bool listened = true)
  {
    auto t = std::make_unique<trigger<N>>(std::move(path), capacity, listened);
    auto& r = *t;
    add_trigger_base(std::move(t));
    return r;
  }

  //! Starts the plugin's own server now, if not running and if the publish
  //! mode lets it (never with publish::no, nor with publish::automatic while
  //! a host has mounted the plugin). Throws when a port cannot be listened on.
  void start();
  //! Stops: no socket, no announcement. start() starts again.
  void stop();
  bool running() const noexcept;

  //! The options, for a server that runs from now on: a server that runs
  //! restarts with them, unless they are those it has. To keep a name or a
  //! port in the state of the plugin. On the message thread.
  void set_options(options opts);
  const options& get_options() const noexcept;

  //! The state of the module, in a child "ossia-juce" of state: the publish
  //! mode, the instance ID, the name and the ports. Call them in
  //! getStateInformation and setStateInformation. restore_state does nothing
  //! when state has no such child.
  void save_state(::juce::ValueTree& state) const;
  void restore_state(const ::juce::ValueTree& state);

  //! 32 hexadecimal digits, drawn at construction, kept by save_state
  std::string instance_id() const;
  publisher who_publishes() const noexcept;

  //! While it runs: its name and the ports it listens on. Otherwise empty and 0.
  std::string name() const;
  uint16_t osc_port() const noexcept;
  uint16_t ws_port() const noexcept;

  struct impl;

private:
  void add_trigger_base(std::unique_ptr<detail::trigger_base> t);
  std::unique_ptr<impl> m_impl;
};

/**
 * @brief The host side: the tree of a processor under a node of the host
 *
 * For a host of the same program as the plugin (it builds the AudioProcessor
 * itself, not from a VST3 or AU file) that has a libossia device: the
 * parameters and nodes of the processor are built under `under`, values are
 * pushed into them, and what the host's server receives reaches the plugin.
 * Call it before the first prepareToPlay of the processor: with
 * publish::automatic, the plugin's own server then never starts (a server
 * already running stops).
 *
 * mount and unmount change the tree of the host's device on the calling
 * thread. A client may write to the nodes and read them during unmount, or the
 * destruction of the processor, but not read them during mount: a host whose
 * server runs on another thread keeps the two apart. false: the processor has no parameter_server, or is mounted
 * already. On the message thread.
 */
bool mount(::juce::AudioProcessor& processor, ossia::net::node_base& under);
void unmount(::juce::AudioProcessor& processor);

/**
 * @brief The host side, whole: one OSCQuery server for the processors of a
 * graph
 *
 *     ossia::juce::graph_server server{{.name = "prism-host"}};
 *     server.add(*node->getProcessor(), "bol");   // /bol/...
 *     server.start();
 *     ...
 *     server.remove(*node->getProcessor());
 *
 * Each processor is mounted (mount()) under its name. The tree changes on the
 * network thread of the server, which also answers clients: a client never
 * reads a node while it is removed. A processor destroyed without remove()
 * leaves the tree by itself. On the message thread.
 *
 * A hook is optional. Without one, a processor is published as by its own
 * server: a value a client writes is applied to the plugin on the message
 * thread as a gesture, the last of a burst; a trigger goes to its queue.
 *
 * With a hook, for a host whose hub judges every message (prism-host):
 *  - each write of a client to the processor goes to the hook instead of the
 *    plugin, on the message thread, one call per write, never merged, in the
 *    order they arrived, all processors of the server together; triggers too;
 *    with what the client wrote, who it is and when it arrived (write);
 *  - accepted, it goes to the other clients, never back to its writer (R1);
 *    refused, no other client sees it, and the node takes back the value it
 *    had, sent to the clients that listen to it: its writer gets it back. The
 *    reason is logged. A trigger waits 5 s at most, then it is refused
 *    without a call of the hook (dropped_writes());
 *  - the module no longer reads the parameters nor sends what value_node::set
 *    gives: the host writes the tree, by set();
 *  - the plugin's own server does not run while it is mounted.
 */
class graph_server
{
public:
  explicit graph_server(options opts = {});
  ~graph_server();
  graph_server(const graph_server&) = delete;
  graph_server& operator=(const graph_server&) = delete;

  //! Throws when a port cannot be listened on
  void start();
  void stop();
  bool running() const noexcept;

  //! Mounts processor under /<name> (a name taken gets _2, _3...). The path,
  //! or empty when the processor carries no parameter_server (a plugin loaded
  //! from a VST3 or AU file, a processor without the module) or is mounted by
  //! another host. With a hook, what clients write to it goes to the hook (see
  //! above). A processor mounted already keeps its path and its hook.
  std::string add(::juce::AudioProcessor& processor, std::string name, write_hook hook = {});
  void remove(::juce::AudioProcessor& processor);

  //! A node of the host itself, at path ("/host/audio"): what clients write
  //! goes to hook, if any. Under the name of a processor ("/bol/stats/x"), it
  //! leaves with it. Throws for a monostate or a path that has a node already.
  void add_value(
      std::string path, value initial, access a = access::read_write, write_hook hook = {},
      node_info info = {});

  //! What the host pushes, to every client that listens: a node of the host,
  //! or of a processor mounted with a hook. false for any other address. Any
  //! thread but the audio thread, the hook included; not capped. Called by a
  //! hook on the node it judges, its value stands, whatever the verdict.
  bool set(std::string_view address, value v);

  //! A trigger of the host, to every client that listens to it: one of a
  //! processor mounted with a hook, for what reached the host by another way
  //! than this server. The processor does not get it. v: as many floats as the
  //! trigger has, std::monostate for an impulse. Never merged. false for any
  //! other address, another number of floats, or a trigger no one may listen
  //! to. Threads: as set().
  bool emit(std::string_view address, value v = {});

  //! Writes dropped because write_queue writes were waiting for the hooks, and
  //! triggers because they waited 5 s
  std::uint64_t dropped_writes() const noexcept;

  std::string name() const;
  uint16_t osc_port() const noexcept;
  uint16_t ws_port() const noexcept;

  struct impl;

private:
  std::unique_ptr<impl> m_impl;
};
}
