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

  //! The value as the client wrote it, in the type of the parameter, before
  //! its RANGE and CLIPMODE are applied: for a host that judges what clients
  //! write. The OSCQuery servers give it to echo_incoming_message; null from
  //! any other protocol. It lives as long as that call.
  const ossia::value* written{};
};

}
