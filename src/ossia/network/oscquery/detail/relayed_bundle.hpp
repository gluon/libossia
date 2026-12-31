#pragma once
#include <ossia/detail/logger.hpp>

#include <boost/endian/conversion.hpp>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

/**
 * \file relayed_bundle.hpp
 *
 * How an OSCQuery server relays to its other clients the bundle one of them
 * wrote, shared by the two servers (oscquery_server.cpp, oscquery_server_asio.cpp).
 *
 * The device gives its server the values one by one, as they are applied.
 * Those of one packet wait here, encoded, until the packet is done, and leave
 * then in one bundle for each client. No timer. What the server sends
 * meanwhile, from any thread, makes them leave first: a client never ends on
 * the older value.
 */
namespace ossia::oscquery::detail
{
constexpr std::size_t osc_bundle_header_size = 16; // "#bundle\0" and the time tag
// Over UDP a bundle stays under a usual Ethernet MTU
constexpr std::size_t osc_udp_bundle_limit = 1400;

//! The bundle that this thread is applying, null when it applies none
inline const void*& packet_under_way() noexcept
{
  thread_local const void* packet{};
  return packet;
}

//! The values of one bundle that wait to be relayed. Used with the clients locked.
class relayed_bundle
{
public:
  bool empty() const noexcept { return m_messages.empty(); }
  bool holds(const void* packet) const noexcept
  {
    return !m_messages.empty() && m_packet == packet;
  }

  void
  add(const void* packet, uintptr_t author, std::string_view address, std::string data,
      bool critical, bool call = false)
  {
    m_packet = packet;
    m_author = author;
    m_messages.push_back({std::string{address}, std::move(data), critical, call});
  }

  //! Each client, its author excepted, gets the values it listens to, in the
  //! order written. A value alone goes without a bundle; the bundles are of at
  //! most 1400 bytes, and a value too large for one goes alone.
  //! A call is never in the bundle
  //! of a value: the queue of a client too slow leaves out calls only.
  //! is_author(client, author), write_to(client, data, critical, calls)
  template <typename Clients, typename IsAuthor, typename WriteTo>
  void send(Clients& clients, IsAuthor is_author, WriteTo write_to)
  {
    // Out of here first: whatever happens, they are sent once
    const auto messages = std::move(m_messages);
    m_messages.clear();
    std::vector<const message*> listened;
    for(auto& client_p : clients)
    {
      auto& client = *client_p;
      if(m_author && is_author(client, m_author))
        continue;
      listened.clear();
      bool critical = false;
      for(auto& m : messages)
        if(client.listens_to(m.address))
        {
          listened.push_back(&m);
          critical |= m.critical;
        }
      try
      {
        write(listened, [&](std::string_view data, int calls) {
          write_to(client, data, critical, calls);
        });
      }
      catch(const std::exception& e)
      {
        // The others get theirs all the same
        ossia::logger().error("oscquery: a bundle not relayed: {}", e.what());
      }
    }
  }

private:
  struct message
  {
    std::string address;
    std::string data;
    bool critical{};
    bool call{};
  };

  template <typename Write>
  static void write(const std::vector<const message*>& messages, Write write)
  {
    std::size_t begin = 0;
    while(begin < messages.size())
    {
      std::size_t end = begin, size = osc_bundle_header_size;
      const bool call = messages[begin]->call;
      while(end < messages.size() && messages[end]->call == call
            && (end == begin || size + 4 + messages[end]->data.size() <= osc_udp_bundle_limit))
        size += 4 + messages[end++]->data.size();

      if(end - begin == 1)
      {
        write(messages[begin]->data, int(call));
      }
      else
      {
        // Due immediately: the time tag of the client is not relayed, the
        // values are applied already
        std::string bundle{"#bundle\0\0\0\0\0\0\0\0\1", osc_bundle_header_size};
        bundle.reserve(size);
        for(std::size_t i = begin; i < end; i++)
        {
          unsigned char length[4];
          boost::endian::store_big_s32(length, int32_t(messages[i]->data.size()));
          bundle.append(reinterpret_cast<const char*>(length), 4);
          bundle.append(messages[i]->data);
        }
        write(bundle, call ? int(end - begin) : 0);
      }
      begin = end;
    }
  }

  std::vector<message> m_messages;
  const void* m_packet{};
  uintptr_t m_author{};
};

//! While it lives, this thread applies a bundle that `server` received
template <typename Server>
class applied_bundle
{
public:
  explicit applied_bundle(Server& server)
      : m_server{server}
      , m_outer{packet_under_way()}
  {
    packet_under_way() = this;
  }
  ~applied_bundle()
  {
    packet_under_way() = m_outer;
    m_server.bundle_applied(this);
  }
  applied_bundle(const applied_bundle&) = delete;
  applied_bundle& operator=(const applied_bundle&) = delete;

private:
  Server& m_server;
  const void* m_outer{};
};
}
