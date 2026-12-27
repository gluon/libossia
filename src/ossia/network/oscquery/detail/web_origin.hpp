#pragma once
// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#include <ossia/network/sockets/http_request_info.hpp>

#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/host_name.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * \file web_origin.hpp
 *
 * Which web pages an OSCQuery server answers. A browser lets any page of any
 * site open a WebSocket to 127.0.0.1 or to an address of the local network,
 * and an OSCQuery server writes what comes on its WebSocket: without this,
 * a page left open in a tab could drive the parameters of a show.
 */
namespace ossia::oscquery::detail
{
inline std::string lower_case(std::string_view text)
{
  std::string r{text};
  std::transform(r.begin(), r.end(), r.begin(), [](char c) {
    return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
  });
  return r;
}

inline std::string_view trimmed(std::string_view t)
{
  while(!t.empty() && (t.front() == ' ' || t.front() == '\t'))
    t.remove_prefix(1);
  while(!t.empty() && (t.back() == ' ' || t.back() == '\t'))
    t.remove_suffix(1);
  return t;
}

//! The host of "host", "host:port" or "[ipv6]:port", in lower case, without
//! its final dot; empty when it is none of them
inline std::string host_of(std::string_view authority)
{
  auto port_ok = [](std::string_view p) {
    return p.empty()
           || (p.front() == ':' && std::all_of(p.begin() + 1, p.end(), [](char c) {
                return c >= '0' && c <= '9';
              }));
  };
  std::string_view host = trimmed(authority);
  if(!host.empty() && host.front() == '[')
  {
    const auto end = host.find(']');
    if(end == std::string_view::npos || !port_ok(host.substr(end + 1)))
      return {};
    return lower_case(host.substr(1, end - 1));
  }
  const auto colon = host.find(':');
  if(colon != std::string_view::npos)
  {
    if(!port_ok(host.substr(colon)))
      return {};
    host = host.substr(0, colon);
  }
  if(!host.empty() && host.back() == '.')
    host.remove_suffix(1);
  if(host.find_first_of("/\\?#@ \t") != std::string_view::npos)
    return {};
  return lower_case(host);
}

struct origin_parts
{
  std::string scheme, host;
  //! "scheme://host[:port]", in lower case
  std::string text;
};

//! An Origin header; nothing when it is not "scheme://...", as "null" is not
inline std::optional<origin_parts> parse_origin(std::string_view origin)
{
  origin = trimmed(origin);
  if(!origin.empty() && origin.back() == '/' && !origin.ends_with("://"))
    origin.remove_suffix(1);
  const auto sep = origin.find("://");
  if(sep == std::string_view::npos || sep == 0)
    return {};
  origin_parts r;
  r.scheme = lower_case(origin.substr(0, sep));
  r.host = host_of(origin.substr(sep + 3));
  r.text = lower_case(origin);
  return r;
}

inline std::optional<boost::asio::ip::address> ip_of(const std::string& host)
{
  boost::system::error_code ec;
  auto ip = boost::asio::ip::make_address(host, ec);
  if(ec)
    return {};
  if(ip.is_v6() && ip.to_v6().is_v4_mapped())
    ip = boost::asio::ip::make_address_v4(boost::asio::ip::v4_mapped, ip.to_v6());
  return ip;
}

//! An address no site of the Internet can have: this machine's, a private
//! network's, a link-local one
inline bool is_local_address(const boost::asio::ip::address& ip)
{
  if(ip.is_unspecified() || ip.is_loopback())
    return true;
  if(ip.is_v4())
  {
    const auto a = ip.to_v4().to_uint();
    return (a >> 24) == 10                 // 10/8
           || (a >> 20) == 0xac1           // 172.16/12
           || (a >> 16) == 0xc0a8          // 192.168/16
           || (a >> 16) == 0xa9fe          // 169.254/16
           || (a >> 22) == (0x64400000u >> 22); // 100.64/10
  }
  const auto b = ip.to_v6().to_bytes();
  return ip.to_v6().is_link_local() || (b[0] & 0xfe) == 0xfc; // fe80::/10, fc00::/7
}

//! A name no site of the Internet can have: localhost, a name without a dot,
//! one of .local (mDNS) or of the other endings kept for private networks
inline bool is_local_name(std::string_view host)
{
  if(host.empty())
    return false;
  if(host.find('.') == std::string_view::npos)
    return host.find(':') == std::string_view::npos;
  return host.ends_with(".localhost") || host.ends_with(".local")
         || host.ends_with(".internal") || host.ends_with(".home.arpa");
}

/**
 * \brief The rule of the OSCQuery servers.
 *
 * - No Origin header: a program that is not a browser, answered.
 * - A page whose origin is an address or a name of the local network, or the
 *   address the request reached, one of the origins allowed, or the page of
 *   an application (app://..., or file://, that of a file in the jweb of
 *   Max on macOS): answered. The name of the Internet this machine may have,
 *   http://console.example.org, is not one of those: to allow with
 *   set_allowed_origins().
 * - A page of any other site: refused, over HTTP as over the WebSocket.
 * - "null", a page opened from a file in most browsers, but also a frame any
 *   site can make: it may read over HTTP, and opens no WebSocket.
 * - A Host that is a name of the Internet other than this machine's: refused
 *   over HTTP. A site whose name was made to lead here sends no Origin when
 *   it reads, but its Host is that name. The short name of this machine under
 *   any domain, console.example.org for "console", is answered to a program,
 *   which may know the machine by its full name, and refused to a browser, as
 *   a site can take such a name. A browser is a request with an
 *   Accept-Language, or a User-Agent that starts with "Mozilla/".
 * - ADD_NODE, REMOVE_NODE and RENAME_NODE, which a GET is enough for: refused
 *   to the pages above that only read, and to a request a browser says comes
 *   from another site (Sec-Fetch-Site), an image for instance. A browser says
 *   so to 127.0.0.1, not over http to an address of the local network: there
 *   the image of another site still passes.
 */
class web_origin_rule
{
public:
  //! allowed: origins answered besides, "http://example.org:8080"; "null";
  //! or "*", every page, as before this rule
  explicit web_origin_rule(const std::vector<std::string>& allowed = {})
  {
    for(const auto& a : allowed)
    {
      const auto text = lower_case(trimmed(a));
      if(text == "*")
        m_everything = true;
      else if(text == "null")
        m_null = true;
      else if(auto o = parse_origin(text))
      {
        m_origins.push_back(o->text);
        m_hosts.push_back(o->host);
      }
    }
  }

