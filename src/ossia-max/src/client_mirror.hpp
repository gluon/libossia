// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once

// Max-independent part of ossia.client for a device mirrored over OSCQuery:
// how the mirror is polled, and how the connection is kept.

#include <ossia/network/base/device.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>

#include <ossia/network/generic/generic_device.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <future>
#include <vector>

namespace ossia
{
namespace max_binding
{

// The OSCQuery mirror of a client's device, whether the client connected by
// URL or by name, set up as ossia-max sets up a connection by URL: a path the
// server removes is removed, not kept as a zombie. The tree changes the server
// sends (PATH_ADDED, PATH_REMOVED, ATTRIBUTES_CHANGED, the paths read again
// after PATH_CHANGED, the tree read again) wait in the mirror's command queue
// until the client polls it, on Max's main thread: Max runs clocks on its
// scheduler thread when Overdrive is on, while the main thread walks the tree
// (namespace, explorer, the objects registered). Returns nullptr for a device
// of another protocol.
inline ossia::oscquery::oscquery_mirror_protocol*
polled_oscquery_mirror(ossia::net::device_base& dev)
{
  auto* mirror = dynamic_cast<ossia::oscquery::oscquery_mirror_protocol*>(&dev.get_protocol());
  if(mirror)
  {
    mirror->set_zombie_on_remove(false);
    mirror->set_polled(true);
  }
  return mirror;
}

// Destroys dev on a thread of its own when the caller holds its last
// reference, else only lets it go. A device the size of a Live set (342,992
// nodes) takes 150 ms or more to destroy, and was destroyed on Max's
// scheduler (an ossia.client whose server reloads), Max's main thread held
// as long. Nothing of Max may still point into its tree: the client has
// unregistered its objects and disconnected its slots.
void release_device(std::shared_ptr<ossia::net::generic_device> dev);
// Waits for the devices released and still being destroyed (Max quits).
void join_released_devices();

// What applying the tree changes may take of Max's main thread at each poll;
// the rest waits for the next poll, at once. A reading of the tracks of a Live
// set of 64 tracks takes 110 to 120 ms to apply whole, the tree read again
// 300 ms (tests/Network/LargeTreeBench.md, apply).
static constexpr std::chrono::milliseconds main_thread_budget{10};

// The device the Minuit listener of the package builds for an instance it saw
// announced under _minuit._tcp, at ip:remote_port; it listens on local_port.
// It does not announce itself. Throws when local_port cannot be opened.
std::unique_ptr<ossia::net::generic_device> make_minuit_listener_device(
    const std::string& instance, const std::string& ip, uint16_t remote_port,
    uint16_t local_port);

// True when something accepts a TCP connection at the host and port of a
// ws:// URL, within timeout_ms. Building a mirror on a server that is down
// blocks the caller for 1.5 s before it fails; this costs timeout_ms at most.
bool oscquery_server_reachable(std::string_view ws_url, int timeout_ms);

// One attempt to connect a client to an OSCQuery server by URL, on a thread of
// its own: building the mirror waits for the WebSocket (up to 1.5 s), reading
// the tree waits for the server's answer (given up after tree_timeout without
// a byte of it, a reading that fails ending it at once). Done on the main thread
// of Max, these waits freeze Max, and a server of the same Max (an
// ossia.device, whose network context the main thread polls) cannot answer
// at all. The host checks done() from the main thread and takes the device.
class oscquery_connect_attempt
{
public:
  // client_name: the name given to a server that lists its clients; the
  // device's name when empty. probe: the server's port is tried first, and a
  // server that refuses the connection (it just closed, its announcement not
  // yet withdrawn) ends the attempt with nothing built nor logged as an error
  // (logged at debug level). max_tree_bytes: the largest tree read
  // (oscquery_mirror_protocol::set_max_tree_bytes), 0 for its default.
  oscquery_connect_attempt(
      std::string ws_url, std::string device_name, std::string client_name = {},
      bool probe = false, std::size_t max_tree_bytes = 0);
  // How long the probe waits for the server's port.
  static constexpr int probe_ms = 500;
  // Gives the build up and waits for its thread at most abandon_after; a
  // build still running then (a server that accepts the WebSocket and never
  // answers the tree request) is left to end on its own, without a word.
  ~oscquery_connect_attempt();
  oscquery_connect_attempt(const oscquery_connect_attempt&) = delete;
  oscquery_connect_attempt& operator=(const oscquery_connect_attempt&) = delete;

