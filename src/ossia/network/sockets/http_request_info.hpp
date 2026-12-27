#pragma once
// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#include <boost/asio/ip/address.hpp>

#include <string_view>
#include <vector>

namespace ossia::net
{
//! What an HTTP request, the one that opens a WebSocket included, says of
//! who makes it. The texts last as long as the request.
struct http_request_info
{
  std::string_view target;
  //! Each Origin and each Host header
  std::vector<std::string_view> origins, hosts;
  //! Sec-Fetch-Site, empty when there is none
  std::string_view fetch_site;
  //! Sent by a browser: a page of Firefox can change its User-Agent, and any
  //! page empty its Accept-Language, not take it out
  bool browser{};
  //! The address of this machine it reached
  boost::asio::ip::address local;
  bool websocket{};
};
}
