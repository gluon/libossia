#pragma once
#include <ossia/detail/logger.hpp>

#include <oscpack/osc/OscReceivedElements.h>

#include <string_view>

namespace ossia::net
{
//! Calls f with the address of each message of an OSC packet, those of the
//! bundles it holds included, in order, until f returns false. True if f
//! accepted every address. Throws an exception of oscpack when the packet is
//! malformed: a caller that must check every address before applying any
//! refuses such a packet.
template <typename F>
bool osc_packet_addresses(const char* data, std::size_t sz, F&& f)
{
  struct walker
  {
    F& f;
    bool bundle(const oscpack::ReceivedBundle& b) const
    {
      for(auto i = b.ElementsBegin(); i != b.ElementsEnd(); ++i)
      {
        if(i->IsBundle() ? !bundle(oscpack::ReceivedBundle(*i))
                         : !f(std::string_view{oscpack::ReceivedMessage(*i).AddressPattern()}))
          return false;
      }
      return true;
    }
  };
  oscpack::ReceivedPacket p{data, sz};
  if(!p.IsBundle())
    return f(std::string_view{oscpack::ReceivedMessage(p).AddressPattern()});
  return walker{f}.bundle(oscpack::ReceivedBundle(p));
}

template <typename F>
struct osc_packet_processor
{
  F on_message;

  void operator()(const char* data, std::size_t sz) const noexcept
  try
  {
    oscpack::ReceivedPacket p{data, sz};
    if(!p.IsBundle())
      on_message(oscpack::ReceivedMessage(p));
    else
      on_bundle(oscpack::ReceivedBundle(p));
  }
  catch(std::exception& e)
  {
    ossia::logger().error("[osc_packet_processor] {}", e.what());
  }
  catch(...)
  {
    ossia::logger().error("[osc_packet_processor]");
  }

private:
  void on_bundle(const oscpack::ReceivedBundle& b) const
  {
    using namespace oscpack;
    for(auto i = b.ElementsBegin(); i != b.ElementsEnd(); ++i)
    {
      if(!i->IsBundle())
        on_message(oscpack::ReceivedMessage(*i));
      else
        on_bundle(oscpack::ReceivedBundle(*i));
    }
  }
};
}
