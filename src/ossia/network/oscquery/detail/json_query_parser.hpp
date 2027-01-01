#pragma once
#include <ossia/network/base/message_origin_identifier.hpp>
#include <ossia/network/osc/detail/osc_receive.hpp>
#include <ossia/network/oscquery/detail/json_parser.hpp>
#include <ossia/network/oscquery/detail/json_writer.hpp>
#include <ossia/network/oscquery/detail/outbound_visitor.hpp>
#include <ossia/network/oscquery/oscquery_client.hpp>
#include <ossia/network/oscquery/oscquery_server.hpp>

#include <algorithm>
#include <mutex>
#include <vector>
namespace ossia::oscquery
{

//! A value a client writes as JSON, {"/address": value}: applied as its OSC
//! messages are, with the client it comes from. With apply_access, a
//! read-only parameter is not written.
struct json_client_value_applier
{
  ossia::net::message_origin_identifier id;
  std::string_view address;
  const rapidjson::Value& value;
  bool apply_access{};
  const detail::call_receiver* calls{};

  bool writable(const ossia::net::parameter_base& param) const noexcept
  {
    return !apply_access || param.get_access() != ossia::access_mode::GET;
  }

  void on_listened_value(
      ossia::net::parameter_base& param, ossia::net::device_base& dev,
      ossia::net::network_logger&)
  {
    on_value(param, dev);
  }

  void on_value(ossia::net::parameter_base& param, ossia::net::device_base& dev)
  {
    ossia::value written;
    if(auto v = received(param, written); v.valid())
    {
      dev.apply_incoming_message(
          {id.protocol, id.identifier, &written}, param, std::move(v));
    }
  }

  void on_value_quiet(ossia::net::parameter_base& param, ossia::net::device_base& dev)
  {
    ossia::value written;
    if(auto v = received(param, written); v.valid())
    {
      dev.apply_incoming_message_quiet(
          {id.protocol, id.identifier, &written}, param, std::move(v));
    }
  }

  // As over OSC: clipped to the RANGE, and as the client wrote it. Not valid
  // when there is nothing to apply
  ossia::value received(ossia::net::parameter_base& param, ossia::value& written) const
  {
    if(!writable(param))
      return {};
    written = json_parser::value_for(param, value);
    auto v = bound_value(param.get_domain(), written, param.get_bounding());
    if(!detail::to_apply(calls, param, v, written, id.identifier))
      return {};
    if(!same_type(written, value))
      written = json_parser::read_any_value(value);
    return v;
  }

  // JSON does not tell 1 from 1.0: a number is one for an int and a float
  static bool same_type(const ossia::value& v, const rapidjson::Value& json)
  {
    const auto numbers = [&](std::size_t n) {
      if(!json.IsArray() || json.Size() != n)
        return false;
      for(auto& x : json.GetArray())
        if(!x.IsNumber())
          return false;
      return true;
    };
    switch(v.get_type())
    {
      case ossia::val_type::INT:
      case ossia::val_type::FLOAT:
        return json.IsNumber();
      case ossia::val_type::BOOL:
        return json.IsBool();
      case ossia::val_type::STRING:
        return json.IsString();
      case ossia::val_type::VEC2F:
        return numbers(2);
      case ossia::val_type::VEC3F:
        return numbers(3);
      case ossia::val_type::VEC4F:
        return numbers(4);
      case ossia::val_type::LIST:
        return json.IsArray();
      default:
        return false;
    }
  }

  void on_unhandled(ossia::net::device_base& dev)
  {
    dev.on_unhandled_message(std::string(address), json_parser::read_any_value(value));
  }

  void log(ossia::net::network_logger&) { }
};

/**
 * @brief OSCQuery JSON query-answering logic.
 *
 * Used by the server to answer client requests.
 */
struct json_query_answerer
{
  template <typename Protocol>
  auto operator()(
      Protocol& proto, const typename Protocol::connection_handler& hdl,
      const rapidjson::Document& doc)
  {
    // [ { "/addr/val" : 123 } ] or { "/addr/val": 123 }
    if(doc.IsArray())
    {
      const auto& arr = doc.GetArray();
      for(const auto& e : arr)
      {
        write_values(proto, hdl, e);
      }
    }
    else if(doc.IsObject())
    {
      switch(json_parser::message_type(doc))
      {
        case message_type::StartOscStreaming:
          handle_start_streaming(proto, hdl, doc);
          break;
        case message_type::Listen:
          handle_listen(proto, hdl, doc);
          break;
        case message_type::Ignore:
          handle_ignore(proto, hdl, doc);
          break;
        default:
          write_values(proto, hdl, doc);
          break;
      }
    }
    return rapidjson::StringBuffer{};
  }

  // The values of an object, by address: each goes the way of an OSC message
  // of that client. It is not sent back to it, it reaches the other clients
  // when the device echoes, and a value of the server it crossed is answered.
  template <typename Protocol>
  static void write_values(
      Protocol& proto, const typename Protocol::connection_handler& hdl,
      const rapidjson::Value& obj)
  {
    if(!obj.IsObject())
      return;
    const auto origin = (uintptr_t)hdl.lock().get();
    const ossia::net::message_origin_identifier id{proto, origin};
    for(auto it = obj.MemberBegin(), end = obj.MemberEnd(); it != end; ++it)
    {
      const auto address = get_string_view(it->name);
      if(address.empty() || address[0] != '/')
      {
        proto.get_device().on_unhandled_message(
            std::string(address), json_parser::read_any_value(it->value));
        continue;
      }
      auto sent = origin ? proto.sent_within_window(address, origin) : std::nullopt;
      ossia::net::on_input_message<true>(
          address,
          json_client_value_applier{
              id, address, it->value, proto.get_apply_access(), &proto.m_onCall},
          proto.m_listening, proto.get_device(), proto.m_logger);
      if(!sent && origin)
        sent = proto.sent_within_window(address, origin);
      if(sent)
        proto.answer_crossing(address, origin, *sent);
    }
  }