  // How long the server may send nothing of the tree before the attempt gives
  // up; a tree that keeps coming is waited for. The bound of update() (3 s) is
  // too short for a large device: Live serves a set of 64 tracks (47 MB) in 3 s, and
  // a mirror whose tree came too late was destroyed, then built again a
  // second later, without end. The HTTP client gives up a reading after
  // 30 s of silence; the attempt waits a little longer, so that the client's
  // own error ends it. Waiting does not freeze Max: the attempt has its own
  // thread.
  static constexpr std::chrono::seconds tree_timeout{35};
  // How long the end of a build is waited for when it is given up (Max quits,
  // the client is freed): before, as long as the tree, Max frozen meanwhile.
  static constexpr std::chrono::milliseconds abandon_after{2000};

  bool done() const { return m_state->done; }
  // The build stops at its next step (it waits for the tree in steps of
  // 20 ms; building the mirror itself waits for the WebSocket, 1.5 s at
  // most), and its mirror is destroyed on its thread before any answer is
  // read or logged.
  void cancel() { m_state->cancelled = true; }
  // Waits until done() or the deadline; true when done.
  bool wait_until(std::chrono::steady_clock::time_point deadline) const;
  // Given up: cancelled, its thread joined if done, else left to end on its
  // own (it holds what it writes, not this object).
  void abandon();
  // After done(): the device, connected and its tree read, or nullptr.
  std::shared_ptr<ossia::net::generic_device> take();
  // After done(), when take() gives nullptr: why.
  const std::string& error() const { return m_state->error; }

private:
  struct state
  {
    std::atomic_bool done{false};
    std::atomic_bool cancelled{false};
    std::shared_ptr<ossia::net::generic_device> device;
    std::string error;
  };
  std::shared_ptr<state> m_state{std::make_shared<state>()};
  std::thread m_thread;
};

// The OSCQuery devices announced over mDNS (_oscjson._tcp): what
// ossia.client finds by name, and what ossia.fuzzysearch searches. The
// directory listens to the network and opens no connection by itself: a
// device is mirrored only once asked for (request, request_all), and stays
// mirrored while it is announced.
// Every mirror is built on a thread of its own (oscquery_connect_attempt),
// never on the thread that calls poll: built there, a mirror of a server of
// the same Max, whose network context that thread polls, could never
// connect. A build first tries the server's port: one that refuses it (a
// server that just closed, its announcement not withdrawn yet) is not
// built, and nothing is logged as an error. A build that fails is tried again
// every retry_ms while the device is announced, and a mirror whose WebSocket
// goes down is dropped, reported, and built again the same way. Each mirror is
// named after its device, and gives a server that lists its clients the name
// max_client_<process>.
class oscquery_directory
{
public:
  oscquery_directory();
  ~oscquery_directory();
  oscquery_directory(const oscquery_directory&) = delete;
  oscquery_directory& operator=(const oscquery_directory&) = delete;

  struct changes
  {
    // No longer announced.
    std::vector<std::string> removed;
    // Still announced, but the WebSocket of their mirror went down.
    std::vector<std::string> lost;
  };

  // Reads what mDNS reported, starts and ends the builds, follows the
  // WebSocket of each mirror. Called regularly, always on the same thread.
  changes poll();

  // What mDNS reports, given directly: an announcement of that instance at
  // host:port, or its withdrawal. Applied at the next poll, as Servus's own.
  void inject(bool added, std::string name, std::string host = {}, std::string port = {});

  // An instance is counted once per announcement Servus reports, and
  // withdrawn from as many: one announced on two interfaces and withdrawn
  // from one is still there. But Servus reports one announcement per answer
  // of its resolution, and the system may give two for one interface (the
  // local-only one of macOS): the count then stays above zero once the
  // instance is withdrawn everywhere. So a withdrawal that leaves it above
  // zero is checked: whether the instance is announced now, asked on a
  // thread of its own, the device kept only if it is. By default, a browse
  // of its own lasting check_ms at least; given here for the tests. Any
  // thread.
  void set_presence_check(std::function<bool(const std::string& name)> announced);
  static constexpr int check_ms = 1000;

  // Any thread. The mirror of the device announced under that name, nullptr
  // while it is not built. Asks for nothing.
  std::shared_ptr<ossia::net::generic_device> find(const std::string& name) const;
  // The mirrors built.
  std::vector<std::shared_ptr<ossia::net::generic_device>> devices() const;
  // The names announced, mirrored or not.
  std::vector<std::string> names() const;

