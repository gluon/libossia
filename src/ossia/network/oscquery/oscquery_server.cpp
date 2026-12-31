// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "oscquery_server.hpp"

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/context_functions.hpp>
#include <ossia/detail/mutex.hpp>
#include <ossia/detail/string_map.hpp>
#include <ossia/detail/thread.hpp>
#include <ossia/network/base/osc_address.hpp>
#include <ossia/network/common/network_logger.hpp>
#include <ossia/network/common/node_visitor.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/generic/generic_node.hpp>
#include <ossia/network/generic/generic_parameter.hpp>
#include <ossia/network/osc/detail/osc.hpp>
#include <ossia/network/osc/detail/osc_1_1_extended_policy.hpp>
#include <ossia/network/osc/detail/osc_receive.hpp>
#include <ossia/network/osc/detail/receiver.hpp>
#include <ossia/network/osc/detail/sender.hpp>
#include <ossia/network/oscquery/detail/get_query_parser.hpp>
#include <ossia/network/oscquery/detail/json_query_parser.hpp>
#include <ossia/network/oscquery/detail/json_writer.hpp>
#include <ossia/network/oscquery/detail/osc_writer.hpp>
#include <ossia/network/oscquery/detail/outbound_visitor.hpp>
#include <ossia/network/oscquery/detail/query_parser.hpp>
#include <ossia/network/oscquery/detail/server_bundles.hpp>
#include <ossia/network/oscquery/detail/web_origin.hpp>
#include <ossia/network/sockets/websocket_server_beast.hpp>

#include <boost/asio/ip/address.hpp>
namespace ossia
{
namespace oscquery
{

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

// The OSC messages of the UDP port. A bundle is told as such: what it writes
// reaches the other clients in one.
struct oscquery_server_protocol::osc_message_handler
{
  oscquery_server_protocol& self;
  void operator()(const oscpack::ReceivedMessage& m, const oscpack::IpEndpointName& ip) const
  {
    self.on_OSCMessage(m, ip);
  }
  detail::applied_bundle<oscquery_server_protocol> bundle() const
  {
    return detail::applied_bundle<oscquery_server_protocol>{self};
  }
};

oscquery_server_protocol::oscquery_server_protocol(uint16_t osc_port, uint16_t ws_port)
    : protocol_base{flags{SupportsMultiplex}}
    , m_oscServer{std::make_unique<osc::receiver>(
          osc_port,
          osc_message_handler{*this})}
, m_websocketServer{std::make_unique<ossia::net::websocket_server_beast>(ossia::net::create_network_context())}
, m_oscPort{(uint16_t)m_oscServer->port()}
, m_wsPort{ws_port}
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
        auto res = on_WSrequest(hdl, str);

        if(!res.data.empty() && res.type != ossia::net::server_reply::data_type::binary
           && m_logger.outbound_logger)
          m_logger.outbound_logger->info("OSCQuery WS Out: {}", res.data);

        return res;
      }
      case ossia::net::ws_opcode::binary: {
        return on_BinaryWSrequest(hdl, str);
      }
      default:
        return ossia::net::server_reply{};
    }
  });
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

void oscquery_server_protocol::set_allowed_origins(
    const std::vector<std::string>& origins)
{
  if(auto* ws = dynamic_cast<ossia::net::websocket_server_beast*>(m_websocketServer.get()))
    ws->set_request_filter(ossia::oscquery::detail::web_origin_rule{origins});
}

bool oscquery_server_protocol::pull(net::parameter_base&)
{
  //! The server cannot pull because it can have multiple clients.
  return false;
}

std::future<void> oscquery_server_protocol::pull_async(net::parameter_base&)
{
  // Do nothing
  return {};
}

void oscquery_server_protocol::request(net::parameter_base&)
{
  // Do nothing
}

