// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
#include <ossia/network/base/bundle.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/base/parameter_data.hpp>
#include <ossia/network/osc/detail/bundle.hpp>
#include <ossia/network/oscquery/detail/osc_writer.hpp>

#include <functional>
#include <span>
#include <string_view>
#include <vector>

/**
 * \file server_bundles.hpp
 *
 * How an OSCQuery server sends a bundle of values to its clients, shared by
 * the two servers: each client gets the addresses it listens to, in OSC
 * bundles of at most 1400 bytes.
 */
namespace ossia::oscquery::detail
{
// With set_apply_access, the value of a parameter that can only be written
// is read by no client: it is not in the tree, and it is not sent to those
// that listen to it.
inline bool write_only(const ossia::net::parameter_base* p, bool apply_access)
{
  return apply_access && p->get_access() == ossia::access_mode::SET;
}
inline bool write_only(const ossia::net::full_parameter_data& p, bool apply_access)
{
  return apply_access && p.get_access() == ossia::access_mode::SET;
}
inline bool write_only(const ossia::bundle_element& e, bool apply_access)
{
  return apply_access && e.parameter->get_access() == ossia::access_mode::SET;
}

inline ossia::value bundled_value(const ossia::net::parameter_base* p)
{
  return p->value();
}
inline ossia::value bundled_value(const ossia::net::full_parameter_data& p)
{
  return p.value();
}
inline const ossia::value& bundled_value(const ossia::bundle_element& e)
{
  return e.values;
}

constexpr std::size_t osc_bundle_header_size = 16; // "#bundle\0" and the time tag
// Over UDP a bundle stays under a usual Ethernet MTU
constexpr std::size_t osc_udp_bundle_limit = 1400;

using bundle_writer = std::function<bool(std::string_view, bool)>;

// One OSC bundle of the elements, built by make(elements, written):
// written(bundle) for the bundle made
template <typename Element, typename Make>
bool write_bundles(std::span<Element> elements, Make make)
{
  bool ok = !elements.empty();
  std::size_t begin = 0, size = osc_bundle_header_size;
  auto send = [&](std::size_t end) {
    if(end == begin)
      return;
    ok &= make(elements.subspan(begin, end - begin));
    begin = end;
    size = osc_bundle_header_size;
  };
  for(std::size_t i = 0; i < elements.size(); i++)
  {
    const auto& e = elements[i];
    const std::size_t message
        = 4
          + ossia::oscquery::osc_writer::to_message(
                ossia::net::access_parameter(e), bundled_value(e))
                .size();
    if(i > begin && size + message > osc_udp_bundle_limit)
      send(i);
    size += message;
  }
  send(elements.size());
  return ok;
}

// Parameters with their current value (a parameter comes once), in OSC
// bundles of at most 1400 bytes; a message too large for one goes alone.
template <typename Element, typename Policy>
bool write_parameters_bundles(
    std::span<Element> elements, Policy policy, const bundle_writer& write)
{
  return write_bundles(elements, [&](std::span<Element> part) {
    if(auto b = ossia::net::make_bundle(policy, part))
      return write(std::string_view{b->data.data(), b->data.size()}, b->critical);
    return false;
  });
}

// Elements that each carry their own value (a parameter may come several
// times), in OSC bundles of at most 1400 bytes.
template <typename Policy>
bool write_values_bundles(
    std::span<ossia::bundle_element> elements, Policy policy, const bundle_writer& write)
{
  return write_bundles(elements, [&](std::span<ossia::bundle_element> part) {
    bool ok = true;
    ossia::net::make_bundle_bounded(policy, part, [&](const ossia::net::bundle& b) {
      ok &= write(std::string_view{b.data.data(), b.data.size()}, b.critical);
    });
    return ok;
  });
}

// A bundle holds several addresses, and each client gets those it listens to:
// the clients that get them all share one bundle. Called with the clients
// locked. send(elements, write) builds the bundles of elements and gives each
// to write; write_to(client, data, critical) sends one to a client. With
// apply_access, the write-only parameters are left out.
template <typename Clients, typename Elements, typename AddressOf, typename Send, typename WriteTo>
bool write_to_listeners(
    Clients& clients, bool apply_access, Elements& elements, AddressOf address_of,
    Send send, WriteTo write_to)
{
  using element = std::decay_t<decltype(*std::begin(elements))>;
  using client_type = std::decay_t<decltype(**std::begin(clients))>;
  bool ok = true;
  std::vector<client_type*> whole;
  for(auto& client_p : clients)
  {
    auto& client = *client_p;
    std::vector<element> subset;
    for(auto& e : elements)
      if(!write_only(e, apply_access) && client.listens_to(address_of(e)))
        subset.push_back(e);

    if(subset.size() == std::size(elements))
      whole.push_back(&client);
    else if(!subset.empty())
      ok &= send(subset, [&](std::string_view data, bool critical) {
        write_to(client, data, critical);
        return true;
      });
  }
  if(!whole.empty())
    ok &= send(elements, [&](std::string_view data, bool critical) {
      for(auto* client : whole)
        write_to(*client, data, critical);
      return true;
    });
  return ok;
}
}