  enum class status
  {
    absent,   // not announced
    building, // asked for, its mirror on its way (from the next poll)
    failed,   // asked for, the last build failed: tried again every retry_ms
    ready     // mirrored
  };
  // Any thread. Asks for the mirror of the device announced under that name:
  // built from the next poll on. The device once it is ready.
  // max_tree_bytes: the largest tree its mirror reads, from its next reading
  // on; 0 leaves it as it is, the mirror's default at first. The mirror is
  // shared by all who ask for the device: the last limit given is the one.
  std::shared_ptr<ossia::net::generic_device>
  request(const std::string& name, status* out = nullptr, std::size_t max_tree_bytes = 0);
  // Any thread. Asks for the mirror of every device announced now.
  void request_all();

  // Any thread. The instance name under which this machine announces the
  // server whose WebSocket listens on ws_port: the name it was given, or the
  // one the system chose because it was taken on the network ("name (2)").
  // nullopt until the announcement is seen.
  std::optional<std::string> announced_name(int ws_port) const;
  // The same, for the server of a device asked to be named `asked`: an
  // announcement left on that port by a device that just went, still listed
  // for a while, is not it. Only `asked` itself, or the name the system made
  // of it ("asked (2)").
  std::optional<std::string> announced_name(int ws_port, std::string_view asked) const;

  // Max quits: every mirror stops its network threads now, while what they
  // use is still there, and the builds in progress are given up (waited for
  // abandon_after at most, all together). Left to exit(), a mirror's HTTP thread ran a request's
  // handler while the statics of the library were destroyed, and Max
  // crashed. Afterwards poll does nothing; find and devices still answer,
  // with stopped devices. Any thread.
  void shutdown();

  static constexpr int retry_ms = 1000;

private:
  struct impl;
  std::unique_ptr<impl> m_impl;
};

// The link of an ossia.client to an OSCQuery server reached by URL.
//
// The mirror's WebSocket is the only way the server reaches the client: when
// it goes down (the server stopped), the client receives nothing more and
// nothing reconnects it. The link polls the mirror from the main thread, and
// when the WebSocket is down it reports the loss once, then tries again every
// second, as long as the host wants it to, until the server answers on its
// port and the host builds the device again. Everything runs on the thread
// that calls tick, never on a network thread.
class oscquery_link
{
public:
  struct host
  {
    // Call tick() after ms, on the main thread; a new call replaces the
    // previous one.
    std::function<void(int ms)> schedule;
    // Forget the scheduled tick.
    std::function<void()> cancel;
    // The WebSocket went down.
    std::function<void()> lost;
    // Build the device again, as the first connection built it, and call
    // watch() with it. Returns true when it is connected. The server
    // answered on its port right before this call.
    std::function<bool()> reconnect;
  };

  explicit oscquery_link(host h);
  // No tick after this.
  ~oscquery_link();
  oscquery_link(const oscquery_link&) = delete;
  oscquery_link& operator=(const oscquery_link&) = delete;

  // tick runs on Max's scheduler thread, watch and unwatch on the main thread
  // (connect, disconnect): each waits for a tick in progress, so that the
  // device can be destroyed once unwatch returns.
  //
  // Follow the device just connected to ws_url; poll_ms is the period of the
  // poll while the WebSocket is up. Not a mirror: nothing is followed.
  void watch(ossia::net::device_base& dev, std::string ws_url, int poll_ms);
  // Explicit disconnect, or a connection made another way: no more ticks.
  // Ignored while reconnect() is being called, which disconnects first.
  void unwatch();
  // Whether to try again after a loss. Default true.
  void set_reconnect(bool on) { m_reconnect = on; }
  bool reconnect() const { return m_reconnect; }
  bool watching() const { return m_state != state::idle; }
  bool lost() const { return m_state == state::lost; }

  // Main thread, when scheduled. Connected: applies the tree changes the
  // server sent, polls again. Loss: reports it, then tries again every second.
  void tick();

  static constexpr int retry_ms = 1000;
  static constexpr int probe_ms = 100;

private:
  enum class state
  {
    idle,
    connected,
    lost
  };

  host m_host;
  // Recursive: a tick that reconnects calls connect, which calls unwatch.
  std::recursive_mutex m_mutex;
  ossia::oscquery::oscquery_mirror_protocol* m_mirror{};
  std::string m_url;
  int m_poll_ms{10};
  bool m_reconnect{true};
  bool m_attempting{false};
  state m_state{state::idle};
  // Whether the server answers on its port, asked on a thread of its own: a
  // host that does not answer takes probe_ms to say so, which the thread of
  // the ticks does not spend waiting
  std::future<bool> m_probe;
  std::string m_probe_url;
  static constexpr int probe_poll_ms = 20;
};

}
}
