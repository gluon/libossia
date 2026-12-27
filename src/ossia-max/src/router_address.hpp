#pragma once
#include <ossia/network/common/path.hpp>

#include <optional>
#include <regex>
#include <string>
#include <string_view>

/**
 * The Max-independent part of ossia.router: one address of the object, and
 * whether a message goes to its outlet. Tested by tests/Network/RouterAddressTest.cpp.
 */
namespace ossia
{
namespace max_binding
{
class router_address
{
public:
  //! A default-constructed address, or one whose set() threw, takes nothing.
  router_address() = default;

  /**
   * An address of one level or more, with or without its first '/', and with or
   * without wildcards. Throws std::regex_error on a wildcard that is not closed.
   */
  void set(std::string address)
  {
    m_kind = none;

    if(!address.empty() && address[0] == '/')
      address = address.substr(1);

    const bool simple = ossia::traversal::is_pattern(address);
    ossia::net::expand_ranges(address);
    address = ossia::traversal::substitute_characters(address);

    if(!simple)
      m_regex = std::regex("^/?" + address + "($|/)");
    m_address = std::move(address);
    m_kind = simple ? literal : wildcard;
  }

  /**
   * What is left of the address of a message after this one, when this one takes
   * it: whole levels only. The view goes to the end of the given one.
   */
  std::optional<std::string_view> match(std::string_view address) const
  {
    switch(m_kind)
    {
      case literal: {
        auto rest = address;
        if(rest.starts_with('/'))
          rest.remove_prefix(1);
        if(!rest.starts_with(m_address))
          return std::nullopt;
        rest.remove_prefix(m_address.size());
        if(!rest.empty() && rest[0] != '/')
          return std::nullopt;
        return rest;
      }
      case wildcard: {
        std::cmatch m;
        if(!std::regex_search(address.data(), address.data() + address.size(), m, m_regex))
          return std::nullopt;
        return address.substr(address.size() - m.suffix().length());
      }
      default:
        return std::nullopt;
    }
  }

private:
  enum
  {
    none,
    literal,
    wildcard
  } m_kind{none};
  std::string m_address;
  std::regex m_regex;
};
}
}