  template <typename Protocol>
  static json_writer::string_t handle_start_streaming(
      Protocol& proto, const oscquery_server_protocol::connection_handler& hdl,
      const rapidjson::Document& doc)
  {
    auto m = doc.FindMember("DATA");
    if(m == doc.MemberEnd())
      return {};
    if(!m->value.IsObject())
      return {};
    auto obj = m->value.GetObject();
    auto remote_server_port_it = obj.FindMember(detail::local_server_port().data());
    auto remote_sender_port_it = obj.FindMember(detail::local_sender_port().data());

    if(remote_server_port_it == obj.MemberEnd())
      return {};
    if(!remote_server_port_it->value.IsInt())
      return {};

    int remote_server = remote_server_port_it->value.GetInt();
    int remote_sender = 0;
    // Not a UDP port: 66770 is not 1234
    if(remote_server < 1 || remote_server > 65535)
      return {};

    if(remote_sender_port_it != obj.MemberEnd())
    {
      if(remote_sender_port_it->value.IsInt())
      {
        remote_sender = remote_sender_port_it->value.GetInt();
        if(remote_sender < 1 || remote_sender > 65535)
          remote_sender = 0;
      }
    }

    return open_osc_sender(proto, hdl, remote_server, remote_sender);
  }

  template <typename Protocol>
  static json_writer::string_t open_osc_sender(
      Protocol& proto, const typename Protocol::connection_handler& hdl, int port,
      int remotePort)
  {
    // The client's OSC sender is part of the m_clients set, which is guarded
    // by m_clientsMutex (push() reads client.sender under that lock). Set it up
    // while holding the same lock so we don't race the producer thread, and so
    // the client cannot be removed between lookup and use (find_client alone
    // releases the lock before returning a raw pointer).
    std::lock_guard lock{proto.m_clientsMutex};

    auto it = std::find_if(
        proto.m_clients.begin(), proto.m_clients.end(),
        [&](const auto& clt) { return *clt == hdl; });

    if(it == proto.m_clients.end())
    {
      // It's an http-connecting client - we can't open a streaming connection
      // to it
      throw bad_request_error{"Client not found"};
    }

    if(port != 0)
    {
      // Then we set-up the sender
      (*it)->open_osc_sender(proto, port);
      // The values it was sent so far wait on its WebSocket: UDP starts once
      // they have left, so that it gets them in the order they were sent
      (*it)->osc_ready->store(false);
      proto.m_websocketServer->after_pending_writes(
          hdl, [ready = (*it)->osc_ready] { ready->store(true); });
      if(remotePort != 0)
      {
        (*it)->remote_sender_port = remotePort;
      }
    }

    return {};
  }

  template <typename Protocol>
  static json_writer::string_t handle_listen(
      Protocol& proto, const typename Protocol::connection_handler& hdl,
      const rapidjson::Document& doc)
  {
    ossia::net::tree_reading reading{proto.get_device()};
    auto nodes = nodes_of(proto, doc);

    // Under the lock of the clients, as in open_osc_sender: stop() frees them
    // under it, and the client found lives until the LISTEN is applied
    std::lock_guard lock{proto.m_clientsMutex};
    auto it = std::find_if(
        proto.m_clients.begin(), proto.m_clients.end(),
        [&](const auto& clt) { return *clt == hdl; });
    if(it == proto.m_clients.end())
      throw bad_request_error{"Client not found"};

    for(auto n : nodes)
    {
      (*it)->start_listen(n->osc_address(), n->get_parameter());
    }
    return {};
  }

  template <typename Protocol>
  static json_writer::string_t handle_ignore(
      Protocol& proto, const typename Protocol::connection_handler& hdl,
      const rapidjson::Document& doc)
  {
    ossia::net::tree_reading reading{proto.get_device()};
    auto nodes = nodes_of(proto, doc);

    // Under the lock of the clients, as handle_listen
    std::lock_guard lock{proto.m_clientsMutex};
    auto it = std::find_if(
        proto.m_clients.begin(), proto.m_clients.end(),
        [&](const auto& clt) { return *clt == hdl; });
    if(it == proto.m_clients.end())
      throw bad_request_error{"Client not found"};

    for(auto n : nodes)
    {
      (*it)->stop_listen(n->osc_address());
    }
    return {};
  }

  // The nodes a LISTEN or an IGNORE names in DATA. Found before the lock of
  // the clients is taken: the search walks the tree under its own locks.
  template <typename Protocol>
  static std::vector<ossia::net::node_base*>
  nodes_of(Protocol& proto, const rapidjson::Document& doc)
  {
    auto m = doc.FindMember("DATA");
    if(m == doc.MemberEnd() || !m->value.IsString())
      return {};
    return ossia::net::find_nodes(
        proto.get_device().get_root_node(), m->value.GetString());
  }
};
}
