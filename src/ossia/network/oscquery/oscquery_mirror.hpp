#pragma once
#include <ossia/network/base/bundle.hpp>

#include <ossia/detail/json_fwd.hpp>
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/network/base/listening.hpp>
#include <ossia/network/base/protocol.hpp>
#include <ossia/network/exceptions.hpp>
#include <ossia/network/oscquery/host_info.hpp>
#include <ossia/network/value/value.hpp>

#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace osc
{
class receiver;
}

namespace oscpack
{
class ReceivedMessage;
class IpEndpointName;
}

namespace ossia
{
namespace net
{
struct parameter_data;
class websocket_client_interface;
}
namespace oscquery
{
struct osc_outbound_visitor;
struct http_client_context;
struct http_responder;

/**
 * The tree of a server, read by an oscquery_mirror_protocol, is larger than
 * its set_max_tree_bytes() or has more leaves than its set_max_tree_leaves():
 * update_async's future gets it. A connection_error, so that a caller that
 * catches those catches it too; what() names the host, the limit and, for
 * leaves, their number.
 */
struct OSSIA_EXPORT tree_too_large_error final : public ossia::connection_error
{
  enum class limit_kind
  {
    bytes,
    leaves
  };
  tree_too_large_error(
      const std::string& host, limit_kind kind, std::size_t limit, std::size_t counted);
  ~tree_too_large_error() override;
  limit_kind kind{};
  //! The limit passed
  std::size_t limit{};
  //! The leaves of the tree; for bytes, 0: the tree is not read past the limit
  std::size_t counted{};
};

class OSSIA_EXPORT oscquery_mirror_protocol final : public ossia::net::protocol_base
{
public:
  /**
   * One UDP socket for OSC, bound once to local_osc_port: it receives the
   * values of the server and sends those of the client, and is what
   * START_OSC_STREAMING declares as LOCAL_SERVER_PORT and LOCAL_SENDER_PORT.
   * A port that is taken is skipped for the next one; port 0 takes a free
   * port. local_osc_address is the address the socket listens on (a dotted
   * IPv4 address, "127.0.0.1" for this machine alone); every address of the
   * machine when empty. connect() throws if nothing can be bound there.
   */
  oscquery_mirror_protocol(
      std::string host, uint16_t local_osc_port = 10203,
      std::string local_osc_address = {});
  ~oscquery_mirror_protocol() override;

  bool pull(net::parameter_base&) override;
  std::future<void> pull_async(net::parameter_base&) override;
  void request(net::parameter_base&) override;
  bool push(const net::parameter_base&, const ossia::value& v) override;
  bool push_raw(const ossia::net::full_parameter_data& parameter_base) override;
  bool push_bundle(const std::vector<const ossia::net::parameter_base*>&) override;
  bool push_raw_bundle(const std::vector<ossia::net::full_parameter_data>&) override;
  bool push_bundle(std::span<ossia::bundle_element>) override;
  bool push_bundle_bounded(std::span<ossia::bundle_element>) override;
  bool observe(net::parameter_base&, bool) override;
  bool observe_quietly(net::parameter_base&, bool) override;
  bool update(net::node_base& b) override;
  bool echo_incoming_message(
      const ossia::net::message_origin_identifier& id,
      const ossia::net::parameter_base& addr, const value& val) override;

  std::future<void> update_async(net::node_base& b) override;

  void stop() override;
  void set_device(net::device_base& dev) override;
  ossia::net::device_base& get_device() const { return *m_device; }

  //! The name this client gives a server that takes CLIENT_NAME;
  //! the name of the device when empty. Set before the device.
  void set_client_name(std::string name) { m_clientName = std::move(name); }

  /**
   * @brief Run the commands registered in th event queue
   *
   * The data structures are not protected by locks since it may hurt
   * the performance on a tree, and hard to get right.
   * Instead, all the edition operations on a device should happen on a single
   * thread.
   * When edition operations are received from the network, they are put in a
   * queue.
   *
   * Run this function regularly in order to get the update of the device, for
   * instance in the event loop of your application.
   */
  void run_commands();