template <typename T>
bool oscquery_server_protocol::push_impl(const T& addr, const ossia::value& v)
{
  auto val = bound_value(addr, v);
  if(val.valid())
  {
    // A call of the host: it has no author among the clients
    if(const auto listened = ossia::oscquery::detail::calls_listened(addr))
    {
      if(*listened)
        send_call(
            std::string{ossia::net::osc_address(addr)},
            ossia::oscquery::osc_writer::to_message(addr, val), addr.get_critical(), 0);
      return *listened;
    }
    // With set_apply_access, the value of a parameter that can only be
    // written is read by no client: it is not in the tree, and it is not sent
    // to those that listen
    if(m_applyAccess && addr.get_access() == ossia::access_mode::SET)
      return false;
    const std::string_view address = ossia::net::osc_address(addr);
    record_sent(std::string{address}, val);
    // Push to the clients that listen to it
    auto critical = addr.get_critical();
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
          ossia::oscquery::osc_writer::send_message(addr, val, client.sender->socket());
        }
        else
        {
          if(m_logger.outbound_logger)
          {
            m_logger.outbound_logger->info(
                "Out: {} {}", ossia::net::osc_address(addr), val);
          }
          m_websocketServer->send_binary_message(
              client.connection, osc_writer::to_message(addr, val));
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
        m_websocketServer->send_binary_message(
            client.connection, osc_writer::to_message(addr, val));
      }
    }

    return true;
  }
  return false;
}

bool oscquery_server_protocol::push(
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

bool oscquery_server_protocol::push_raw(const net::full_parameter_data& addr)
{
  return push_impl(addr, addr.value());
}

void oscquery_server_protocol::write_to(
    oscquery_client& client, std::string_view data, bool critical, int calls)
{
  if(!critical && client.streams())
    client.sender->socket().Send(data.data(), data.size());
  else if(calls > 0)
    m_websocketServer->send_calls(client.connection, data, calls);
  else
    m_websocketServer->send_binary_message(client.connection, data);
}

// A bundle holds several addresses, and each client gets those it listens to
template <typename Elements, typename AddressOf, typename Send>
bool oscquery_server_protocol::write_to_listeners(
    Elements& elements, AddressOf address_of, Send send)
{
  lock_t lock(m_clientsMutex);
  send_relayed();
  return detail::write_to_listeners(
      m_clients, m_applyAccess, elements, address_of, send,
      [this](oscquery_client& client, std::string_view data, bool critical) {
    write_to(client, data, critical);
      });
}

bool oscquery_server_protocol::push_bundle(
    const std::vector<const ossia::net::parameter_base*>& addresses)
{
  using OscVersion = ossia::net::osc_extended_policy;
  using element = const ossia::net::parameter_base* const;

  for(auto* p : addresses)
    if(!detail::write_only(p, m_applyAccess))
      record_sent(ossia::net::osc_address(*p), p->value());
    else if(ossia::oscquery::detail::is_function(*p))
      push_impl(*p, p->value());
  return write_to_listeners(
      addresses, [](auto* p) -> std::string_view { return ossia::net::osc_address(*p); },
      [](const auto& list, auto write) {
    return detail::write_parameters_bundles(
        std::span<element>(list), ossia::net::bundle_client_policy<OscVersion>{}, write);
      });
}

bool oscquery_server_protocol::push_raw_bundle(
    const std::vector<ossia::net::full_parameter_data>& addresses)
{
  using OscVersion = ossia::net::osc_extended_policy;
  using element = const ossia::net::full_parameter_data;

  for(auto& p : addresses)
    if(!detail::write_only(p, m_applyAccess))
      record_sent(ossia::net::osc_address(p), p.value());
    else if(ossia::oscquery::detail::is_function(p))
      push_impl(p, p.value());
  return write_to_listeners(
      addresses, [](auto& p) -> std::string_view { return ossia::net::osc_address(p); },
      [](const auto& list, auto write) {
    return detail::write_parameters_bundles(
        std::span<element>(list), ossia::net::bundle_client_policy<OscVersion>{}, write);
      });
}

// A bundle of values, each element with its own value (a parameter may come
// several times). Sent to the clients in OSC bundles of at most 1400 bytes:
// over UDP they stay under a usual Ethernet MTU.
bool oscquery_server_protocol::push_bundle(std::span<ossia::bundle_element> elements)
{
  using OscVersion = ossia::net::osc_extended_policy;
  for(auto& [param, value] : elements)
    if(!detail::write_only(param, m_applyAccess))
      record_sent(ossia::net::osc_address(*param), value);
    else if(ossia::oscquery::detail::is_function(*param))
      push_impl(*param, value);
  return write_to_listeners(
      elements,
      [](auto& e) -> std::string_view { return ossia::net::osc_address(*e.parameter); },
      [](auto& list, auto write) {
    return detail::write_values_bundles(
        std::span<ossia::bundle_element>(list),
        ossia::net::bundle_server_policy<OscVersion>{}, write);
      });
}

bool oscquery_server_protocol::push_bundle_bounded(std::span<ossia::bundle_element> elements)
{
  using OscVersion = ossia::net::osc_extended_policy;
  for(auto& [param, value] : elements)
    if(!detail::write_only(param, m_applyAccess))
      record_sent(ossia::net::osc_address(*param), value);
    else if(ossia::oscquery::detail::is_function(*param))
      push_impl(*param, value);
  return write_to_listeners(
      elements,
      [](auto& e) -> std::string_view { return ossia::net::osc_address(*e.parameter); },
      [](auto& list, auto write) {
    return detail::write_values_bundles(
        std::span<ossia::bundle_element>(list),
        ossia::net::bundle_bounded_server_policy<OscVersion>{}, write);
      });
}

bool oscquery_server_protocol::echo_incoming_message(
    const net::message_origin_identifier& id, const net::parameter_base& addr,
    const ossia::value& val)
{
  // A call this server received was sent on before it was applied, or is
  // listened to by nobody. One that comes by another protocol goes to all.
  if(const auto listened = ossia::oscquery::detail::calls_listened(addr))
  {
    if(*listened && &id.protocol != this)
      send_call(
          std::string{ossia::net::osc_address(addr)},
          ossia::oscquery::osc_writer::to_message(addr, val), addr.get_critical(), 0);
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
    auto message = osc_writer::to_message(addr, val);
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
          ossia::oscquery::osc_writer::send_message(addr, val, client.sender->socket());
        }
        else
        {
          if(m_logger.outbound_logger)
          {
            m_logger.outbound_logger->info(
                "Out: {} {}", addr.get_node().osc_address(), val);
          }
          m_websocketServer->send_binary_message(
              client.connection, osc_writer::to_message(addr, val));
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
            client.connection, osc_writer::to_message(addr, val));
      }
    }
  }

  return true;
}

