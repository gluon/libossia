#pragma once
#include <cstdint>

namespace ossia
{
class value;
}
namespace ossia::net
{
class protocol_base;

struct message_origin_identifier
{
  ossia::net::protocol_base& protocol;
  uintptr_t identifier{};

  //! The value as the client wrote it, before it is converted to the type of
  //! the parameter and its RANGE and CLIPMODE are applied: for a host that
  //! judges what clients write. An impulse for a message without argument, a
  //! list for one with several; a vector when it is one of the parameter. A
  //! number of JSON is in the type of a parameter that is a number. The OSCQuery servers give it to echo_incoming_message; null from
  //! any other protocol. It lives as long as that call.
  const ossia::value* written{};
};

}
