#pragma once
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/detail/mutex.hpp>
#include <ossia/network/base/listening.hpp>
#include <ossia/network/base/protocol.hpp>
#include <ossia/network/context_functions.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/oscquery/detail/function_calls.hpp>
#include <ossia/network/oscquery/detail/relayed_bundle.hpp>
#include <ossia/network/oscquery/detail/sent_values.hpp>
#include <ossia/network/sockets/websocket_common.hpp>
#include <ossia/network/sockets/websocket_reply.hpp>
#include <ossia/network/zeroconf/zeroconf.hpp>
#include <ossia/protocols/osc/osc_factory.hpp>

#include <nano_signal_slot.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
namespace osc
{
template <typename T>
class sender;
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
class websocket_server_interface;
}
namespace oscquery
{
class query_answerer;
class get_query_answerer;
struct json_query_answerer;
}
namespace oscquery_asio
{
struct oscquery_client;
using clients = std::vector<std::unique_ptr<oscquery_client>>;
//! Implementation of an oscquery server.
class OSSIA_EXPORT oscquery_server_protocol_base : public ossia::net::protocol_base
{
  friend struct oscquery_client;
  friend class ossia::oscquery::query_answerer;
  friend class ossia::oscquery::get_query_answerer;
  friend struct ossia::oscquery::json_query_answerer;

public:
  using connection_handler = std::weak_ptr<void>;

  // Use oscquery_server_protocol_with_osc
  explicit oscquery_server_protocol_base(
      ossia::net::network_context_ptr ctx, uint16_t, uint16_t)
      = delete;

  //! bind: the address the WebSocket server listens on, every interface by
  //! default; on another one, the server is not announced over mDNS
  oscquery_server_protocol_base(
      ossia::net::network_context_ptr ctx,
      const std::vector<ossia::net::osc_server_configuration>& conf, uint16_t ws_port,
      bool forceWS, std::string bind = "0.0.0.0");
  ~oscquery_server_protocol_base() override;

  bool pull(net::parameter_base&) override;
  std::future<void> pull_async(net::parameter_base&) override;
  void request(net::parameter_base&) override;
  bool push(const net::parameter_base&, const ossia::value& v) override;
  bool push_raw(const ossia::net::full_parameter_data& parameter_base) override;
  bool push_bundle(const std::vector<const ossia::net::parameter_base*>&) override;
  bool push_raw_bundle(const std::vector<ossia::net::full_parameter_data>&) override;
  bool push_bundle(std::span<ossia::bundle_element>) override;
  bool push_bundle_bounded(std::span<ossia::bundle_element>) override;
  bool echo_incoming_message(
      const ossia::net::message_origin_identifier&, const ossia::net::parameter_base&,
      const ossia::value& v) override;
  bool observe(net::parameter_base&, bool) override;
  bool observe_quietly(net::parameter_base&, bool) override;
  bool update(net::node_base& b) override;

  void set_device(net::device_base& dev) override;
  void stop() override;
  ossia::net::device_base& get_device() const noexcept { return *m_device; }

  //! The port of the WebSocket and HTTP server: once the server listens, the
  //! one the system chose when it was given 0
  int get_ws_port() const noexcept { return m_wsPort.load(std::memory_order_acquire); }

  //! Calls f with each client connected, under the lock of the clients, as
  //! ossia::oscquery::oscquery_server_protocol::for_each_client does
  template <typename F>
  void for_each_client(F&& f)
  {
    lock_t lock(m_clientsMutex);
    for(const auto& c : m_clients)
      f(static_cast<const oscquery_client&>(*c));
  }

  //! The address the server listens on, "0.0.0.0" for every interface
  const std::string& get_bind() const noexcept { return m_bind; }
  bool bound_to_every_interface() const noexcept
  {
    return m_bind.empty() || m_bind == "0.0.0.0";
  }

  bool force_ws() const noexcept { return m_forceWS.load(std::memory_order_relaxed); }
  void set_force_ws(bool forceWS) noexcept;

  //! Whether the answers to the HTTP requests that read a subtree, the GETs
  //! without a query, are built on a thread of their own; off by default. See
  //! ossia::net::websocket_server_beast::set_build_apart: on, the thread of
  //! the network context answers HOST_INFO, WebSocket and OSC meanwhile, and
  //! the tree is read on two threads at once.
  void set_build_apart(bool apart) noexcept;
  bool build_apart() const noexcept;