void oscquery_server_protocol::send_call(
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

bool oscquery_server_protocol::on_call(
    ossia::net::parameter_base& p, const ossia::value& v, const ossia::value& written,
    uintptr_t author)
{
  const std::string address{ossia::net::osc_address(p)};
  if(m_judgedCalls.submit(p, address, written, author))
    return false;
  if(ossia::oscquery::detail::calls_listened(p).value_or(false))
    send_call(
        address, ossia::oscquery::osc_writer::to_message(p, v), p.get_critical(), author,
        ossia::oscquery::detail::packet_under_way());
  return true;
}

void oscquery_server_protocol::set_call_judge(
    call_judge judge, ossia::oscquery::detail::judged_calls::filter judged)
{
  m_judgedCalls.set_judge(std::move(judge), std::move(judged));
}

std::string oscquery_server_protocol::client_endpoint(uintptr_t client)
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

bool oscquery_server_protocol::accept_call(uint64_t id)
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
        p->get_critical(), call->author);
  m_device->apply_incoming_message(
      {*this, call->author}, *p, std::move(call->arguments));
  return true;
}

bool oscquery_server_protocol::refuse_call(uint64_t id)
{
  if(!m_judgedCalls.take(id))
    return false;
  m_judgedCalls.count_refused();
  return true;
}

uint64_t oscquery_server_protocol::calls_refused()
{
  return m_judgedCalls.refused();
}