  /**
   * @brief Provide a callback for whenever an edition command is received
   *
   * This is an alternative way to calling runCommands() : a function
   * can be provided; it will be called every time a new command is received,
   * after it has been pushed.
   * This can be used to put the command in the application's main loop.
   */
  void set_command_callback(std::function<void()>);

  /**
   * For a device read and changed by the one thread that polls it
   * (ossia-max): every change of the tree, the tree read again by update()
   * and update_async() included, is applied only by run_commands() or
   * run_commands_for(), on that thread, never on a network thread. Set it
   * before the device is shared. From then on, the polling thread must not
   * wait in update(), which needs a poll to end: call update_async() and poll.
   * The tree read again is merged into the nodes there are (the nodes the
   * server no longer has are removed), not cleared and built again.
   */
  void set_polled(bool polled) noexcept { m_polled = polled; }
  bool polled() const noexcept { return m_polled; }

  /**
   * run_commands() for about `budget`: a large reading is applied node
   * by node across calls, each change in its order. True when more waits.
   */
  bool run_commands_for(std::chrono::microseconds budget);

  /**
   * @brief Request a new node from the server
   * @param Parent of the new node
   * @param Data of the new node
   */
  void request_add_node(net::node_base&, const ossia::net::parameter_data&);

  /**
   * @brief Request a node removal from the server
   * @param Node to be removed
   */
  void request_remove_node(net::node_base&);

  /**
   * @brief Request a node renaming from the server
   * @param Node to be removed and new name
   */
  void request_rename_node(net::node_base& node, const std::string& new_name);

  /**
   * @brief Define behavior when a node is removed : mark it as zombie if true
   * (default), remove it otherwise.
   * @param zombie_on_removed
   */
  //! Whether this client wrote that address within the last moments
  bool written_recently(const std::string& address);
  bool written_since(
      const std::string& address, std::chrono::steady_clock::time_point t);

  //! Asks the server for the value of a parameter nothing follows, without
  //! waiting for it: at most one request in flight for an address, and one
  //! per refresh_interval. A reader gets the last value known meanwhile.
  //! unless_fresh_tree: not asked either if a reading of the tree brought the
  //! value less than tree_fresh_window ago; for a bulk refresh only
  //! (refresh_followed_values), never for an explicit read, which may come
  //! after a change the server did not send (one it made before it applied
  //! the LISTEN of the reader).
  void refresh_unfollowed(const std::string& address, bool unless_fresh_tree = false);
  static constexpr std::chrono::milliseconds refresh_interval{100};

  //! Asks the server for the structure of path, values included, without
  //! waiting: one reading instead of a value read for each parameter under
  //! it. Not asked if a reading of path or of an ancestor is under way or to
  //! come, or was answered less than tree_fresh_window ago.
  void refresh_tree(const std::string& path);
  //! A value that came with a reading of the tree this recently is not read
  //! again by a bulk refresh (refresh_followed_values, refresh_tree)
  static constexpr std::chrono::milliseconds tree_fresh_window{1000};
  //! More parameters than this to read at once: their tree is read instead
  //! (refresh_followed_values)
  static constexpr std::size_t bulk_refresh_threshold = 32;

  //! The value reads of this mirror: those waiting to be sent, and since it
  //! was made those sent, failed, and cancelled because their node was removed
  struct value_read_stats
  {
    std::size_t queued{}, sent{}, failed{}, cancelled{};
  };
  value_read_stats get_value_read_stats() const;

  /**
   * After each LISTEN, the value is read again on the same WebSocket, behind
   * it (`<path>?VALUE&FULL_PATH`): the server answers once the LISTEN is
   * applied, so a value it changed in between is not lost. The answer is
   * matched to its read by its FULL_PATH, never by its rank. A value of that
   * parameter that arrives before the answer is newer than it: the answer is
   * then dropped. A server that answers nothing on the WebSocket within
   * listen_read_probe is read over HTTP from then on; a read it leaves
   * unanswered for listen_read_timeout is sent again over HTTP. More than
   * bulk_refresh_threshold reads sent over HTTP at once are one reading of
   * the tree of their common parent.
   */
  enum class listen_read_mode
  {
    unknown,
    websocket,
    http
  };
  listen_read_mode get_listen_read_mode() const;
  static constexpr std::chrono::milliseconds listen_read_probe{1000};
  static constexpr std::chrono::milliseconds listen_read_timeout{5000};