  //! The origins of the web pages this server answers, besides those of this
  //! machine and of its local network: "http://example.org:8080", "null" for
  //! a page opened from a file, "*" for every page, as in ossia. A page of
  //! another site is answered 403, over HTTP as over the WebSocket: a browser
  //! lets any site open a WebSocket here. A program that is not a browser
  //! sends no origin, and is answered. None by default. See web_origin_rule,
  //! in ossia/network/oscquery/detail/web_origin.hpp.
  void set_allowed_origins(const std::vector<std::string>& origins);

  /**
   * @brief Whether the server applies the ACCESS of its parameters to what
   * clients do, as the OSCQuery proposal says.
   *
   * With this on, what a client writes to a read-only parameter (by OSC, over
   * UDP or WebSocket, or by JSON) is ignored, and the value of a write-only
   * parameter is read by no client: not served to an attribute query, not in
   * the tree, not sent to the clients that listen to it. For a host whose
   * parameters have an access mode its clients must keep to (a server
   * exposing measurements that clients must not overwrite). On by default in
   * this fork; off, clients write and read every parameter, as in ossia.
   */
  void set_apply_access(bool b) noexcept { m_applyAccess = b; }
  bool get_apply_access() const noexcept { return m_applyAccess; }

  /**
   * @brief The functions, rule R20 of spec/rules.md.
   *
   * A function is a parameter that can only be written with the attribute
   * LISTEN_CALLS, true or false: ossia::net::set_listen_calls(node, true).
   * With true, each call accepted goes to the clients that listen to it, its
   * author excepted, whether the device echoes or not; push_value on it is a
   * call of the host, for every client that listens.
   *
   * Without a judge, a call is accepted as it is received: it is sent on, then
   * applied to the parameter. With one, each call of a client to a function is
   * given to it, on the thread that received the call, and waits for
   * accept_call or refuse_call, from any thread, the judge included:
   * accept_call sends it on, then applies it. The judge gets the arguments as
   * the client wrote them, out of RANGE too, and those are what it accepts;
   * the client, and when the call arrived. At most 4096 calls wait, 5 s each:
   * past one or the other, a call is refused. A null judge, the default,
   * judges nothing.
   */
  using call_judge = ossia::oscquery::detail::judged_calls::judge;
  //! judged: the functions whose calls go to the judge, all of them without
  //! it; the calls of the others are accepted as they come. Called on the
  //! thread that received the call.
  void set_call_judge(
      call_judge judge, ossia::oscquery::detail::judged_calls::filter judged = {});
  //! false when the call does not wait any more, answered already or too late,
  //! or when its function is gone
  bool accept_call(uint64_t call);
  bool refuse_call(uint64_t call);
  //! The client an identifier stands for (message_origin_identifier, the call
  //! of a judge), as "address:port" of its WebSocket connection, an IPv6
  //! address between brackets: IP and PORT of ?PEERS. Empty when it left, or
  //! for 0.
  std::string client_endpoint(uintptr_t client);
  //! The calls refused since the server was made, by the host or by the server
  uint64_t calls_refused();
  //! The calls left out for clients that read too slowly, since the server was
  //! made. ?PEERS gives it for each client, CALLS_LOST.
  uint64_t calls_lost();
  //! The bytes of calls that may wait to be written to one client, 16 MiB by
  //! default: past it, calls are left out for that client
  void set_calls_queue_limit(std::size_t bytes);

  //! A value a client writes less than this after the server sent it a
  //! different value on the same address crossed that value: the client
  //! applied the server's value after it sent its own, which the server
  //! applied last. The server then sends that client its final value, so
  //! that both hold it. 0 turns it off.
  static constexpr std::chrono::milliseconds default_crossing_window{100};
  void set_crossing_window(std::chrono::milliseconds window) noexcept
  {
    m_crossingWindow.store(window.count(), std::memory_order_relaxed);
  }
  std::chrono::milliseconds crossing_window() const noexcept
  {
    return std::chrono::milliseconds{m_crossingWindow.load(std::memory_order_relaxed)};
  }

