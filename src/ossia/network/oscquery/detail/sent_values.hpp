// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
#include <ossia/network/value/value.hpp>

#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ossia::oscquery::detail
{
/**
 * @brief What an OSCQuery server last sent each client, by address
 *
 * A server sends a value on its own to every client, or to every client but
 * the one it comes from. A write of a client that arrives shortly after the
 * server sent that client another value crossed it: the server answers with
 * its final value. What counts is what that client was sent, so the value a
 * client was sent stays the one to compare with while the server forwards
 * that client's own writes to the others: of several writes that cross one
 * value of the server, each is answered.
 */
class sent_values
{
public:
  using clock = std::chrono::steady_clock;

  //! v was sent at address to every client but skipped (0: to every client)
  void record(std::string address, const ossia::value& v, uintptr_t skipped = 0)
  {
    const auto now = clock::now();
    std::lock_guard lock{m_mutex};
    auto [it, added] = m_sent.try_emplace(std::move(address));
    auto& e = it->second;
    if(!skipped || added)
      e.before.reset();
    else if(e.skipped != skipped)
      // Until now it was sent what the others were
      e.before = e.others;
    // else: skipped again, what it was sent has not changed
    e.others = sent{now, v};
    e.skipped = skipped;
  }

  //! The value client was sent at address less than window ago, if any
  std::optional<ossia::value>
  within(std::string_view address, uintptr_t client, std::chrono::milliseconds window)
  {
    if(window.count() <= 0)
      return std::nullopt;
    std::lock_guard lock{m_mutex};
    auto it = m_sent.find(std::string(address));
    if(it == m_sent.end())
      return std::nullopt;
    const auto& e = it->second;
    const sent* s = e.skipped == client ? (e.before ? &*e.before : nullptr) : &e.others;
    if(!s || clock::now() - s->time > window)
      return std::nullopt;
    return s->value;
  }

private:
  struct sent
  {
    clock::time_point time;
    ossia::value value;
  };
  struct entry
  {
    // The last value sent, to every client but skipped
    sent others;
    uintptr_t skipped{};
    // What skipped was sent last, before
    std::optional<sent> before;
  };
  std::mutex m_mutex;
  std::unordered_map<std::string, entry> m_sent;
};
}