uint64_t oscquery_server_protocol::calls_lost()
{
  return m_websocketServer ? m_websocketServer->calls_lost() : 0;
}

void oscquery_server_protocol::set_calls_queue_limit(std::size_t bytes)
{
  if(m_websocketServer)
    m_websocketServer->set_calls_queue_limit(bytes);
}

void oscquery_server_protocol::send_relayed()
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

void oscquery_server_protocol::bundle_applied(const void* packet) noexcept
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

bool oscquery_server_protocol::observe(net::parameter_base& address, bool enable)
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

bool oscquery_server_protocol::observe_quietly(net::parameter_base& addr, bool b)
{
  return observe(addr, b);
}

bool oscquery_server_protocol::update(net::node_base&)
{
  return false;
}

void oscquery_server_protocol::run_commands()
{
  bool ok = false;
  std::function<void()> cmd;
  do
  {
    ok = m_functionQueue.try_dequeue(cmd);
    if(ok && cmd)
      cmd();
  } while(ok);
}

void oscquery_server_protocol::set_device(net::device_base& dev)
{
  if(m_device)
  {
    auto& old = *m_device;
    old.on_node_created.disconnect<&oscquery_server_protocol::on_nodeCreated>(this);
    old.on_node_removing.disconnect<&oscquery_server_protocol::on_nodeRemoved>(this);
    old.on_parameter_created.disconnect<&oscquery_server_protocol::on_parameterChanged>(
        this);
    old.on_parameter_removing.disconnect<&oscquery_server_protocol::on_parameterChanged>(
        this);
    old.on_attribute_modified.disconnect<&oscquery_server_protocol::on_attributeChanged>(
        this);
    old.on_node_renamed.disconnect<&oscquery_server_protocol::on_nodeRenamed>(this);

    ossia::net::visit_parameters(
        old.get_root_node(),
        [&](ossia::net::node_base& n, ossia::net::parameter_base& p) {
      if(p.callback_count() > 0)
        observe(p, false);
        });
  }
  m_device = &dev;

  dev.on_node_created.connect<&oscquery_server_protocol::on_nodeCreated>(this);
  dev.on_node_removing.connect<&oscquery_server_protocol::on_nodeRemoved>(this);
  dev.on_parameter_created.connect<&oscquery_server_protocol::on_parameterChanged>(this);
  dev.on_parameter_removing.connect<&oscquery_server_protocol::on_parameterChanged>(
      this);
  dev.on_attribute_modified.connect<&oscquery_server_protocol::on_attributeChanged>(
      this);
  dev.on_node_renamed.connect<&oscquery_server_protocol::on_nodeRenamed>(this);

  ossia::net::visit_parameters(
      dev.get_root_node(), [&](ossia::net::node_base& n, ossia::net::parameter_base& p) {
        if(p.callback_count() > 0)
          observe(p, true);
      });

  // Throws when the port cannot be listened on
  m_websocketServer->listen(m_wsPort);
  // Announced once it listens: never at a port another program holds
  update_zeroconf();
  m_serverThread = std::thread{[&] {
    ossia::set_thread_name("ossia oscq srv");
    try
    {
      m_websocketServer->run();
    }
    catch(const std::exception& e)
    {
      ossia::logger().error("Error in websocket processing: {}", e.what());
    }
    catch(...)
    {
      ossia::logger().error("Error in websocket processing");
    }
  }};
  m_oscServer->run();
}

void oscquery_server_protocol::stop()
{
  // Withdraw the announcements first, as the asio server does: a server
  // stopped but not destroyed is no longer announced
  m_zeroconfServerWS = {};
  m_zeroconfServerOSC = {};

  try
  {
    m_oscServer->stop();
  }
  catch(...)
  {
    logger().error("Error when stopping osc server");
  }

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
  }
  catch(...)
  {
    logger().error("Error when freeing connections");
  }

  try
  {
    m_websocketServer->stop();
  }

  catch(...)
  {
    logger().error("Error when stopping WS server");
  }
  if(m_serverThread.joinable())
    m_serverThread.join();
}