  /**
   * @brief A filter of the addresses that clients send OSC to, over UDP or in
   * binary WebSocket frames.
   *
   * Called with the address of each message of a packet, those of its
   * bundles included, before any value of the packet is applied. One address
   * refused drops the whole packet: no message of it is applied, and
   * osc_packets_refused() grows by one. A packet too malformed for its
   * addresses to be read is refused too. ossia::traversal::is_pattern tells a
   * pattern (`*`, `?`, `[]`, `{}`, `//`) from an address, for a host that
   * refuses patterns:
   *   server.set_osc_address_filter([](std::string_view a) {
   *     return !ossia::traversal::is_pattern(a); });
   * Empty by default: every packet is applied, patterns included, as in
   * ossia. Set it before the clients write; it may be changed at any time,
   * from any thread, and a packet already being read keeps the filter it
   * started with. Called on the thread of the network context: it must not
   * block. The text messages of the WebSocket (JSON) are not filtered.
   */
  using osc_address_filter = std::function<bool(std::string_view address)>;
  void set_osc_address_filter(osc_address_filter filter);
  //! The OSC packets the filter refused since the server was made
  uint64_t osc_packets_refused() const noexcept
  {
    return m_oscPacketsRefused.load(std::memory_order_relaxed);
  }

  const std::vector<ossia::net::osc_server_configuration>&
  get_transports() const noexcept
  {
    return m_oscConf;
  }

  //! The answer to ?PEERS, declared in the EXTENSIONS of HOST_INFO:
  //! {"CLIENTS": [...], "SENDERS": [...]}. A client: IP, PORT (TCP), NAME
  //! (given with CLIENT_NAME, if any), OSC_PORT and SENDER_PORT (its UDP
  //! ports, if it streams), LISTEN (the addresses it asked for), PACKETS (the
  //! OSC packets it sent). A sender, a UDP source that is none of the clients,
  //! of the last 256 to send, most recent first: IP, PORT, PACKETS, LAST_MS
  //! (since its last packet). What the server cannot fill is omitted.
  std::string query_peers();

  Nano::Signal<void(const std::string&)> onClientConnected;
  Nano::Signal<void(const std::string&)> onClientDisconnected;

protected:
  explicit oscquery_server_protocol_base(ossia::net::network_context_ptr ctx) = delete;

  // OSC callback. origin: the client the message comes from, 0 when unknown;
  // a value its device echoes is not sent back to it.
  void on_osc_message(const oscpack::ReceivedMessage& m, uintptr_t origin);
  void process_raw_osc_data(const char* data, std::size_t sz, uintptr_t origin);
  // The client connected from that IPv4 address (in host order) whose OSC
  // sender has that UDP port (LOCAL_SENDER_PORT of its START_OSC_STREAMING),
  // 0 if none.
  uintptr_t client_of_sender(unsigned long address, int port);
  // A UDP packet of a source that is none of the clients
  void record_sender(const std::string& ip, uint16_t port);
  // CLIENT_NAME, a text command a client sends on the WebSocket to give its
  // name; true if the message was one
  bool on_client_name(const connection_handler& hdl, const rapidjson::Document& doc);

  // A value the server sent on its own (a local change, another client's
  // value it forwards), to every client but skipped
  void record_sent(std::string address, const ossia::value& v, uintptr_t skipped = 0);
  // Before a write of origin to address is applied: the value the server
  // sent it there within the crossing window, if any
  std::optional<ossia::value> sent_within_window(std::string_view address, uintptr_t origin);
  // After the write: its answer, when it left the address with another value
  // than sent. The answer opens no window.
  void answer_crossing(std::string_view address, uintptr_t origin, const ossia::value& sent);

  // List of connected clients. The lock of the clients is released on
  // return: stop() may free the client meanwhile. To use it, look it up
  // under m_clientsMutex, as json_query_answerer does.
  oscquery_client* find_client(const connection_handler& hdl);

  void add_node(std::string_view path, const string_map<std::string>& parameters);
  void remove_node(std::string_view path, const std::string& node);
  void rename_node(std::string_view node, const std::string& new_name);

  // Websocket callbacks
  void on_connectionOpen(const connection_handler& hdl);
  void on_connectionClosed(const connection_handler& hdl);

  // Local device callback
  void on_nodeCreated(const ossia::net::node_base&);
  void on_nodeRemoved(const ossia::net::node_base&);
  void on_parameterChanged(const ossia::net::parameter_base&);
  void on_attributeChanged(const ossia::net::node_base&, std::string_view attr);
  void on_nodeRenamed(const ossia::net::node_base& n, std::string oldname);

  template <typename T>
  bool push_impl(const T& addr, const ossia::value& v);

