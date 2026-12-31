// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "oscquery_server_asio.hpp"

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/mutex.hpp>
#include <ossia/detail/string_map.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/osc_address.hpp>
#include <ossia/network/common/network_logger.hpp>
#include <ossia/network/common/node_visitor.hpp>
#include <ossia/network/context.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/generic/generic_node.hpp>
#include <ossia/network/generic/generic_parameter.hpp>
#include <ossia/network/osc/detail/osc.hpp>
#include <ossia/network/osc/detail/osc_1_1_extended_policy.hpp>
#include <ossia/network/osc/detail/osc_packet_processor.hpp>
#include <ossia/network/osc/detail/osc_receive.hpp>
#include <ossia/network/osc/detail/osc_value_write_visitor.hpp>
#include <ossia/network/osc/detail/receiver.hpp>
#include <ossia/network/osc/detail/sender.hpp>
#include <ossia/network/oscquery/detail/get_query_parser.hpp>
#include <ossia/network/oscquery/detail/json_query_parser.hpp>
#include <ossia/network/oscquery/detail/json_writer.hpp>
#include <ossia/network/oscquery/detail/osc_writer.hpp>
#include <ossia/network/oscquery/detail/oscquery_protocol_common.hpp>
#include <ossia/network/oscquery/detail/outbound_visitor.hpp>
#include <ossia/network/oscquery/detail/query_parser.hpp>
#include <ossia/network/oscquery/detail/server_bundles.hpp>
#include <ossia/network/sockets/udp_socket.hpp>
#include <ossia/network/oscquery/detail/web_origin.hpp>
#include <ossia/network/sockets/websocket_server_beast.hpp>
#include <ossia/protocols/oscquery/oscquery_client_asio.hpp>

#include <rapidjson/document.h>

#include <boost/asio/ip/address.hpp>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
namespace ossia::oscquery_asio
{

struct oscquery_server_protocol::osc_receiver_impl : ossia::net::udp_receive_socket
{
  using udp_receive_socket::udp_receive_socket;
};

// Whether the address a client connected from is this IPv4 address of a datagram
static bool same_address(const std::string& client_ip, unsigned long address)
{
  boost::system::error_code ec;
  auto ip = boost::asio::ip::make_address(client_ip, ec);
  if(ec)
    return false;
  if(ip.is_v6() && ip.to_v6().is_v4_mapped())
    ip = boost::asio::ip::make_address_v4(boost::asio::ip::v4_mapped, ip.to_v6());
  return ip.is_v4() && ip.to_v4().to_uint() == address;
}

static uintptr_t
client_identifier(const clients& clts, const oscpack::IpEndpointName& ip)
{
  for(const auto& client_p : clts)
  {
    auto& c = *client_p;
    if(c.remote_sender_port == ip.port && same_address(c.client_ip, ip.address))
    {
      return (uintptr_t)c.connection.lock().get();
    }
  }
  return {};
}

static bool
is_same(const oscquery_client& clt, const ossia::net::message_origin_identifier& id)
{
  return (uintptr_t)clt.connection.lock().get() == id.identifier;
}

oscquery_server_protocol_base::oscquery_server_protocol_base(
    ossia::net::network_context_ptr ctx,
    const std::vector<ossia::net::osc_server_configuration>& conf, uint16_t ws_port,
    bool forceWS, std::string bind)
    : protocol_base{flags{SupportsMultiplex}}
    , m_context{std::move(ctx)}
    , m_websocketServer{std::make_unique<ossia::net::websocket_server_beast>(m_context)}
    , m_oscConf{conf}
    , m_wsPort{ws_port}
    , m_bind{std::move(bind)}
    , m_forceWS{forceWS}
{
  m_clients.reserve(2);
  set_allowed_origins({});
  m_websocketServer->set_open_handler(
      [&](ossia::net::ws_connection_handle hdl) { on_connectionOpen(hdl); });
  m_websocketServer->set_close_handler(
      [&](ossia::net::ws_connection_handle hdl) { on_connectionClosed(hdl); });
  m_websocketServer->set_message_handler(
      [&](const ossia::net::ws_connection_handle& hdl, ossia::net::ws_opcode op,
          const std::string& str) {
    switch(op)
    {
      case ossia::net::ws_opcode::text: {
        auto res = on_text_ws_message(hdl, str);

        if(!res.data.empty() && res.type != ossia::net::server_reply::data_type::binary
           && m_logger.outbound_logger)
          m_logger.outbound_logger->info("OSCQuery WS Out: {}", res.data);

        return res;
      }
      case ossia::net::ws_opcode::binary: {
        return on_binary_ws_message(hdl, str);
      }
      default:
        return ossia::net::server_reply{};
    }
  });
}

oscquery_server_protocol_base::~oscquery_server_protocol_base()
{
  if(m_device)
  {
    auto& dev = *m_device;
    dev.on_node_created.disconnect<&oscquery_server_protocol_base::on_nodeCreated>(this);
    dev.on_node_removing.disconnect<&oscquery_server_protocol_base::on_nodeRemoved>(
        this);
    dev.on_parameter_created
        .disconnect<&oscquery_server_protocol_base::on_parameterChanged>(this);
    dev.on_parameter_removing
        .disconnect<&oscquery_server_protocol_base::on_parameterChanged>(this);
    dev.on_attribute_modified
        .disconnect<&oscquery_server_protocol_base::on_attributeChanged>(this);
    dev.on_node_renamed.disconnect<&oscquery_server_protocol_base::on_nodeRenamed>(this);
  }
  stop();
}

bool oscquery_server_protocol_base::pull(net::parameter_base&)
{
  //! The server cannot pull because it can have multiple clients.
  return false;
}

std::future<void> oscquery_server_protocol_base::pull_async(net::parameter_base&)
{
  // Do nothing
  return {};
}

void oscquery_server_protocol_base::request(net::parameter_base&)
{
  // Do nothing
}

struct ws_client_socket
{
  ossia::net::websocket_server_interface& server;
  ossia::net::ws_connection_handle& connection;