oscquery_client* oscquery_server_protocol::find_client(const connection_handler& hdl)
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
      detail::metadata<Attr>::key(),
      [](const std::pair<const std::string, std::string>& str,
         ossia::net::parameter_data& addr) {
    query_parser::parse(Attr{}, str.second, addr);
      });
}

using query_reader_map_type = string_view_map<map_setter_fun>;

static auto& querySetterMap()
{
  static const query_reader_map_type map{[] {
    query_reader_map_type attr_impl;
    using namespace ossia::net;

    // Remaining metadata
    ossia::for_each_tagged(detail::all_attributes{}, [&](auto attr) {
      using type = typename decltype(attr)::type;
      attr_impl.insert(make_setter_pair(type{}));
    });

    return attr_impl;
  }()};

  return map;
}

void oscquery_server_protocol::add_node(
    std::string_view parent_path, const string_map<std::string>& parameters)
{
  // /foo/bar/baz?ADD_NODE=tutu&VALUE="[hi]"
  net::parameter_data address;
  auto& map = querySetterMap();

  const auto& name_it = parameters.find(detail::add_node());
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

  m_functionQueue.enqueue(
      [this, parent_path_str = std::string(parent_path), addr = std::move(address)] {
    m_device->on_add_node_requested(parent_path_str, addr);
  });
}

void oscquery_server_protocol::remove_node(
    std::string_view path, const std::string& node)
{
  m_functionQueue.enqueue([this, path_str = std::string(path), node_cp = node] {
    m_device->on_remove_node_requested(path_str, node_cp);
  });
}

void oscquery_server_protocol::rename_node(
    std::string_view path, const std::string& new_name)
{
  m_functionQueue.enqueue([this, path_str = std::string(path), name = new_name] {
    m_device->on_rename_node_requested(path_str, name);
  });
}

void oscquery_server_protocol::on_OSCMessage(
    const oscpack::ReceivedMessage& m, oscpack::IpEndpointName ip)
{
  auto ident = [&] {
    std::lock_guard lck{m_clientsMutex};
    auto id = client_identifier(m_clients, ip);
    if(id)
      for(auto& c : m_clients)
        if((uintptr_t)c->connection.lock().get() == id)
        {
          c->packets++;
          break;
        }
    return id;
  }();
  if(!ident)
    record_sender(
        boost::asio::ip::address_v4((boost::asio::ip::address_v4::uint_type)ip.address)
            .to_string(),
        (uint16_t)ip.port);
  on_osc_message_from(m, ident);
}

void oscquery_server_protocol::record_sender(const std::string& ip, uint16_t port)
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