  void write_to(
      oscquery_client& client, std::string_view data, bool critical, int calls = 0);
  template <typename Elements, typename AddressOf, typename Send>
  bool write_to_listeners(Elements& elements, AddressOf address_of, Send send);

  void update_zeroconf();
  // Exceptions here will be catched by the server
  // which will set appropriate error codes.
  ossia::net::server_reply
  on_text_ws_message(const connection_handler& hdl, const std::string& message);
  ossia::net::server_reply
  on_binary_ws_message(const connection_handler& hdl, const std::string& message);

  ossia::net::network_context_ptr m_context;

  std::unique_ptr<ossia::net::websocket_server_interface> m_websocketServer;

  net::zeroconf_server m_zeroconfServerWS;

  // What we expose over OSC
  std::vector<ossia::net::osc_server_configuration> m_oscConf;

  // Listening status of the local software
  net::listened_parameters m_listening;

  // The clients connected to this server
  clients m_clients;
  std::atomic_int m_clientCount{};

  ossia::net::device_base* m_device{};

  // To lock m_clients
  mutex_t m_clientsMutex;

  // The local ports. The WebSocket one is the one asked for until the server
  // listens, then the one it listens on: written by set_device, read by the
  // thread of the context (HOST_INFO)
  std::atomic<uint16_t> m_wsPort{};
  std::string m_bind;
  bool m_wsListens{};

  // Will only send changes through WS
  std::atomic_bool m_forceWS{};

  // See set_apply_access
  std::atomic_bool m_applyAccess{true};

  // The values of a bundle that a client wrote, for the others: they wait
  // until it is applied, see detail/relayed_bundle.hpp
  friend class ossia::oscquery::detail::applied_bundle<oscquery_server_protocol_base>;
  void bundle_applied(const void* packet) noexcept;
  // Sends what waits. Clients locked, before anything else is sent to them
  void send_relayed();
  ossia::oscquery::detail::relayed_bundle m_relayed;

  // A call, to the clients that listen to it, its author excepted. packet: the
  // one it was received in, null for any other
  void send_call(
      const std::string& address, std::string message, bool critical, uintptr_t author,
      const void* packet = nullptr);
  bool on_call(
      ossia::net::parameter_base& p, const ossia::value& v, const ossia::value& written,
      uintptr_t author);
  ossia::oscquery::detail::call_receiver m_onCall
      = [this](ossia::net::parameter_base& p, const ossia::value& v,
               const ossia::value& written, uintptr_t author) {
    return on_call(p, v, written, author);
  };
  ossia::oscquery::detail::judged_calls m_judgedCalls;

  // By address, the last value the server sent each client on its own
  ossia::oscquery::detail::sent_values m_sent;
  std::atomic<int64_t> m_crossingWindow{default_crossing_window.count()};

  // See set_osc_address_filter. m_hasOscFilter spares the lock to a server
  // without one.
  std::shared_ptr<const osc_address_filter> osc_filter() const;
  mutable std::mutex m_oscFilterMutex;
  std::shared_ptr<const osc_address_filter> m_oscFilter;
  std::atomic_bool m_hasOscFilter{};
  std::atomic<uint64_t> m_oscPacketsRefused{};

  struct sender_stats
  {
    std::string ip;
    uint16_t port{};
    int64_t packets{};
    std::chrono::steady_clock::time_point last;
  };
  // The UDP sources that are none of the clients, by "ip:port": past
  // max_senders, the one silent for the longest goes
  static constexpr std::size_t max_senders = 256;
  std::mutex m_sendersMutex;
  std::unordered_map<std::string, sender_stats> m_senders;
};

class OSSIA_EXPORT oscquery_server_protocol : public oscquery_server_protocol_base
{
public:
  struct osc_receiver_impl;
  //! bind: the address both ports listen on, every interface by default
  explicit oscquery_server_protocol(
      ossia::net::network_context_ptr ctx, uint16_t osc_port = 1234,
      uint16_t ws_port = 5678, bool forceWS = false, std::string bind = "0.0.0.0");
  ~oscquery_server_protocol();

  void update_zeroconf();
  void set_device(net::device_base& dev) override;
  void stop() override;
  //! The OSC (UDP) port: once the server listens, the one the system chose
  //! when it was given 0
  int get_osc_port() const noexcept { return m_oscPort; }

private:
  uint16_t m_oscPort{};
  std::unique_ptr<osc_receiver_impl> m_oscServer;

  net::zeroconf_server m_zeroconfServerOSC;
};
}
}
