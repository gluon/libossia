#pragma once
#include <ossia/detail/json_fwd.hpp>
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/detail/mutex.hpp>
#include <ossia/network/base/listening.hpp>
#include <ossia/network/base/protocol.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/oscquery/detail/function_calls.hpp>
#include <ossia/network/oscquery/detail/relayed_bundle.hpp>
#include <ossia/network/oscquery/detail/sent_values.hpp>
#include <ossia/network/sockets/websocket_reply.hpp>
#include <ossia/network/zeroconf/zeroconf.hpp>

#include <ossia/detail/hash_map.hpp>

#include <nano_signal_slot.hpp>

#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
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
struct oscquery_client;
using clients = std::vector<std::unique_ptr<oscquery_client>>;
//! Implementation of an oscquery server.
class OSSIA_EXPORT oscquery_server_protocol final : public ossia::net::protocol_base
{
  friend class query_answerer;
  friend class get_query_answerer;
  friend struct json_query_answerer;

public:
  using connection_handler = std::weak_ptr<void>;
  oscquery_server_protocol(uint16_t osc_port = 1234, uint16_t ws_port = 5678);
  ~oscquery_server_protocol() override;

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
  void run_commands();
  void set_device(net::device_base& dev) override;
  void stop() override;
  ossia::net::device_base& get_device() const { return *m_device; }

  int get_osc_port() const { return m_oscPort; }

  int get_ws_port() const { return m_wsPort; }

  //! The answer to ?PEERS, an optional extension to the OSCQuery proposal
  //! declared in the EXTENSIONS of HOST_INFO, as the asio server gives it:
  //! {"CLIENTS": [...], "SENDERS": [...]}. A client: IP, PORT (TCP), NAME
  //! (given with CLIENT_NAME), OSC_PORT and SENDER_PORT (its UDP ports, if
  //! it streams), LISTEN (the addresses it asked for), PACKETS (the OSC
  //! packets it sent); what the server cannot fill is omitted. A sender, a
  //! UDP source that is none of the clients, the last 256 to send, most
  //! recent first: IP, PORT, PACKETS, LAST_MS (since its last packet).
  std::string query_peers();

  template <typename F>
  void for_each_client(F&& f) const
      noexcept(noexcept(f(std::declval<const oscquery_client&>())))
  {
    ossia::lock_t lck{m_clientsMutex};
    for(auto& clt : m_clients)
    {
      f(*clt);
    }
  }

  Nano::Signal<void(const std::string&)> onClientConnected;
  Nano::Signal<void(const std::string&)> onClientDisconnected;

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

  void disable_zeroconf();
  void set_zeroconf_servers(
      net::zeroconf_server oscquery_server, net::zeroconf_server osc_server);

  //! A client's write that comes less than this after the server sent it a
  //! different value on that address gets the server's final value back, to
  //! that client only: crossed writes end on the same value. 0 turns it off.
  static constexpr std::chrono::milliseconds default_crossing_window{100};
  void set_crossing_window(std::chrono::milliseconds window) noexcept
  {
    m_crossingWindow.store(window.count(), std::memory_order_relaxed);
  }
  std::chrono::milliseconds crossing_window() const noexcept
  {
    return std::chrono::milliseconds{m_crossingWindow.load(std::memory_order_relaxed)};
  }

private:
  // A value the server sent on its own (a local change, another client's
  // value it forwards), to every client but skipped
  void record_sent(std::string address, const ossia::value& v, uintptr_t skipped = 0);
  // Before a write of origin to address is applied: the value the server
  // sent it there within the crossing window, if any
  std::optional<ossia::value> sent_within_window(std::string_view address, uintptr_t origin);
  // After the write: its answer, when it left the address with another value
  // than sent. The answer opens no window.
  void answer_crossing(std::string_view address, uintptr_t origin, const ossia::value& sent);

  // A bundle to a client: over UDP when it streams and nothing in it is
  // critical, over its WebSocket otherwise
  void write_to(
      oscquery_client& client, std::string_view data, bool critical, int calls = 0);
  template <typename Elements, typename AddressOf, typename Send>
  bool write_to_listeners(Elements& elements, AddressOf address_of, Send send);

  // List of connected clients. The lock of the clients is released on
  // return: stop() may free the client meanwhile. To use it, look it up
  // under m_clientsMutex, as json_query_answerer does.
  oscquery_client* find_client(const connection_handler& hdl);

  void add_node(std::string_view path, const string_map<std::string>& parameters);
  void remove_node(std::string_view path, const std::string& node);
  void rename_node(std::string_view node, const std::string& new_name);

  // OSC callback
  struct osc_message_handler;
  void on_OSCMessage(const oscpack::ReceivedMessage& m, oscpack::IpEndpointName ip);
  // A message from a client: origin is its connection, 0 when unknown; a
  // value its device echoes is not sent back to it
  void on_osc_message_from(const oscpack::ReceivedMessage& m, uintptr_t origin);

  // CLIENT_NAME: true when doc is one
  bool on_client_name(const connection_handler& hdl, const rapidjson::Document& doc);
  // A datagram from a source that is none of the clients
  void record_sender(const std::string& ip, uint16_t port);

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

  void update_zeroconf();
  // Exceptions here will be catched by the server
  // which will set appropriate error codes.
  ossia::net::server_reply
  on_WSrequest(const connection_handler& hdl, const std::string& message);
  ossia::net::server_reply
  on_BinaryWSrequest(const connection_handler& hdl, const std::string& message);

  std::unique_ptr<osc::receiver> m_oscServer;
  std::unique_ptr<ossia::net::websocket_server_interface> m_websocketServer;

  net::zeroconf_server m_zeroconfServerWS;
  net::zeroconf_server m_zeroconfServerOSC;

  // Listening status of the local software
  net::listened_parameters m_listening;

  // The clients connected to this server
  clients m_clients TS_GUARDED_BY(m_clientsMutex);

  ossia::net::device_base* m_device{};

  // Where the websocket server lives
  std::thread m_serverThread;

  // To lock m_clients
  mutable mutex_t m_clientsMutex;

  // The local ports
  uint16_t m_oscPort{};
  uint16_t m_wsPort{};

  bool m_echo{};
  bool m_disableZeroconf{};
  // See set_apply_access
  std::atomic_bool m_applyAccess{true};

  // TODO could we make an intermediate base class for oscquery_{server,mirror}
  // that hold that function queue and other shared members/methods ?

  // function queue to hold ws callback
  // and avoid tree to be modified on another thread
  ossia::spsc_queue<std::function<void()>> m_functionQueue;

  // The values of a bundle that a client wrote, for the others: they wait
  // until it is applied, see detail/relayed_bundle.hpp
  friend class ossia::oscquery::detail::applied_bundle<oscquery_server_protocol>;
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
}

class OSSIA_EXPORT oscquery_device
{
public:
  oscquery_device(
      uint16_t osc_port = 1234, uint16_t ws_port = 5678, std::string name = "oscquery");

  ~oscquery_device();

  ossia::net::generic_device device;
  ossia::oscquery::oscquery_server_protocol& protocol;
};
}