  //! Whether the request is answered
  bool operator()(const ossia::net::http_request_info& r) const
  {
    if(m_everything)
      return true;

    const bool changes_tree = changes_the_tree(r.target);
    bool page = r.fetch_site == "cross-site" || r.fetch_site == "same-site";
    for(auto header : r.origins)
    {
      header = trimmed(header);
      if(header.empty())
        continue;
      if(lower_case(header) == "null")
      {
        if(m_null)
          return true;
        if(r.websocket)
          return false;
        page = true;
        continue;
      }
      const auto o = parse_origin(header);
      if(!o || !origin_allowed(*o, r.local))
        return false;
      page = false;
    }
    if(page && changes_tree)
      return false;

    if(!r.websocket)
      for(auto header : r.hosts)
        if(!host_allowed(host_of(header), r.browser))
          return false;
    return true;
  }

private:
  static bool contains(const std::vector<std::string>& v, const std::string& s)
  {
    return std::find(v.begin(), v.end(), s) != v.end();
  }

  static bool changes_the_tree(std::string_view target)
  {
    const auto q = target.find('?');
    if(q == std::string_view::npos)
      return false;
    const auto query = target.substr(q);
    for(std::string_view command : {"ADD_NODE", "REMOVE_NODE", "RENAME_NODE"})
      if(query.find(command) != std::string_view::npos)
        return true;
    // Escaped, it could be any of them
    return query.find('%') != std::string_view::npos
           && query.find('=') != std::string_view::npos;
  }

  bool origin_allowed(const origin_parts& o, const boost::asio::ip::address& reached) const
  {
    if(o.scheme != "http" && o.scheme != "https")
      return true;
    if(contains(m_origins, o.text) || is_local_name(o.host))
      return true;
    const auto ip = ip_of(o.host);
    return ip && (is_local_address(*ip) || *ip == ip_of(reached.to_string()));
  }

  bool host_allowed(const std::string& host, bool browser) const
  {
    // None, or nothing a browser would send
    if(host.empty() || is_local_name(host) || ip_of(host) || contains(m_hosts, host))
      return true;
    // This machine's name; under any domain for a program only, as the first
    // label of the name of a site can be made the same
    boost::system::error_code ec;
    const auto machine = lower_case(boost::asio::ip::host_name(ec));
    if(ec || machine.empty())
      return false;
    return host == machine
           || (!browser
               && host.substr(0, host.find('.')) == machine.substr(0, machine.find('.')));
  }

  std::vector<std::string> m_origins, m_hosts;
  bool m_everything{}, m_null{};
};
}