  void set_zombie_on_remove(bool zombie_on_remove)
  {
    m_zombie_on_remove = zombie_on_remove;
  }

  /**
   * @brief Get zombie on removed move
   * @return
   */
  bool get_zombie_on_remove() const noexcept { return m_zombie_on_remove; }

  host_info get_host_info() const noexcept;
  //! The server answered HOST_INFO with an object, since the last connect():
  //! get_host_info() holds what it said. Every member of HOST_INFO is
  //! optional, NAME included. May be read from any thread. HOST_INFO and the
  //! tree are asked at once, and neither waits for the other: when
  //! update_async's future is ready, HOST_INFO may still be on its way, and
  //! this becomes true when its answer is read.
  bool host_info_read() const noexcept
  {
    return m_hostInfoRead.load(std::memory_order_acquire);
  }

  /**
   * The largest JSON of the tree the mirror reads, in bytes: the namespace
   * that update() and update_async() read, and the subtree it reads after a
   * PATH_ADDED or a PATH_CHANGED. A larger one is not read past the limit, nor
   * past its header when the server gives its Content-Length, and nothing is
   * built from it: update_async's future gets a tree_too_large_error, and a
   * subtree is left as it was, with an error in the log. 1 GiB by default:
   * the tree of a Live set of 1.35 million leaves takes 269 MB, over the
   * 256 MiB the mirror stopped at before. Set it before the device; it may be
   * changed at any time, for the readings that start after.
   */
  static constexpr std::size_t default_max_tree_bytes = std::size_t(1) << 30;

  /**
   * The most leaves (nodes with a TYPE) of the tree the mirror builds, 0 for
   * no limit, the default. Counted on the JSON once read, before any node is
   * built: the namespace with more is not built, and update_async's future
   * gets a tree_too_large_error; a subtree read after a PATH_ADDED or a
   * PATH_CHANGED with more, counted alone, is left as it was, with an error in
   * the log. Set it before the device; it may be changed at any time.
   */
  void set_max_tree_leaves(std::size_t leaves) noexcept
  {
    m_maxTreeLeaves.store(leaves, std::memory_order_relaxed);
  }
  std::size_t max_tree_leaves() const noexcept
  {
    return m_maxTreeLeaves.load(std::memory_order_relaxed);
  }
  void set_max_tree_bytes(std::size_t bytes) noexcept
  {
    m_maxTreeBytes.store(bytes, std::memory_order_relaxed);
  }
  std::size_t max_tree_bytes() const noexcept
  {
    return m_maxTreeBytes.load(std::memory_order_relaxed);
  }

  /**
   * How long the server has sent nothing of the tree being read: what a caller
   * that waits for update_async's future counts to give up, a large tree
   * taking as long as it takes to come. 0 while the tree received is built;
   * counted again once that is over, for an answer that was no tree. The
   * request itself is given up after 30 s of silence, and the future then gets
   * a connection_error. May be read from any thread.
   */
  std::chrono::milliseconds tree_silence() const noexcept;

  //! The UDP port bound for OSC, the one the system chose for port 0; 0
  //! before connect()
  int get_local_osc_port() const noexcept { return m_osc_bound_port; }

  bool connected() const noexcept override { return m_hasWS; }
  void connect() override;

private:
  friend struct http_answer;
  friend struct http_host_info_answer;
  friend struct http_namespace_answer;
  friend struct http_path_answer;
  friend struct http_path_error;
  friend struct http_namespace_error;
  friend struct http_value_answer;
  friend struct http_value_error;