bool oscquery_server_protocol::on_client_name(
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

std::string oscquery_server_protocol::query_peers()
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
      // A source that a client has since declared is that client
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

void oscquery_server_protocol::on_osc_message_from(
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

void oscquery_server_protocol::record_sent(
    std::string address, const ossia::value& v, uintptr_t skipped)
{
  m_sent.record(std::move(address), v, skipped);
}

std::optional<ossia::value>
oscquery_server_protocol::sent_within_window(std::string_view address, uintptr_t origin)
{
  return m_sent.within(address, origin, crossing_window());
}

void oscquery_server_protocol::answer_crossing(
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
      ossia::oscquery::osc_writer::send_message(*param, value, client.sender->socket());
    else
      m_websocketServer->send_binary_message(
          client.connection, osc_writer::to_message(*param, value));
    break;
  }
}

void oscquery_server_protocol::on_connectionOpen(const connection_handler& hdl)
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

void oscquery_server_protocol::on_connectionClosed(const connection_handler& hdl)
{
  m_judgedCalls.forget_author((uintptr_t)hdl.lock().get());
  {
    lock_t lock(m_clientsMutex);
    auto it = ossia::find_if(m_clients, [&](auto& clt) { return *clt == hdl; });
    if(it != m_clients.end())
    {
      m_clients.erase(it);
    }
  }

  onClientDisconnected(m_websocketServer->get_remote_endpoint(hdl));
}

void oscquery_server_protocol::on_nodeCreated(const net::node_base& n)
try
{
  const auto mess = json_writer::path_added(n, m_applyAccess);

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

void oscquery_server_protocol::on_nodeRemoved(const net::node_base& n)
try
{
  const auto mess = json_writer::path_removed(n.osc_address());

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

void oscquery_server_protocol::on_parameterChanged(const ossia::net::parameter_base& p)
{
  // Created, or removed from a node that stays: for a node taken out of the
  // tree, its PATH_REMOVED says it all
  if(p.get_node().is_removed())
    return;

  on_attributeChanged(p.get_node(), ossia::net::text_value_type());
}

void oscquery_server_protocol::on_attributeChanged(
    const net::node_base& n, std::string_view attr)
try
{
  const auto mess = json_writer::attributes_changed(n, attr);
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

void oscquery_server_protocol::on_nodeRenamed(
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
  const auto mess = json_writer::path_renamed(old_addr, n.osc_address());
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

void oscquery_server_protocol::disable_zeroconf()
{
  m_disableZeroconf = true;
  m_zeroconfServerWS = {};
  m_zeroconfServerOSC = {};
}

void oscquery_server_protocol::set_zeroconf_servers(
    net::zeroconf_server oscquery_server, net::zeroconf_server osc_server)
{
  m_zeroconfServerWS = std::move(oscquery_server);
  m_zeroconfServerOSC = std::move(osc_server);
}

void oscquery_server_protocol::update_zeroconf()
{
  if(m_disableZeroconf)
    return;

  try
  {
    m_zeroconfServerWS = net::make_zeroconf_server(
        get_device().get_name(), "_oscjson._tcp", "", m_wsPort, 0);
  }
  catch(const std::exception& e)
  {
    logger().error("oscquery_server_protocol::update_zeroconf: {}", e.what());
  }
  catch(...)
  {
    logger().error("oscquery_server_protocol::update_zeroconf: error.");
  }

  try
  {
    m_zeroconfServerOSC = net::make_zeroconf_server(
        get_device().get_name(), "_osc._udp", "", m_oscPort, 0);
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

ossia::net::server_reply oscquery_server_protocol::on_WSrequest(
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
        message, get_query_answerer{}(*this, hdl));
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
      auto s = json_query_answerer{}(*this, hdl, doc);
      return std::string{};
    }
  }
  // Exceptions are catched in the caller.

  return {};
}

ossia::net::server_reply oscquery_server_protocol::on_BinaryWSrequest(
    const oscquery_server_protocol::connection_handler& hdl, const std::string& message)
{
  // The connection identifies the client, as for its other messages: a value
  // the device echoes does not go back to it
  uintptr_t origin = 0;
  {
    lock_t lock(m_clientsMutex);
    for(auto& c : m_clients)
      if(*c == hdl)
      {
        c->packets++;
        origin = (uintptr_t)hdl.lock().get();
        break;
      }
  }
  auto handler
      = [this, origin](const oscpack::ReceivedMessage& m, const oscpack::IpEndpointName&) {
    this->on_osc_message_from(m, origin);
  };
  osc::listener<decltype(handler)> h{handler};
  if(!message.empty() && message[0] == '#')
  {
    // A bundle: what it writes reaches the other clients in one
    detail::applied_bundle<oscquery_server_protocol> bundle{*this};
    h.ProcessPacket(message.data(), message.size(), {});
  }
  else
  {
    h.ProcessPacket(message.data(), message.size(), {});
  }

  return {};
}
}

oscquery_device::oscquery_device(uint16_t osc_port, uint16_t ws_port, std::string name)
    : device{std::make_unique<oscquery::oscquery_server_protocol>(osc_port, ws_port), name}
    , protocol{static_cast<oscquery::oscquery_server_protocol&>(device.get_protocol())}
{
}

oscquery_device::~oscquery_device() = default;
}
