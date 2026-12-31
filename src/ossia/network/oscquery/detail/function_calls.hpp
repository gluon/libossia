#pragma once
#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_attributes.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/base/parameter_data.hpp>
#include <ossia/network/value/value.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

/**
 * \file function_calls.hpp
 *
 * The functions of an OSCQuery server, shared by the two servers
 * (oscquery_server.cpp, oscquery_server_asio.cpp). Rule R20 of spec/rules.md.
 *
 * A function is a parameter that can only be written and that has the
 * attribute LISTEN_CALLS (ossia::net::set_listen_calls), true or false. What a
 * client writes to it is a call: an event, not a value. With true, each call
 * accepted goes to the clients that listen to it, its author excepted.
 */
namespace ossia::oscquery::detail
{
inline std::optional<bool> calls_listened(const ossia::net::parameter_base& p)
{
  // The access first: the attributes of a setting are not looked up
  if(p.get_access() != ossia::access_mode::SET)
    return std::nullopt;
  return p.get_node().listen_calls();
}
//! As ossia::net::get_extended_type, which reads the attributes of the node:
//! here on the network thread
inline bool has_extended_type(const ossia::net::parameter_base& p)
{
  switch(p.get_value_type())
  {
    case ossia::val_type::VEC2F:
    case ossia::val_type::VEC3F:
    case ossia::val_type::VEC4F:
    case ossia::val_type::LIST:
      return true;
    default:
      return p.get_node().has_extended_type();
  }
}
inline std::optional<bool> calls_listened(const ossia::net::full_parameter_data& p)
{
  if(p.get_access() != ossia::access_mode::SET)
    return std::nullopt;
  return ossia::net::get_listen_calls(
      static_cast<const ossia::extended_attributes&>(p));
}
template <typename Parameter>
bool is_function(const Parameter& p)
{
  return calls_listened(p).has_value();
}

//! Called with each call of a client, before it is applied: its arguments as
//! the parameter would take them, clipped to its RANGE, then as the client
//! wrote them. false when it must not be applied now
using call_receiver = std::function<bool(
    ossia::net::parameter_base&, const ossia::value& v, const ossia::value& written,
    uintptr_t author)>;

//! Whether a value that a client wrote is to be applied: a call goes to the
//! receiver first
inline bool to_apply(
    const call_receiver* receiver, ossia::net::parameter_base& p, ossia::value& v,
    ossia::value& written, uintptr_t author)
{
  if(!receiver || !v.valid() || !is_function(p))
    return true;
  // As generic_parameter::set_value converts it
  for(auto* x : {&v, &written})
    if(x->get_type() != p.get_value_type())
      *x = ossia::convert(std::move(*x), p.value());
  return (*receiver)(p, v, written, author);
}

//! The calls that wait for the answer of a host that judges them. No timer:
//! a call whose time is over is refused when anything is asked here.
class judged_calls
{
public:
  using clock = std::chrono::steady_clock;
  //! What the judge gets. It lives as long as that call.
  struct call
  {
    uint64_t id{};
    std::string_view address;
    //! As the client wrote them, out of RANGE too, in the type of the function
    const ossia::value& arguments;
    //! Its author, as message_origin_identifier::identifier gives it: 0 for a
    //! sender that is no client of the server
    uintptr_t client{};
    clock::time_point arrived;
  };
  using judge = std::function<void(const call&)>;
  //! Which functions are judged; the calls of the others are accepted as they
  //! come. Without it, all of them.
  using filter = std::function<bool(const ossia::net::parameter_base&)>;

  static constexpr std::size_t max_waiting = 4096;
  static constexpr std::chrono::seconds time_to_answer{5};

  struct waiting_call
  {
    std::string address;
    ossia::value arguments;
    uintptr_t author{};
    clock::time_point received;
  };

  void set_judge(judge f, filter which = {})
  {
    auto shared = f ? std::make_shared<const judging>(judging{std::move(f), std::move(which)})
                    : nullptr;
    std::lock_guard lock{m_mutex};
    m_judge = std::move(shared);
  }

  //! false when the host judges nothing: the call is accepted as it is
  bool submit(
      const ossia::net::parameter_base& p, std::string_view address,
      const ossia::value& arguments, uintptr_t author)
  {
    const auto now = clock::now();
    std::shared_ptr<const judging> f;
    uint64_t id{};
    {
      std::lock_guard lock{m_mutex};
      f = m_judge;
    }
    // Without the lock, as below: this is code of the host
    if(!f || (f->which && !f->which(p)))
      return false;
    {
      std::lock_guard lock{m_mutex};
      expire();
      if(m_waiting.size() >= max_waiting)
      {
        m_refused++;
        return true;
      }
      id = ++m_last;
      m_waiting.emplace(
          id, waiting_call{std::string{address}, arguments, author, now});
    }
    // Without the lock: the host may answer from here
    f->answer({id, address, arguments, author, now});
    return true;
  }

  //! A call that still waits, taken out; none when it was answered already or
  //! too late
  std::optional<waiting_call> take(uint64_t id)
  {
    std::lock_guard lock{m_mutex};
    expire();
    auto it = m_waiting.find(id);
    if(it == m_waiting.end())
      return std::nullopt;
    auto call = std::move(it->second);
    m_waiting.erase(it);
    return call;
  }

  void count_refused()
  {
    std::lock_guard lock{m_mutex};
    m_refused++;
  }
  uint64_t refused()
  {
    std::lock_guard lock{m_mutex};
    expire();
    return m_refused;
  }

  //! That client left: another one may get the same identifier
  void forget_author(uintptr_t author)
  {
    std::lock_guard lock{m_mutex};
    for(auto& [id, call] : m_waiting)
      if(call.author == author)
        call.author = 0;
  }

private:
  void expire()
  {
    // In the order received
    const auto now = clock::now();
    while(!m_waiting.empty() && now - m_waiting.begin()->second.received >= time_to_answer)
    {
      m_waiting.erase(m_waiting.begin());
      m_refused++;
    }
  }

  struct judging
  {
    judge answer;
    filter which;
  };

  std::mutex m_mutex;
  std::shared_ptr<const judging> m_judge;
  std::map<uint64_t, waiting_call> m_waiting;
  uint64_t m_last{};
  uint64_t m_refused{};
};
}
