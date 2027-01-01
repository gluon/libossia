#pragma once
#include <ossia/detail/small_vector.hpp>
#include <ossia/detail/string_map.hpp>
#include <ossia/network/exceptions.hpp>
#include <ossia/network/oscquery/detail/function_calls.hpp>
#include <ossia/network/oscquery/detail/html_writer.hpp>
#include <ossia/network/oscquery/detail/json_writer.hpp>
#include <ossia/network/oscquery/detail/outbound_visitor.hpp>
#include <ossia/network/oscquery/oscquery_client.hpp>
#include <ossia/network/oscquery/oscquery_server.hpp>

#include <algorithm>
#include <mutex>

namespace ossia
{
namespace net
{
struct parameter_data;
}
namespace oscquery
{

/**
 * @brief OSCQuery get query-answering logic.
 *
 * This is used for both http and ws requests.
 */
class get_query_answerer
{
public:
  //! A node attribute of the proposal (lines 79 to 81, 96 to 114) or a key
  //! this server declares in the EXTENSIONS of HOST_INFO: a query for one it
  //! does not serve is 204, any other unknown attribute 400.
  static bool proposal_or_declared(std::string_view key) noexcept
  {
    static constexpr std::string_view keys[]{
        // proposal
        "FULL_PATH", "CONTENTS", "TYPE", "ACCESS", "VALUE", "RANGE", "DESCRIPTION",
        "TAGS", "EXTENDED_TYPE", "UNIT", "CRITICAL", "CLIPMODE", "OVERLOADS", "HTML",
        // declared in EXTENSIONS (json_writer::query_host_info)
        "OSC_STREAMING", "LISTEN", "IGNORE", "ECHO", "PATH_CHANGED", "PATH_RENAMED",
        "PATH_ADDED", "PATH_REMOVED", "PEERS", "CLIENT_NAME"};
    for(auto k : keys)
      if(k == key)
        return true;
    return false;
  }

  //! One unknown attribute makes the whole request a bad one, whatever it
  //! asks: HOST_INFO, PEERS, HTML or a node attribute (proposal, line 71).
  //! ADD_NODE, REMOVE_NODE and RENAME_NODE, extensions of ossia whose query
  //! carries other keys (the attributes of the node to add), are not checked
  static void reject_unknown(const string_map<std::string>& parameters)
  {
    for(const auto& elt : parameters)
      if(elt.first != "HOST_INFO"
         && !oscquery::json_writer::known_attribute(elt.first)
         && !proposal_or_declared(elt.first))
        throw bad_request_error{"Unknown attribute: " + elt.first};
  }

  template <typename OscqueryProtocol>
  static json_writer::string_t handle_listen(
      OscqueryProtocol& proto, const oscquery_server_protocol::connection_handler& hdl,
      ossia::net::node_base& node, std::string_view path, const std::string& listen_text)
  {
    // Under the lock of the clients, as json_query_answerer::open_osc_sender:
    // stop() frees them under it, and the client found lives until the
    // LISTEN is applied
    std::lock_guard lock{proto.m_clientsMutex};
    auto it = std::find_if(
        proto.m_clients.begin(), proto.m_clients.end(),
        [&](const auto& clt) { return *clt == hdl; });

    if(it != proto.m_clients.end())
    {
      auto& clt = **it;
      // Then we enable / disable listening
      if(listen_text == detail::text_true())
      {
        clt.start_listen(std::string(path), node.get_parameter());
        return {};
      }
      else if(listen_text == detail::text_false())
      {
        clt.stop_listen(std::string(path));
        return {};
      }
      else
      {
        throw bad_request_error{"Wrong arguments to listen query: " + listen_text};
        return {};
      }
    }
    else
    {
      throw bad_request_error{"Client not found"};
      return {};
    }
  }