  void init();
  using connection_handler = std::weak_ptr<void>;
  bool on_WSMessage(connection_handler hdl, const std::string& message);
  // The structure of an address that changed, and what comes of it
  void read_path(const std::string& path);
  void on_path_read(const std::string& path, const std::string& message);
  void on_path_gone(const std::string& path);
  // The namespace could not be read: update_async's future gets the error
  void on_namespace_failed(unsigned int status, const std::string& error);
  // The namespace, or a subtree, larger than max_tree_bytes() or with more
  // leaves than max_tree_leaves(): nothing is built from it
  void on_namespace_too_large(
      tree_too_large_error::limit_kind kind, std::size_t limit, std::size_t counted);
  void on_subtree_too_large(
      const std::string& path, tree_too_large_error::limit_kind kind, std::size_t limit,
      std::size_t counted);
  // The leaves of a tree read, over max_tree_leaves(): 0 when within it
  std::size_t leaves_over_limit(const rapidjson::Value& tree) const;
  bool on_BinaryWSMessage(connection_handler hdl, const std::string& message);
  void
  on_OSCMessage(const oscpack::ReceivedMessage& m, const oscpack::IpEndpointName& ip);

  void cleanup_connections();

  void http_send_message(const std::string& str);
  void http_send_message(const rapidjson::StringBuffer& str);

  // The HTTP requests of the mirror go through two queues, one request at a
  // time in each, so at most two connections at a time: the readings of the
  // tree (the namespace, the structure of an address that changed), and the
  // rest (values, HOST_INFO, commands), in the order they were asked.
  struct http_queues;
  std::shared_ptr<http_queues> m_queues;
  void queue_value_request(std::string target);
  void pump_value_queue();
  // HOST_INFO has its own answer: nothing in it is required, so nothing in it
  // tells it from another message
  void queue_host_info_request();
  void on_host_info_answer(const std::string& message);
  void on_host_info(const rapidjson::Value& data);

  // A read of the value at an address, in the queue of the values: its answer
  // (the value alone) goes to that address, whatever came before it; who waits
  // for it (pull_async) is told then, or of the failure
  // after_listen: the read that follows a LISTEN, sent over HTTP; dropped if
  // a value of that address arrives before its answer
  struct value_read;
  void queue_value_read(
      std::string address, std::optional<std::promise<void>> promise, bool only_if_changed,
      bool after_listen = false, bool first_of_new = false,
      std::optional<ossia::value> unless_changed_from = std::nullopt);

  // The reads that follow a LISTEN (see listen_read_mode)
  struct listen_reads;
  std::shared_ptr<listen_reads> m_listenReads;
  // The answers that give a parameter its first value, applied one at a time
  // when the mirror is not polled
  std::recursive_mutex m_firstValueMutex;
  void read_after_listen(const std::string& address, const ossia::value& current);
  // A text message of the WebSocket that answers such a read: true when it is
  // one, matched or not, so that it is never taken for a namespace
  bool on_listen_read_answer(const std::shared_ptr<rapidjson::Document>& doc);
  // A value of address came: a read of it still unanswered is older
  void listen_value_arrived(std::string_view address);
  // Whether the read of address sent at `sent` was overtaken by a value, as
  // it is applied: it is then done
  void arm_listen_read_timer();
  // A value read of that address queued or under way, over HTTP
  bool value_read_pending(const std::string& address);
  void check_listen_reads();
  void read_over_http(const std::vector<std::pair<std::string, ossia::value>>& reads);
  void on_value_read(const std::shared_ptr<value_read>& r, const std::string& message);
  void on_value_read_failed(
      const std::shared_ptr<value_read>& r, unsigned int status, const std::string& error,
      const std::string& target);
  // True when the value of the parameter was set
  bool apply_value(const value_read& r, const rapidjson::Value& data);
  // The errors of value reads: one line, then at most one a second that says
  // how many failed since
  void log_value_read_error(const std::string& what);
  void flush_value_read_errors();
  // path and what is under it is removed: its value reads still to send are
  // dropped, and a 404 for one sent is not an error for 10 s
  void cancel_value_reads(const std::string& path);
  bool removed_recently(const std::string& address);
  // A reading of the tree at path was answered: the values under it are fresh
  // for tree_fresh_window
  void note_tree_read(const std::string& path);
  bool fresh_from_tree(const std::string& address);
  // A reading of the structure of path (of the namespace when name_space):
  // not asked if a reading of path or of an ancestor is still to be asked;
  // if one is under way, asked before this and not answered yet, that one is
  // asked once more.
  void queue_tree_reading(std::string path, bool name_space);
  void pump_tree_queue();
  // The reading under way has its answer, not applied yet
  void on_tree_answered();
  // PATH_ADDED gives an address and nothing else. A server of this library
  // then describes the node (ATTRIBUTES_CHANGED) and what is under it
  // (PATH_ADDED); another one says no more, as the proposal has it. A node
  // still empty added_settle_delay after it was added is asked for.
  static constexpr std::chrono::milliseconds added_settle_delay{200};
  void note_path_added(std::string path);
  void listen_again(const std::string& path);
  void arm_added_timer();
  void check_added_paths();

