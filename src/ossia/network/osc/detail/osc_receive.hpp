#pragma once
#include <ossia/detail/fmt.hpp>
#include <ossia/detail/logger.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/listening.hpp>
#include <ossia/network/base/message_origin_identifier.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/common/network_logger.hpp>
#include <ossia/network/osc/detail/osc.hpp>
#include <ossia/network/oscquery/detail/function_calls.hpp>

#include <oscpack/osc/OscPrintReceivedElements.h>
#include <oscpack/osc/OscReceivedElements.h>

#if defined(OSSIA_HAS_FMT)
namespace fmt
{
template <>
struct formatter<oscpack::ReceivedMessage>
{
  template <typename ParseContext>
  constexpr auto parse(ParseContext& ctx)
  {
    return ctx.begin();
  }

  template <typename FormatContext>
  auto format(const oscpack::ReceivedMessage& m, FormatContext& ctx) const
  {
    auto out = ctx.out();
    out = fmt::format_to(out, "{}", m.AddressPattern());
    if(m.ArgumentCount() > 0)
    {
      out = fmt::format_to(out, ": ");
      auto buf = fmt::basic_memory_buffer<char>();
      for(auto it = m.ArgumentsBegin(); it != m.ArgumentsEnd(); ++it)
      {
        using namespace detail;
        buf.clear();

        formatbuf<std::basic_streambuf<char>> format_buf{buf};
        std::basic_ostream<char> output{&format_buf};
        output << *it;

        out = fmt::format_to(out, "{} ", std::string_view{buf.data(), buf.size()});
      }
    }
    return ctx.out();
  }
};
}
#endif

namespace ossia::net
{

struct osc_message_applier
{
  message_origin_identifier id;
  const oscpack::ReceivedMessage& m;
  void on_listened_value(
      ossia::net::parameter_base& the_addr, ossia::net::device_base& dev,
      network_logger& logger)
  {
    if(auto v = net::get_filtered_value(the_addr, m); v.valid())
    {
      dev.apply_incoming_message(id, the_addr, std::move(v));
    }

    if(logger.inbound_listened_logger)
      logger.inbound_listened_logger->info("[input] {}", m);
  }

  void on_value(ossia::net::parameter_base& the_addr, ossia::net::device_base& dev)
  {
    if(auto v = net::get_filtered_value(the_addr, m); v.valid())
    {
      dev.apply_incoming_message(id, the_addr, std::move(v));
    }
  }

  void on_value_quiet(ossia::net::parameter_base& the_addr, ossia::net::device_base& dev)
  {
    if(auto v = net::get_filtered_value(the_addr, m); v.valid())
    {
      dev.apply_incoming_message_quiet(id, the_addr, std::move(v));
    }
  }

  void on_unhandled(ossia::net::device_base& dev)
  {
    dev.on_unhandled_message(
        m.AddressPattern(),
        net::osc_utilities::create_any(
            m.ArgumentsBegin(), m.ArgumentsEnd(), m.ArgumentCount()));
  }

  void log(network_logger& logger)
  {
    if(logger.inbound_logger)
      logger.inbound_logger->info("[input] {}", m);
  }
};

//! For what a client writes to an OSCQuery server: with apply_access, a
//! message to a read-only parameter is ignored; a call goes to `calls` first
struct osc_client_message_applier : osc_message_applier
{
  bool apply_access{};
  const ossia::oscquery::detail::call_receiver* calls{};

  bool writable(const ossia::net::parameter_base& the_addr) const noexcept
  {
    return !apply_access || the_addr.get_access() != ossia::access_mode::GET;
  }

  void on_listened_value(
      ossia::net::parameter_base& the_addr, ossia::net::device_base& dev,
      network_logger& logger)
  {
    on_value(the_addr, dev);

    if(logger.inbound_listened_logger && writable(the_addr))
      logger.inbound_listened_logger->info("[input] {}", m);
  }

  void on_value(ossia::net::parameter_base& the_addr, ossia::net::device_base& dev)
  {
    ossia::value written;
    if(auto v = received(the_addr, written); v.valid())
      dev.apply_incoming_message(
          {id.protocol, id.identifier, &written}, the_addr, std::move(v));
  }

  void on_value_quiet(ossia::net::parameter_base& the_addr, ossia::net::device_base& dev)
  {
    ossia::value written;
    if(auto v = received(the_addr, written); v.valid())
      dev.apply_incoming_message_quiet(
          {id.protocol, id.identifier, &written}, the_addr, std::move(v));
  }

private:
  // Not valid when there is nothing to apply
  ossia::value received(ossia::net::parameter_base& the_addr, ossia::value& written) const
  {
    if(!writable(the_addr))
      return {};
    written = net::to_value(
        the_addr.value(), m.ArgumentsBegin(), m.ArgumentsEnd(), m.ArgumentCount());
    auto v = bound_value(the_addr.get_domain(), written, the_addr.get_bounding());
    if(!ossia::oscquery::detail::to_apply(calls, the_addr, v, written, id.identifier))
      return {};
    // The type of the parameter is most often the one of the client
    if(!same_type(written))
      written = net::osc_utilities::create_any(
          m.ArgumentsBegin(), m.ArgumentsEnd(), m.ArgumentCount());
    return v;
  }

  bool same_type(const ossia::value& v) const
  {
    const std::string_view tags
        = m.ArgumentCount() ? std::string_view{m.TypeTags(), m.ArgumentCount()} : std::string_view{};
    const auto floats = [&](std::size_t n) {
      return tags.size() == n && tags.find_first_not_of('f') == std::string_view::npos;
    };
    switch(v.get_type())
    {
      case ossia::val_type::FLOAT:
        return floats(1);
      case ossia::val_type::VEC2F:
        return floats(2);
      case ossia::val_type::VEC3F:
        return floats(3);
      case ossia::val_type::VEC4F:
        return floats(4);
      case ossia::val_type::INT:
        return tags == "i";
      case ossia::val_type::BOOL:
        return tags == "T" || tags == "F";
      case ossia::val_type::STRING:
        return tags == "s";
      case ossia::val_type::LIST:
        return true;
      default:
        return false;
    }
  }
};

template <bool SilentUpdate, typename F>
void on_input_message(
    std::string_view addr_txt, F&& f, const ossia::net::listened_parameters& listening,
    ossia::net::device_base& dev, network_logger& logger)
{
  // Another thread may remove the node while the message is applied to it
  tree_reading reading{dev};
  auto addr = listening.find(addr_txt);

  if(addr && *addr)
  {
    f.on_listened_value(**addr, dev, logger);
  }
  else
  {
    // We still want to save the value even if it is not listened to.
    if(auto n = find_node(dev.get_root_node(), addr_txt))
    {
      if(auto base_addr = n->get_parameter())
      {
        if constexpr(!SilentUpdate)
          f.on_value(*base_addr, dev);
        else
          f.on_value_quiet(*base_addr, dev);
      }
    }
    else
    {
      // Try to handle pattern matching
      auto nodes = find_nodes(dev.get_root_node(), addr_txt);
      for(auto n : nodes)
      {
        if(auto addr = n->get_parameter())
        {
          if(!SilentUpdate || listening.find(n->osc_address()))
            f.on_value(*addr, dev);
          else
            f.on_value_quiet(*addr, dev);
        }
      }

      if(nodes.empty())
        f.on_unhandled(dev);
    }
  }

  f.log(logger);
}

}