  void send_binary_message(std::string_view s)
  {
    server.send_binary_message(connection, s);
  }
};

void oscquery_server_protocol_base::write_to(
    oscquery_client& client, std::string_view data, bool critical, int calls)
{
  if(!critical && client.streams())
    client.osc_socket->write(data.data(), data.size());
  else if(calls > 0)
    m_websocketServer->send_calls(client.connection, data, calls);
  else
    m_websocketServer->send_binary_message(client.connection, data);
}

using ossia::oscquery::detail::write_only;

// A bundle holds several addresses, and each client gets those it listens to
template <typename Elements, typename AddressOf, typename Send>
bool oscquery_server_protocol_base::write_to_listeners(
    Elements& elements, AddressOf address_of, Send send)
{
  lock_t lock(m_clientsMutex);
  send_relayed();
  return ossia::oscquery::detail::write_to_listeners(
      m_clients, m_applyAccess, elements, address_of, send,
      [this](oscquery_client& client, std::string_view data, bool critical) {
    write_to(client, data, critical);
      });
}

template <typename T>
bool oscquery_server_protocol_base::push_impl(const T& addr, const ossia::value& v)
{
  using namespace ossia::net;
  using namespace ossia::oscquery;
  using proto = oscquery_protocol_common<osc_extended_policy>;

  // TODO if we have multiple clients, likely better to generate the message
  // once....
  auto val = bound_value(addr, v);
  if(val.valid())
  {
    // A call of the host: it has no author among the clients
    if(const auto listened = ossia::oscquery::detail::calls_listened(addr))
    {
      if(*listened)
        send_call(
            std::string{ossia::net::osc_address(addr)},
            ossia::oscquery::osc_writer::to_message(addr, val),
            m_forceWS || addr.get_critical(), 0);
      return *listened;
    }
    // With set_apply_access, read by no client
    if(m_applyAccess && addr.get_access() == ossia::access_mode::SET)
      return false;
    const std::string_view address = ossia::net::osc_address(addr);
    record_sent(std::string{address}, val);
    // Push to the clients that listen to it
    auto critical = m_forceWS || addr.get_critical();
    if(!critical)
    {
      lock_t lock(m_clientsMutex);
      send_relayed();
      for(auto& client_p : m_clients)
      {
        auto& client = *client_p;
        if(!client.listens_to(address))
          continue;
        if(client.streams())
        {
          if(m_logger.outbound_logger)
          {
            m_logger.outbound_logger->info(
                "Out: {} {}", ossia::net::osc_address(addr), val);
          }

          proto::osc_send_message(*this, *client.osc_socket, addr, val);
        }
        else
        {
          if(m_logger.outbound_logger)
          {
            m_logger.outbound_logger->info(
                "Out: {} {}", ossia::net::osc_address(addr), val);
          }

          proto::ws_send_binary_message(
              *this, ws_client_socket{*m_websocketServer, client.connection}, addr, val);
        }
      }
    }
    else
    {
      lock_t lock(m_clientsMutex);
      send_relayed();
      for(auto& client_p : m_clients)
      {
        auto& client = *client_p;
        if(!client.listens_to(address))
          continue;
        if(m_logger.outbound_logger)
        {
          m_logger.outbound_logger->info(
              "Out: {} {}", ossia::net::osc_address(addr), val);
        }
        proto::ws_send_binary_message(
            *this, ws_client_socket{*m_websocketServer, client.connection}, addr, val);
      }
    }

    return true;
  }
  return false;
}

bool oscquery_server_protocol_base::push(
    const net::parameter_base& addr, const ossia::value& v)
{
  const bool sent = push_impl(addr, v);
  // Each call once, whatever another client called meanwhile
  if(ossia::oscquery::detail::is_function(addr))
    return sent;
  // The host sets its value, then sends it here. A write of a client applied
  // between the two is the value the parameter holds, and it found nothing
  // sent to cross: the clients would keep the host's value, the device the
  // client's. The value held follows the one that was pushed.
  if(sent)
  {
    const auto held = bound_value(addr, addr.value());
    if(held.valid() && held != bound_value(addr, v))
      push_impl(addr, held);
  }
  return sent;
}

bool oscquery_server_protocol_base::push_raw(const net::full_parameter_data& addr)
{
  return push_impl(addr, addr.value());
}

bool oscquery_server_protocol_base::push_bundle(
    const std::vector<const ossia::net::parameter_base*>& addresses)
{
  using OscVersion = ossia::net::osc_extended_policy;
  using element = const ossia::net::parameter_base* const;

  for(auto* p : addresses)
    if(!write_only(p, m_applyAccess))
      record_sent(ossia::net::osc_address(*p), p->value());
    else if(ossia::oscquery::detail::is_function(*p))
      push_impl(*p, p->value());
  return write_to_listeners(
      addresses, [](auto* p) -> std::string_view { return ossia::net::osc_address(*p); },
      [](const auto& list, auto write) {
    return ossia::oscquery::detail::write_parameters_bundles(
        std::span<element>(list), ossia::net::bundle_client_policy<OscVersion>{}, write);
      });
}

bool oscquery_server_protocol_base::push_raw_bundle(
    const std::vector<ossia::net::full_parameter_data>& addresses)
{
  using OscVersion = ossia::net::osc_extended_policy;
  using element = const ossia::net::full_parameter_data;

  for(auto& p : addresses)
    if(!write_only(p, m_applyAccess))
      record_sent(ossia::net::osc_address(p), p.value());
    else if(ossia::oscquery::detail::is_function(p))
      push_impl(p, p.value());
  return write_to_listeners(
      addresses, [](auto& p) -> std::string_view { return ossia::net::osc_address(p); },
      [](const auto& list, auto write) {
    return ossia::oscquery::detail::write_parameters_bundles(
        std::span<element>(list), ossia::net::bundle_client_policy<OscVersion>{}, write);
      });
}

// A bundle of values, each element with its own value (a parameter may come
// several times). Sent to the clients in OSC bundles of at most 1400 bytes:
// over UDP they stay under a usual Ethernet MTU.
bool oscquery_server_protocol_base::push_bundle(std::span<ossia::bundle_element> elements)
{
  using OscVersion = ossia::net::osc_extended_policy;
  for(auto& [param, value] : elements)
    if(!write_only(param, m_applyAccess))
      record_sent(ossia::net::osc_address(*param), value);
    else if(ossia::oscquery::detail::is_function(*param))
      push_impl(*param, value);
  return write_to_listeners(
      elements,
      [](auto& e) -> std::string_view { return ossia::net::osc_address(*e.parameter); },
      [](auto& list, auto write) {
    return ossia::oscquery::detail::write_values_bundles(
        std::span<ossia::bundle_element>(list),
        ossia::net::bundle_server_policy<OscVersion>{}, write);
      });
}

bool oscquery_server_protocol_base::push_bundle_bounded(
    std::span<ossia::bundle_element> elements)
{
  using OscVersion = ossia::net::osc_extended_policy;
  for(auto& [param, value] : elements)
    if(!write_only(param, m_applyAccess))
      record_sent(ossia::net::osc_address(*param), value);
    else if(ossia::oscquery::detail::is_function(*param))
      push_impl(*param, value);
  return write_to_listeners(
      elements,
      [](auto& e) -> std::string_view { return ossia::net::osc_address(*e.parameter); },
      [](auto& list, auto write) {
    return ossia::oscquery::detail::write_values_bundles(
        std::span<ossia::bundle_element>(list),
        ossia::net::bundle_bounded_server_policy<OscVersion>{}, write);
      });
}

bool oscquery_server_protocol_base::echo_incoming_message(
    const net::message_origin_identifier& id, const net::parameter_base& addr,
    const ossia::value& val)
{
  using namespace ossia::net;

  using send_visitor = osc_value_send_visitor<
      net::parameter_base, osc_extended_policy, socket_writer<udp_send_socket>>;

  // A call this server received was sent on before it was applied, or is
  // listened to by nobody. One that comes by another protocol goes to all.
  if(const auto listened = ossia::oscquery::detail::calls_listened(addr))
  {
    if(*listened && &id.protocol != this)
      send_call(
          std::string{ossia::net::osc_address(addr)},
          ossia::oscquery::osc_writer::to_message(addr, val),
          m_forceWS || addr.get_critical(), 0);
    return true;
  }
  // With set_apply_access, a value written to a parameter that can only be
  // written: applied, and read by no client
  if(m_applyAccess && addr.get_access() == ossia::access_mode::SET)
    return true;
  bool not_this_protocol = &id.protocol != this;
  const std::string_view address = ossia::net::osc_address(addr);
  record_sent(std::string{address}, val, not_this_protocol ? 0 : id.identifier);
  // we know that the value is valid
  auto critical = addr.get_critical();
  // One value of a bundle that this server is applying: it leaves with the
  // others. A blob or an array of an extended type has its own encoding, below.
  if(auto* packet = ossia::oscquery::detail::packet_under_way();
     packet && !not_this_protocol && !ossia::oscquery::detail::has_extended_type(addr))
  {
    auto message = ossia::oscquery::osc_writer::to_message(addr, val);
    lock_t lock(m_clientsMutex);
    if(!m_relayed.holds(packet))
      send_relayed();
    if(m_logger.outbound_logger)
      m_logger.outbound_logger->info("Out: {} {}", address, val);
    m_relayed.add(packet, id.identifier, address, std::move(message), critical);
    return true;
  }
  // Push to all clients except ours
  if(!critical)
  {
    lock_t lock(m_clientsMutex);
    send_relayed();
    // No need to echo if we just have one client, the most common case
    for(auto& client_p : m_clients)
    {
      auto& client = *client_p;
      if(!client.listens_to(address))
        continue;
      if(not_this_protocol || !is_same(client, id))
      {
        if(client.streams())
        {
          if(m_logger.outbound_logger)
          {
            m_logger.outbound_logger->info(
                "Out: {} {}", addr.get_node().osc_address(), val);
          }
          send_visitor vis{addr, ossia::net::osc_address(addr), {*client.osc_socket}};
          val.apply(vis);
        }
        else
        {
          if(m_logger.outbound_logger)
          {
            m_logger.outbound_logger->info(
                "Out: {} {}", addr.get_node().osc_address(), val);
          }
          m_websocketServer->send_binary_message(
              client.connection, ossia::oscquery::osc_writer::to_message(addr, val));
        }
      }
    }
  }
  else
  {
    lock_t lock(m_clientsMutex);
    send_relayed();

    for(auto& client_p : m_clients)
    {
      auto& client = *client_p;
      if(!client.listens_to(address))
        continue;
      if(not_this_protocol || !is_same(client, id))
      {

        if(m_logger.outbound_logger)
        {
          m_logger.outbound_logger->info(
              "Out: {} {}", addr.get_node().osc_address(), val);
        }

        m_websocketServer->send_binary_message(
            client.connection, ossia::oscquery::osc_writer::to_message(addr, val));
      }
    }
  }

  return true;
}

void oscquery_server_protocol_base::send_call(
    const std::string& address, std::string message, bool critical, uintptr_t author,
    const void* packet)
{
  lock_t lock(m_clientsMutex);
  if(m_logger.outbound_logger)
    m_logger.outbound_logger->info("Out: {} (call)", address);
  if(!packet || !m_relayed.holds(packet))
    send_relayed();
  // Received in a bundle: it leaves when the bundle is done, in its place
  // among the values written with it
  m_relayed.add(packet, author, address, std::move(message), critical, true);
  if(!packet)
    send_relayed();
}

bool oscquery_server_protocol_base::on_call(
    ossia::net::parameter_base& p, const ossia::value& v, const ossia::value& written,
    uintptr_t author)
{
  const std::string address{ossia::net::osc_address(p)};
  if(m_judgedCalls.submit(p, address, written, author))
    return false;
  if(ossia::oscquery::detail::calls_listened(p).value_or(false))
    send_call(
        address, ossia::oscquery::osc_writer::to_message(p, v),
        m_forceWS || p.get_critical(), author,
        ossia::oscquery::detail::packet_under_way());
  return true;
}

void oscquery_server_protocol_base::set_call_judge(
    call_judge judge, ossia::oscquery::detail::judged_calls::filter judged)
{
  m_judgedCalls.set_judge(std::move(judge), std::move(judged));
}

std::string oscquery_server_protocol_base::client_endpoint(uintptr_t client)
{
  if(!client)
    return {};
  lock_t lock(m_clientsMutex);
  for(auto& c : m_clients)
  {
    if((uintptr_t)c->connection.lock().get() != client)
      continue;
    const bool v6 = c->client_ip.find(':') != std::string::npos;
    return (v6 ? "[" + c->client_ip + "]" : c->client_ip) + ":" + std::to_string(c->client_port);
  }
  return {};
}

bool oscquery_server_protocol_base::accept_call(uint64_t id)
{
  auto call = m_judgedCalls.take(id);
  if(!call)
    return false;
  // Another thread may remove the node meanwhile
  ossia::net::tree_reading reading{*m_device};
  auto* node = ossia::net::find_node(m_device->get_root_node(), call->address);
  auto* p = node ? node->get_parameter() : nullptr;
  const auto listened = p ? ossia::oscquery::detail::calls_listened(*p) : std::nullopt;
  if(!listened)
  {
    m_judgedCalls.count_refused();
    return false;
  }
  if(*listened)
    send_call(
        call->address, ossia::oscquery::osc_writer::to_message(*p, call->arguments),
        m_forceWS || p->get_critical(), call->author);
  m_device->apply_incoming_message(
      {*this, call->author}, *p, std::move(call->arguments));
  return true;
}

bool oscquery_server_protocol_base::refuse_call(uint64_t id)
{
  if(!m_judgedCalls.take(id))
    return false;
  m_judgedCalls.count_refused();
  return true;
}

uint64_t oscquery_server_protocol_base::calls_refused()
{
  return m_judgedCalls.refused();
}

uint64_t oscquery_server_protocol_base::calls_lost()
{
  return m_websocketServer ? m_websocketServer->calls_lost() : 0;
}

void oscquery_server_protocol_base::set_calls_queue_limit(std::size_t bytes)
{
  if(m_websocketServer)
    m_websocketServer->set_calls_queue_limit(bytes);
}

void oscquery_server_protocol_base::send_relayed()
{
  if(m_relayed.empty())
    return;
  m_relayed.send(
      m_clients,
      [](const oscquery_client& client, uintptr_t author) {
    return (uintptr_t)client.connection.lock().get() == author;
      },
      [this](oscquery_client& client, std::string_view data, bool critical, int calls) {
    write_to(client, data, critical, calls);
      });
}

void oscquery_server_protocol_base::bundle_applied(const void* packet) noexcept
try
{
  lock_t lock(m_clientsMutex);
  if(m_relayed.holds(packet))
    send_relayed();
}
catch(const std::exception& e)
{
  logger().error("oscquery_server_protocol::bundle_applied: {}", e.what());
}
catch(...)
{
  logger().error("oscquery_server_protocol::bundle_applied: error.");
}

bool oscquery_server_protocol_base::observe(net::parameter_base& address, bool enable)
{
  if(enable)
  {
    m_listening.insert(std::make_pair(address.get_node().osc_address(), &address));
  }
  else
  {
    m_listening.erase(address.get_node().osc_address());
  }

  return true;
}

bool oscquery_server_protocol_base::observe_quietly(net::parameter_base& addr, bool b)
{
  return observe(addr, b);
}

bool oscquery_server_protocol_base::update(net::node_base&)
{
  return false;
}

void oscquery_server_protocol_base::set_device(net::device_base& dev)
{
  if(m_device)
  {
    auto& old = *m_device;
    old.on_node_created.disconnect<&oscquery_server_protocol_base::on_nodeCreated>(this);
    old.on_node_removing.disconnect<&oscquery_server_protocol_base::on_nodeRemoved>(
        this);
    old.on_parameter_created
        .disconnect<&oscquery_server_protocol_base::on_parameterChanged>(this);
    old.on_parameter_removing
        .disconnect<&oscquery_server_protocol_base::on_parameterChanged>(this);
    old.on_attribute_modified
        .disconnect<&oscquery_server_protocol_base::on_attributeChanged>(this);
    old.on_node_renamed.disconnect<&oscquery_server_protocol_base::on_nodeRenamed>(this);

    ossia::net::visit_parameters(
        old.get_root_node(),
        [&](ossia::net::node_base& n, ossia::net::parameter_base& p) {
      if(p.callback_count() > 0)
        observe(p, false);
        });
  }
  m_device = &dev;

  dev.on_node_created.connect<&oscquery_server_protocol_base::on_nodeCreated>(this);
  dev.on_node_removing.connect<&oscquery_server_protocol_base::on_nodeRemoved>(this);
  dev.on_parameter_created.connect<&oscquery_server_protocol_base::on_parameterChanged>(
      this);
  dev.on_parameter_removing.connect<&oscquery_server_protocol_base::on_parameterChanged>(
      this);
  dev.on_attribute_modified.connect<&oscquery_server_protocol_base::on_attributeChanged>(
      this);
  dev.on_node_renamed.connect<&oscquery_server_protocol_base::on_nodeRenamed>(this);

  ossia::net::visit_parameters(
      dev.get_root_node(), [&](ossia::net::node_base& n, ossia::net::parameter_base& p) {
        if(p.callback_count() > 0)
          observe(p, true);
      });

  // Throws when the port cannot be listened on. A server given another
  // device listens already.
  if(!m_wsListens)
  {
    if(bound_to_every_interface())
      m_websocketServer->listen(m_wsPort.load());
    else
      m_websocketServer->listen(m_bind, m_wsPort.load());
    m_wsListens = true;
    // Given 0, the system chose the port: HOST_INFO and the announcement give
    // that one. No client can reach the server before this, since none knows
    // the port yet.
    if(const auto port = m_websocketServer->local_port())
      m_wsPort.store(port, std::memory_order_release);
  }

  // Announced once it listens: never at a port another program holds
  update_zeroconf();
}

void oscquery_server_protocol_base::stop()
{
  // Withdraw the announcement first: clients that look the server up by name
  // stop finding it before its connections close, and a server stopped but
  // not destroyed is no longer announced.
  m_zeroconfServerWS = {};

  if(m_websocketServer)
  {
    try
    {
      lock_t lock(m_clientsMutex);
      // close client-connections before stopping
      auto it = m_clients.begin();
      while(it != m_clients.end())
      {
        m_websocketServer->close((*it)->connection);
        it = m_clients.erase(it);
      }
      m_clientCount = 0;
    }
    catch(...)
    {
      logger().error("Error when freeing connections");
    }

    try
    {
      m_websocketServer->stop();
      m_websocketServer.reset();
    }

    catch(...)
    {
      logger().error("Error when stopping WS server");
    }
  }
}

void oscquery_server_protocol_base::set_force_ws(bool forceWS) noexcept
{
  m_forceWS.store(forceWS, std::memory_order_relaxed);
}

void oscquery_server_protocol_base::set_build_apart(bool apart) noexcept
{
  if(auto* ws = dynamic_cast<ossia::net::websocket_server_beast*>(m_websocketServer.get()))
    ws->set_build_apart(apart);
}

void oscquery_server_protocol_base::set_allowed_origins(
    const std::vector<std::string>& origins)
{
  if(auto* ws = dynamic_cast<ossia::net::websocket_server_beast*>(m_websocketServer.get()))
    ws->set_request_filter(ossia::oscquery::detail::web_origin_rule{origins});
}

bool oscquery_server_protocol_base::build_apart() const noexcept
{
  auto* ws = dynamic_cast<const ossia::net::websocket_server_beast*>(m_websocketServer.get());
  return ws && ws->build_apart();
}

oscquery_client*
oscquery_server_protocol_base::find_client(const connection_handler& hdl)
{
  lock_t lock(m_clientsMutex);

  auto it = ossia::find_if(m_clients, [&](auto& clt) { return *clt == hdl; });
  if(it != m_clients.end())
    return it->get();
  return nullptr;
}

using map_setter_fun = void (*)(
    const std::pair<const std::string, std::string>& str, ossia::net::parameter_data&);
template <typename Attr>
static auto make_setter_pair(Attr)
{
  return std::make_pair(
      ossia::oscquery::detail::metadata<Attr>::key(),
      [](const std::pair<const std::string, std::string>& str,
         ossia::net::parameter_data& addr) {
    ossia::oscquery::query_parser::parse(Attr{}, str.second, addr);
      });
}

using query_reader_map_type = string_view_map<map_setter_fun>;

static auto& querySetterMap()
{
  static const query_reader_map_type map{[] {
    query_reader_map_type attr_impl;
    using namespace ossia::net;

    // Remaining metadata
    ossia::for_each_tagged(ossia::oscquery::detail::all_attributes{}, [&](auto attr) {
      using type = typename decltype(attr)::type;
      attr_impl.insert(make_setter_pair(type{}));
    });

    return attr_impl;
  }()};

  return map;
}

void oscquery_server_protocol_base::add_node(
    std::string_view parent_path, const string_map<std::string>& parameters)
{
  // /foo/bar/baz?ADD_NODE=tutu&VALUE="[hi]"
  net::parameter_data address;
  auto& map = querySetterMap();

  const auto& name_it = parameters.find(ossia::oscquery::detail::add_node());
  if(name_it != parameters.end())
  {
    address.name = name_it->second;
  }

  for(const auto& e : parameters)
  {
    auto it = map.find(e.first);
    if(it != map.end())
    {
      it->second(e, address);
    }
    else
    {
      // TODO add as an extended attribute.
    }
  }

  m_device->on_add_node_requested(std::string(parent_path), address);
}

void oscquery_server_protocol_base::remove_node(
    std::string_view path, const std::string& node)
{
  m_device->on_remove_node_requested(std::string(path), node);
}

void oscquery_server_protocol_base::rename_node(
    std::string_view path, const std::string& new_name)
{
  m_device->on_rename_node_requested(std::string(path), new_name);
}

void oscquery_server_protocol_base::process_raw_osc_data(
    const char* data, std::size_t sz, uintptr_t origin)
{
  if(origin)
  {
    lock_t lock(m_clientsMutex);
    for(auto& client_p : m_clients)
    {
      if((uintptr_t)client_p->connection.lock().get() == origin)
      {
        client_p->packets++;
        break;
      }
    }
  }
  // Every address of the packet before any of its values: a bundle is
  // applied whole or not at all
  if(auto filter = osc_filter())
  {
    bool accepted = false;
    try
    {
      accepted = ossia::net::osc_packet_addresses(
          data, sz, [&f = *filter](std::string_view address) { return f(address); });
    }
    catch(...)
    {
      // Its addresses cannot all be read: refused
    }
    if(!accepted)
    {
      m_oscPacketsRefused.fetch_add(1, std::memory_order_relaxed);
      return;
    }
  }
  auto on_message = [this, origin](auto&& msg) { this->on_osc_message(msg, origin); };
  const ossia::net::osc_packet_processor<decltype(on_message)> process{on_message};
  if(sz > 0 && data[0] == '#')
  {
    // A bundle: what it writes reaches the other clients in one
    ossia::oscquery::detail::applied_bundle<oscquery_server_protocol_base> bundle{*this};
    process(data, sz);
  }
  else
  {
    process(data, sz);
  }
}

void oscquery_server_protocol_base::set_osc_address_filter(osc_address_filter filter)
{
  std::shared_ptr<const osc_address_filter> f;
  if(filter)
    f = std::make_shared<const osc_address_filter>(std::move(filter));
  std::lock_guard lock{m_oscFilterMutex};
  m_hasOscFilter.store(bool(f), std::memory_order_relaxed);
  m_oscFilter = std::move(f);
}

std::shared_ptr<const oscquery_server_protocol_base::osc_address_filter>
oscquery_server_protocol_base::osc_filter() const
{
  if(!m_hasOscFilter.load(std::memory_order_relaxed))
    return {};
  std::lock_guard lock{m_oscFilterMutex};
  return m_oscFilter;
}

void oscquery_server_protocol_base::record_sender(const std::string& ip, uint16_t port)
{
  std::lock_guard lock{m_sendersMutex};
  auto [it, added] = m_senders.try_emplace(ip + ":" + std::to_string(port));
  auto& st = it->second;
  st.ip = ip;
  st.port = port;
  st.packets++;
  st.last = std::chrono::steady_clock::now();

  // A source that changes its port at each datagram does not grow the list
  if(added && m_senders.size() > max_senders)
  {
    m_senders.erase(std::min_element(
        m_senders.begin(), m_senders.end(),
        [](const auto& a, const auto& b) { return a.second.last < b.second.last; }));
  }
}

bool oscquery_server_protocol_base::on_client_name(
    const connection_handler& hdl, const rapidjson::Document& doc)
{
  if(!doc.IsObject())
    return false;
  auto cmd = doc.FindMember("COMMAND");
  if(cmd == doc.MemberEnd() || !cmd->value.IsString())
    return false;
  const std::string_view command{cmd->value.GetString()};
  if(command != "CLIENT_NAME")
    return false;
  auto data = doc.FindMember("DATA");
  if(data == doc.MemberEnd() || !data->value.IsString())
    return true;
  lock_t lock(m_clientsMutex);
  for(auto& client_p : m_clients)
  {
    if(*client_p == hdl)
    {
      client_p->name = data->value.GetString();
      break;
    }
  }
  return true;
}

std::string oscquery_server_protocol_base::query_peers()
{
  rapidjson::StringBuffer buf;
  rapidjson::Writer<rapidjson::StringBuffer> wr{buf};
  wr.StartObject();
  wr.Key("CLIENTS");
  wr.StartArray();
  {
    lock_t lock(m_clientsMutex);
    for(auto& client_p : m_clients)
    {
      auto& c = *client_p;
      wr.StartObject();
      wr.Key("IP");
      wr.String(c.client_ip.c_str());
      wr.Key("PORT");
      wr.Int(c.client_port);
      if(!c.name.empty())
      {
        wr.Key("NAME");
        wr.String(c.name.c_str());
      }
      if(c.osc_port)
      {
        wr.Key("OSC_PORT");
        wr.Int(c.osc_port);
      }
      if(c.remote_sender_port)
      {
        wr.Key("SENDER_PORT");
        wr.Int(c.remote_sender_port);
      }
      wr.Key("LISTEN");
      wr.StartArray();
      {
        std::lock_guard lck{c.listeningMutex};
        std::vector<std::string> paths;
        for(auto& [path, param] : c.listening)
          paths.push_back(path);
        std::sort(paths.begin(), paths.end());
        for(auto& path : paths)
          wr.String(path.c_str());
      }
      wr.EndArray();
      wr.Key("PACKETS");
      wr.Int64(c.packets.load());
      wr.Key("CALLS_LOST");
      wr.Uint64(m_websocketServer->calls_lost(c.connection));
      wr.EndObject();
    }
  }
  wr.EndArray();
  wr.Key("SENDERS");
  wr.StartArray();
  {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard lock{m_sendersMutex};
    std::vector<const sender_stats*> senders;
    for(auto& [key, st] : m_senders)
    {
      lock_t clients_lock(m_clientsMutex);
      if(ossia::any_of(m_clients, [&st = st](const auto& c) {
           return c->client_ip == st.ip && c->remote_sender_port == st.port;
         }))
        continue;
      senders.push_back(&st);
    }
    std::sort(senders.begin(), senders.end(), [](auto* a, auto* b) { return a->last > b->last; });
    for(auto* sender : senders)
    {
      auto& st = *sender;
      wr.StartObject();
      wr.Key("IP");
      wr.String(st.ip.c_str());
      wr.Key("PORT");
      wr.Int(st.port);
      wr.Key("PACKETS");
      wr.Int64(st.packets);
      wr.Key("LAST_MS");
      wr.Int64(
          std::chrono::duration_cast<std::chrono::milliseconds>(now - st.last).count());
      wr.EndObject();
    }
  }
  wr.EndArray();
  wr.EndObject();
  return std::string(buf.GetString(), buf.GetSize());
}

void oscquery_server_protocol_base::record_sent(
    std::string address, const ossia::value& v, uintptr_t skipped)
{
  m_sent.record(std::move(address), v, skipped);
}

std::optional<ossia::value>
oscquery_server_protocol_base::sent_within_window(std::string_view address, uintptr_t origin)
{
  return m_sent.within(address, origin, crossing_window());
}

void oscquery_server_protocol_base::answer_crossing(
    std::string_view address, uintptr_t origin, const ossia::value& sent)
{
  ossia::net::tree_reading reading{*m_device};
  auto* node = ossia::net::find_node(m_device->get_root_node(), address);
  auto* param = node ? node->get_parameter() : nullptr;
  if(!param)
    return;
  // Read under the lock the sends to the clients take: a value the host sets
  // and sends meanwhile leaves after this one, not before it, and the client
  // ends on the value the parameter holds last
  lock_t lock(m_clientsMutex);
  // The client's value differs from what it was sent: it applied the
  // server's value after its own, and keeps it unless it gets the final one
  const auto value = param->value();
  if(value == sent)
    return;

  using namespace ossia::net;
  using send_visitor = osc_value_send_visitor<
      net::parameter_base, osc_extended_policy, socket_writer<udp_send_socket>>;
  for(auto& client_p : m_clients)
  {
    auto& client = *client_p;
    if((uintptr_t)client.connection.lock().get() != origin)
      continue;
    // It was sent nothing there: its write cannot have crossed anything
    if(!client.listens_to(address))
      return;
    if(m_logger.outbound_logger)
      m_logger.outbound_logger->info("Out: {} {}", address, value);
    if(client.streams() && !param->get_critical())
    {
      send_visitor vis{*param, ossia::net::osc_address(*param), {*client.osc_socket}};
      value.apply(vis);
    }
    else
    {
      m_websocketServer->send_binary_message(
          client.connection, ossia::oscquery::osc_writer::to_message(*param, value));
    }
    break;
  }
}

uintptr_t oscquery_server_protocol_base::client_of_sender(unsigned long address, int port)
{
  oscpack::IpEndpointName ip;
  ip.address = address;
  ip.port = port;
  lock_t lock(m_clientsMutex);
  return client_identifier(m_clients, ip);
}

void oscquery_server_protocol_base::on_osc_message(
    const oscpack::ReceivedMessage& m, uintptr_t origin)
try
{
  auto id = ossia::net::message_origin_identifier{*this, origin};
  // Read before the value is applied: forwarding it to the other clients
  // replaces what was sent
  auto sent = origin ? sent_within_window(m.AddressPattern(), origin) : std::nullopt;
  ossia::net::on_input_message<true>(
      m.AddressPattern(),
      ossia::net::osc_client_message_applier{{id, m}, m_applyAccess, &m_onCall},
      m_listening, *m_device, m_logger);
  // A change of the host that fell between that read and the write: it was
  // sent to the client meanwhile, and crossed its write all the same
  if(!sent && origin)
    sent = sent_within_window(m.AddressPattern(), origin);
  if(sent)
    answer_crossing(m.AddressPattern(), origin, *sent);
}
catch(const std::exception& e)
{
  logger().error("oscquery_server_protocol::on_OSCMessage: {}", e.what());
}
catch(...)
{
  logger().error("oscquery_server_protocol::on_OSCMessage: error.");
}

void oscquery_server_protocol_base::on_connectionOpen(const connection_handler& hdl)
try
{
  auto ip = m_websocketServer->get_remote_ip(hdl);
  if(ip.substr(0, 7) == "::ffff:")
    ip = ip.substr(7);
  // Its TCP port, after the last ':' of address:port (the address may be
  // IPv6); 0 when the client has already left
  const auto endpoint = m_websocketServer->get_remote_endpoint(hdl);
  const auto colon = endpoint.rfind(':');
  const int port = colon == std::string::npos ? 0 : std::atoi(endpoint.c_str() + colon + 1);

  {
    lock_t lock(m_clientsMutex);

    m_clients.emplace_back(std::make_unique<oscquery_client>(hdl));
    m_clients.back()->client_ip = std::move(ip);
    m_clients.back()->client_port = port;
    m_clientCount++;
  }

  onClientConnected(m_websocketServer->get_remote_endpoint(hdl));
}
catch(const std::exception& e)
{
  logger().error("oscquery_server_protocol::on_connectionOpen: {}", e.what());
}
catch(...)
{
  logger().error("oscquery_server_protocol::on_connectionOpen: error.");
}

void oscquery_server_protocol_base::on_connectionClosed(const connection_handler& hdl)
{
  m_judgedCalls.forget_author((uintptr_t)hdl.lock().get());
  {
    lock_t lock(m_clientsMutex);
    auto it = ossia::find_if(m_clients, [&](auto& clt) { return *clt == hdl; });
    if(it != m_clients.end())
    {
      --m_clientCount;
      m_clients.erase(it);
    }
  }

  onClientDisconnected(m_websocketServer->get_remote_endpoint(hdl));
}

void oscquery_server_protocol_base::on_nodeCreated(const net::node_base& n)
try
{
  const auto mess = ossia::oscquery::json_writer::path_added(n, m_applyAccess);

  lock_t lock(m_clientsMutex);
  send_relayed();
  for(auto& client : m_clients)
  {
    m_websocketServer->send_message(client->connection, mess);
  }
}
catch(const std::exception& e)
{
  logger().error("oscquery_server_protocol::on_nodeCreated: {}", e.what());
}
catch(...)
{
  logger().error("oscquery_server_protocol::on_nodeCreated: error.");
}

void oscquery_server_protocol_base::on_nodeRemoved(const net::node_base& n)
try
{
  const auto mess = ossia::oscquery::json_writer::path_removed(n.osc_address());

  lock_t lock(m_clientsMutex);
  send_relayed();
  for(auto& client : m_clients)
  {
    // Who listened to the node, or under it, listens to nothing there any
    // more: a node added later at the same address is another one, and a
    // client that wants it asks again
    {
      std::lock_guard lck{client->listeningMutex};
      ossia::erase_addresses(client->listening, n.osc_address());
    }
    m_websocketServer->send_message(client->connection, mess);
  }
}
catch(const std::exception& e)
{
  logger().error("oscquery_server_protocol::on_nodeRemoved: {}", e.what());
}
catch(...)
{
  logger().error("oscquery_server_protocol::on_nodeRemoved: error.");
}

void oscquery_server_protocol_base::on_parameterChanged(
    const ossia::net::parameter_base& p)
{
  // Created, or removed from a node that stays: for a node taken out of the
  // tree, its PATH_REMOVED says it all
  if(p.get_node().is_removed())
    return;

  on_attributeChanged(p.get_node(), ossia::net::text_value_type());
}

void oscquery_server_protocol_base::on_attributeChanged(
    const net::node_base& n, std::string_view attr)
try
{
  const auto mess = ossia::oscquery::json_writer::attributes_changed(n, attr);
  lock_t lock(m_clientsMutex);
  send_relayed();
  for(auto& client : m_clients)
  {
    m_websocketServer->send_message(client->connection, mess);
  }
}
catch(const std::exception& e)
{
  logger().error("oscquery_server_protocol::on_attributeChanged: {}", e.what());
}
catch(...)
{
  logger().error("oscquery_server_protocol::on_attributeChanged: error.");
}

void oscquery_server_protocol_base::on_nodeRenamed(
    const net::node_base& n, std::string oldname)
try
{
  // The device itself: its address is still "/", no path was renamed. Its
  // name is what it is announced under: announced again, under the new one.
  if(!n.get_parent())
  {
    update_zeroconf();
    return;
  }
  auto old_addr = n.osc_address();
  auto it = old_addr.find_last_of('/');
  old_addr.resize(it + 1);
  old_addr += oldname;
  {
    // Local listening
    m_listening.rename(old_addr, n.osc_address());
  }

  {
    // Remote listening
    lock_t lock(m_clientsMutex);
    send_relayed();
    for(auto& client_p : m_clients)
    {
      auto& client = *client_p;
      // The node and what is under it: a client that listens to a
      // parameter of a renamed container still listens to it
      std::lock_guard lck{client.listeningMutex};
      ossia::rename_addresses(client.listening, old_addr, n.osc_address());
    }
  }
  const auto mess
      = ossia::oscquery::json_writer::path_renamed(old_addr, n.osc_address());
  lock_t lock(m_clientsMutex);
  for(auto& client : m_clients)
  {
    m_websocketServer->send_message(client->connection, mess);
  }
}
catch(const std::exception& e)
{
  logger().error("oscquery_server_protocol::on_nodeRenamed: {}", e.what());
}
catch(...)
{
  logger().error("oscquery_server_protocol::on_nodeRenamed: error.");
}

void oscquery_server_protocol_base::update_zeroconf()
{
  // The announcement leaves on every interface: a server listening on one
  // address only is not announced, its clients use that address
  if(!bound_to_every_interface())
  {
    m_zeroconfServerWS = {};
    return;
  }
  try
  {
    m_zeroconfServerWS = net::make_zeroconf_server(
        get_device().get_name(), "_oscjson._tcp", "", get_ws_port(), 0);
  }
  catch(const std::exception& e)
  {
    logger().error("oscquery_server_protocol::update_zeroconf: {}", e.what());
  }
  catch(...)
  {
    logger().error("oscquery_server_protocol::update_zeroconf: error.");
  }
}

ossia::net::server_reply oscquery_server_protocol_base::on_text_ws_message(
    const connection_handler& hdl, const std::string& message)
{
  if(m_logger.inbound_logger)
    m_logger.inbound_logger->info("WS In: {}", message);

  if(message.empty())
  {
    return {};
  }
  else if(message[0] == '/')
  {
    return ossia::oscquery::query_parser::parse_http_request(
        message, ossia::oscquery::get_query_answerer{}(*this, hdl));
  }
  else
  {
    // Not parsed when it nests deeper than any message a client sends
    const auto parsed = ossia::oscquery::json_parser::parse(message);
    const rapidjson::Document& doc = *parsed;

    if(!doc.HasParseError())
    {
      if(on_client_name(hdl, doc))
        return {};
      auto s = ossia::oscquery::json_query_answerer{}(*this, hdl, doc);
      return std::string{};
    }
  }
  // Exceptions are catched in the caller.

  return {};
}

ossia::net::server_reply oscquery_server_protocol_base::on_binary_ws_message(
    const oscquery_server_protocol_base::connection_handler& hdl,
    const std::string& message)
{
  // The connection identifies the client, as for its other messages
  process_raw_osc_data(message.data(), message.size(), (uintptr_t)hdl.lock().get());
  return {};
}

oscquery_server_protocol::oscquery_server_protocol(
    ossia::net::network_context_ptr ctx, uint16_t osc_port, uint16_t ws_port,
    bool forceWS, std::string bind)
    : oscquery_server_protocol_base{ctx, {ossia::net::udp_server_configuration{{{bind.empty() ? "0.0.0.0" : bind}, osc_port}}}, ws_port, forceWS, bind}
    , m_oscPort{osc_port}
    , m_oscServer{std::make_unique<osc_receiver_impl>(
          ossia::net::inbound_socket_configuration{bind.empty() ? "0.0.0.0" : bind, osc_port},
          m_context->context)}

{
}

void oscquery_server_protocol::set_device(ossia::net::device_base& dev)
{
  // The OSC socket is bound before the WebSocket server listens: HOST_INFO,
  // served from then on, gives the OSC port the system chose when it was
  // given 0, and a port another program holds throws before anything is
  // announced
  m_oscServer->open();
  if(const auto port = m_oscServer->local_port())
  {
    m_oscPort = port;
    ossia::get<ossia::net::udp_server_configuration>(m_oscConf[0]).port = port;
  }

  oscquery_server_protocol_base::set_device(dev);

  // The client a datagram comes from, by its address and UDP source port, as
  // ossia::oscquery::oscquery_server_protocol does
  m_oscServer->receive_from(
      [this](const char* data, std::size_t sz, const boost::asio::ip::udp::endpoint& from) {
    auto address = from.address();
    if(address.is_v6() && address.to_v6().is_v4_mapped())
      address = boost::asio::ip::make_address_v4(boost::asio::ip::v4_mapped, address.to_v6());
    const auto origin
        = client_of_sender(address.is_v4() ? address.to_v4().to_uint() : 0, from.port());
    if(!origin)
    {
      auto ip = from.address().to_string();
      if(ip.substr(0, 7) == "::ffff:")
        ip = ip.substr(7);
      record_sender(ip, from.port());
    }
    process_raw_osc_data(data, sz, origin);
  });
}

void oscquery_server_protocol::update_zeroconf()
{
  try
  {
    int port = ossia::get<ossia::net::udp_server_configuration>(m_oscConf[0]).port;
    m_zeroconfServerOSC
        = net::make_zeroconf_server(get_device().get_name(), "_osc._udp", "", port, 0);
  }
  catch(const std::exception& e)
  {
    logger().error("oscquery_server_protocol::update_zeroconf: {}", e.what());
  }
  catch(...)
  {
    logger().error("oscquery_server_protocol::update_zeroconf: error.");
  }
}

void oscquery_server_protocol::stop()
{
  try
  {
    // No message of a client is applied once the server is stopped: this
    // waits for one being applied on the thread of the context
    m_oscServer->stop_receiving();
    m_oscServer->close();
  }
  catch(...)
  {
    logger().error("Error when stopping osc server");
  }
  oscquery_server_protocol_base::stop();
}

oscquery_server_protocol::~oscquery_server_protocol()
{
  if(m_device)
  {
    auto& dev = *m_device;
    dev.on_node_created.disconnect<&oscquery_server_protocol::on_nodeCreated>(this);
    dev.on_node_removing.disconnect<&oscquery_server_protocol::on_nodeRemoved>(this);
    dev.on_parameter_created.disconnect<&oscquery_server_protocol::on_parameterChanged>(
        this);
    dev.on_parameter_removing.disconnect<&oscquery_server_protocol::on_parameterChanged>(
        this);
    dev.on_attribute_modified.disconnect<&oscquery_server_protocol::on_attributeChanged>(
        this);
    dev.on_node_renamed.disconnect<&oscquery_server_protocol::on_nodeRenamed>(this);
  }
  stop();
}
}