  void ws_send_message(const std::string& str);
  void ws_send_binary_message(const std::string& str);
  void ws_send_message(const rapidjson::StringBuffer& str);
  bool query_connected();
  void query_stop();

  void on_nodeRenamed(const ossia::net::node_base& n, std::string oldname);
  void on_attributeModified(ossia::net::node_base& n, const std::string& attribute);

  // R20 of spec/: LISTEN goes for a function only to a server that declares
  // LISTEN_CALLS, and only where the attribute is true. HOST_INFO, the tree and
  // the callbacks of the host come in any order: asked again after each.
  void follow_calls(const ossia::net::parameter_base& p);
  void follow_all_calls();

  void start_http();

  void on_ws_disconnected()
  {
    m_hasWS = false;
    if(auto target = m_oscPending.exchange(0))
      m_oscTarget = target;
  }

  template <typename Parameters>
  bool push_bundle_impl(const Parameters& parameters, bool bounded = false);

  // A server that does not answer crossings leaves the client with its own
  // value after the server's crossed it: a value received less than
  // crossing_window after a write of ours, and different from it, is read
  // again from the server settle_delay later.
  struct crossing_state;
  std::shared_ptr<crossing_state> m_crossing;
  void record_sent(const std::string& address, const ossia::value& v);
  void reread_if_crossed(const ossia::net::parameter_base& param, const ossia::value& sent);
  void check_crossing(std::string_view address);
  void arm_reread(const std::string& address, std::chrono::steady_clock::time_point now);
  // A value of address comes from the server, before it is applied; and
  // whether one came since t
  void note_received(std::string_view address);
  bool received_since(const std::string& address, std::chrono::steady_clock::time_point t);

  // The one UDP socket of OSC: it receives, and sends to m_oscTarget
  std::unique_ptr<osc::receiver> m_oscServer;
  // Where the server takes OSC over UDP, once HOST_INFO told it: bit 48 set,
  // then its IPv4 address and its port; 0 until then (the values then go over
  // the WebSocket)
  std::atomic<uint64_t> m_oscTarget{0};
  // The same, read in HOST_INFO while values written before still wait on the
  // WebSocket: m_oscTarget once they have left, or once the WebSocket is gone
  std::atomic<uint64_t> m_oscPending{0};
  void start_udp(uint64_t target) noexcept;
  bool osc_udp_ready() const noexcept { return m_oscTarget.load() != 0; }
  void osc_udp_send(const char* data, std::size_t size);
  std::unique_ptr<ossia::net::websocket_client_interface> m_websocketClient;
  std::atomic_bool m_hasWS{};

  // Listening status of the local software
  net::listened_parameters m_listening;
  // The server declares LISTEN_CALLS, since the last connect()
  std::atomic_bool m_serverListensCalls{};
  // The functions LISTEN was sent for, over this connection
  std::mutex m_callsMutex;
  std::set<std::string, std::less<>> m_callsFollowed;