  template <typename OscqueryProtocol>
  auto operator()(
      OscqueryProtocol& proto, const oscquery_server_protocol::connection_handler& hdl)
  {
    return [&proto, &hdl](
               std::string_view path,
               string_map<std::string>&& parameters) -> ossia::net::server_reply {
      // The host may remove what is found while the answer is written
      ossia::net::tree_reading reading{proto.get_device()};
      // Here we handle the url elements relative to oscquery
      if(parameters.size() == 0)
      {
        auto& root = proto.get_device().get_root_node();
        if(path == "/")
        {
          return oscquery::json_writer::query_namespace(root, proto.get_apply_access());
        }
        else
        {
          auto node = ossia::net::find_node(root, path);
          if(node)
            return oscquery::json_writer::query_namespace(
                *node, proto.get_apply_access());
          else
            throw node_not_found_error{std::string(path)};
        }
      }
      else
      {
        // An optional extension to the proposal, declared in EXTENSIONS. At
        // the root only: elsewhere it is an attribute this server does not know
        if constexpr(requires { proto.query_peers(); })
        {
          if(path == "/" && parameters.find("PEERS") != parameters.end())
          {
            reject_unknown(parameters);
            ossia::net::server_reply r{proto.query_peers()};
            r.type = ossia::net::server_reply::data_type::json;
            return r;
          }
        }

        auto host_it = parameters.find("HOST_INFO");
        if(host_it == parameters.end())
        {
          auto node = ossia::net::find_node(proto.get_device().get_root_node(), path);
          // First check if we have the path
          if(!node)
            throw node_not_found_error{std::string(path)};

          // LISTEN
          auto listen_it = parameters.find(detail::listen());
          if(listen_it != parameters.end())
          {
            return handle_listen(proto, hdl, *node, path, listen_it->second);
          }

          // HTML
          auto html_it = parameters.find("HTML");
          if(html_it != parameters.end())
          {
            reject_unknown(parameters);
            return static_html_builder{}.build_tree(*node);
          }

          // ADD_NODE
          auto add_instance_it = parameters.find(detail::add_node());
          if(add_instance_it != parameters.end())
          {
            proto.add_node(path, std::move(parameters));
            return {};
          }

          // REMOVE_NODE
          auto rm_instance_it = parameters.find(detail::remove_node());
          if(rm_instance_it != parameters.end())
          {
            // Value is the child to remove
            proto.remove_node(path, rm_instance_it->second);
            return {};
          }

          // RENAME_NODE
          auto rn_instance_it = parameters.find(detail::rename_node());
          if(rn_instance_it != parameters.end())
          {
            // Value is the child to remove
            proto.rename_node(path, rn_instance_it->second);
            return {};
          }

          // All the value-less parameters. Proposal, line 71: an attribute
          // outside the proposal and outside what this server serves or
          // declares in EXTENSIONS is a bad request, even beside a served one
          ossia::small_vector<std::string, 5> attributes;
          for(const auto& elt : parameters)
          {
            if(oscquery::json_writer::known_attribute(elt.first))
            {
              attributes.push_back(elt.first);
            }
            else if(!proposal_or_declared(elt.first))
            {
              throw bad_request_error{"Unknown attribute: " + elt.first};
            }
          }

          // With set_apply_access: the value of a write-only parameter
          // cannot be read, and a function holds none
          if(auto param = node->get_parameter();
             param
             && ((proto.get_apply_access()
                  && param->get_access() == ossia::access_mode::SET)
                 || detail::is_function(*param)))
          {
            attributes.erase(
                std::remove(
                    attributes.begin(), attributes.end(),
                    std::string{detail::attribute_value()}),
                attributes.end());
          }

          if(!attributes.empty())
          {
            return oscquery::json_writer::query_attributes(
                *node, attributes, proto.get_apply_access());
          }

          // A node attribute of the proposal, or an extension this server
          // declares, that it does not serve here (proposal, line 64)
          ossia::net::server_reply none;
          none.type = ossia::net::server_reply::data_type::no_content;
          return none;
        }
        else
        {
          reject_unknown(parameters);

          std::string local_client_ip = proto.m_websocketServer->get_local_ip(hdl);

          auto transports = [&]() -> std::vector<ossia::net::osc_server_configuration> {
            if constexpr(requires { proto.get_osc_port(); })
            {
              ossia::net::udp_server_configuration conf;
              conf.bind = "0.0.0.0";
              if constexpr(requires { proto.get_bind(); })
                if(!proto.bound_to_every_interface())
                  conf.bind = proto.get_bind();
              conf.port = proto.get_osc_port();
              return {conf};
            }
            else
            {
              return proto.get_transports();
            }
          };

          return oscquery::json_writer::query_host_info(
              proto.get_device().get_name(), transports(), local_client_ip,
              proto.get_ws_port(), proto.get_device().has_echo(),
              requires { proto.query_peers(); });
        }
      }
      return {};
    };
  }
};
}
}