  ossia::net::device_base* m_device{};
  std::string m_clientName;

  std::mutex m_namespaceMutex;
  std::promise<void> m_namespacePromise;

  struct get_osc_promise
  {
    std::promise<void> promise;
    ossia::net::parameter_base* address{};
  };
  // The reads of a parameter nothing follows, by address: the last request
  // and its answer to come
  struct unfollowed_read
  {
    std::chrono::steady_clock::time_point asked{};
    std::future<void> answer;
  };
  std::mutex m_unfollowedMutex;
  std::unordered_map<std::string, unfollowed_read> m_unfollowed;

  // The values read again after an ATTRIBUTES_CHANGED, by address, until the
  // answer comes (or for 1 s): one read at a time for an address.
  std::mutex m_attributeReadsMutex;
  std::unordered_map<std::string, std::chrono::steady_clock::time_point> m_attributeReads;
  // The changes of the tree and what comes of them, put by the WebSocket
  // thread, the HTTP thread and the client's own, applied by run_commands in
  // the order they came: a single-producer queue is not made for several
  // threads, and the multi-producer one keeps the order of each thread only.
  struct command_queue
  {
    std::mutex mutex;
    std::deque<std::function<void()>> commands;
    void enqueue(std::function<void()> f)
    {
      std::lock_guard lock{mutex};
      commands.push_back(std::move(f));
    }
    bool try_dequeue(std::function<void()>& f)
    {
      std::lock_guard lock{mutex};
      if(commands.empty())
        return false;
      f = std::move(commands.front());
      commands.pop_front();
      return true;
    }
    std::size_t size_approx()
    {
      std::lock_guard lock{mutex};
      return commands.size();
    }
  };
  command_queue m_functionQueue;
  // A reading being applied in slices, then the next ones: the polling thread only
  struct tree_job;
  std::deque<std::shared_ptr<tree_job>> m_jobs;
  std::atomic_bool m_polled{false};
  std::function<void()> m_commandCallback;

  std::thread m_wsThread;
  std::string m_queryHost;
  std::string m_queryPort;
  std::string m_httpHost;
  int m_osc_port{};
  std::string m_osc_address;
  std::atomic<int> m_osc_bound_port{0};

  std::unique_ptr<http_client_context> m_http;
  host_info m_host_info;
  mutable std::mutex m_host_info_mutex;
  std::atomic_bool m_hostInfoRead{};
  std::atomic<std::size_t> m_maxTreeBytes{default_max_tree_bytes};
  std::atomic<std::size_t> m_maxTreeLeaves{};
  // When the server last sent something of a tree, on the steady clock; 0
  // while the tree received is built
  std::atomic<std::chrono::steady_clock::rep> m_treeHeard{
      std::chrono::steady_clock::now().time_since_epoch().count()};
  void on_tree_heard() noexcept;

  ossia::net::message_origin_identifier m_id;

  void set_feedback(bool fb) override;
  std::atomic<bool> m_feedback{true};
  bool m_zombie_on_remove{true};
};

//! Use this function to load a device preset in the OSCQuery format.
//! The value to give someone who reads a parameter. On a mirror, a parameter
//! nothing follows gets no value from the server, which sends only what is
//! listened to: it is asked for, without waiting, at most every
//! refresh_interval, and the last value known is given meanwhile. To follow a
//! value, put a callback on the parameter (ossia.remote, Ossia.Remote): the
//! server then sends each value as it changes.
OSSIA_EXPORT ossia::value read_followed_value(ossia::net::parameter_base& param);

//! read_followed_value for many parameters, without the values: for each
//! mirror, more than bulk_refresh_threshold to ask for, the tree under the
//! deepest node that holds them all is read once instead (refresh_tree). For a
//! namespace or a search.
OSSIA_EXPORT void
refresh_followed_values(const std::vector<ossia::net::parameter_base*>& params);

OSSIA_EXPORT void load_oscquery_device(ossia::net::device_base& dev, std::string json);
}
}
