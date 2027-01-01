// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// Replays the frames of spec/frames against the OSCQuery servers and the
// OSCQuery client of this repository. spec/frames/README.md describes a
// frame: a JSON file that says what goes on the wire and what must come back.
//
// - `server` frames run against the two servers: "asio"
//   (ossia::oscquery_asio::oscquery_server_protocol under a multiplex, the
//   server of ossia-max and of the Unity package) and "classic"
//   (ossia::oscquery::oscquery_server_protocol, the server of the C API).
//   Both with the echo of the device on, as ossia-max sets it.
// - `client` frames run against "mirror", ossia::oscquery::oscquery_mirror_protocol.
//   replay_client takes another client adapter too: that of PRISM Automation,
//   in tests/spec-adapters/prism-automation, built apart.
//
// The other side of the wire is played here on POSIX sockets, with a JSON
// and an OSC reader of its own: what judges an implementation is not that
// implementation. Each frame runs in a child process, so that a crash or a
// hang is the result of one frame and the others still run.
//
// tests/Network/SpecFramesKnown.json lists the frames each target is known
// to fail, with the reason. The test fails when a result differs from that
// list, in either direction. A reason that starts with "Intermittent:" marks
// a frame that a race makes fail on some runs only: its result is recorded
// and not judged.
//
// Environment:
//   OSSIA_SPEC_ROOT     the root of the repository (default: the working directory)
//   OSSIA_SPEC_ONLY     replay only the frames whose "role/id" contains this text
//   OSSIA_SPEC_RESULTS  a file where one line per result is appended, tab
//                       separated: target, role/id, kind, result, detail
//   OSSIA_SPEC_BUNDLE   "parameters": the values of a tick (host set_many) are
//                       sent with push_bundle(const std::vector<const
//                       parameter_base*>&) on the protocol of the device,
//                       where they are sent by default as ossia-max sends
//                       them, with push_bundle(std::span<bundle_element>).
//                       The results are then recorded and not compared with
//                       the list, which is that of the default.
//
// macOS, Linux and Windows, where a frame runs in this program started again
// and not in a fork. Loopback only.
#include "ReproCommon.hpp"

#include <ossia/detail/json.hpp>
#include <ossia/network/base/bundle.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <boost/beast/websocket/detail/hybi13.hpp>

#include <rapidjson/stringbuffer.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>

#include "include_catch.hpp"

namespace spec
{
using namespace std::chrono_literals;
using json = rapidjson::Value;
using steady = std::chrono::steady_clock;

struct step_failed : std::runtime_error
{
  using std::runtime_error::runtime_error;
};

template <typename F>
bool wait_for(F&& condition, int ms)
{
  const auto end = steady::now() + std::chrono::milliseconds(ms);
  for(;;)
  {
    if(condition())
      return true;
    if(steady::now() >= end)
      return false;
    std::this_thread::sleep_for(5ms);
  }
}

inline void sleep_ms(int ms)
{
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// ------------------------------------------------------------------ JSON

inline std::string dump(const json& v)
{
  rapidjson::StringBuffer buf;
  rapidjson::Writer<rapidjson::StringBuffer> w{buf};
  v.Accept(w);
  return {buf.GetString(), buf.GetSize()};
}

inline std::string json_string(const std::string& s)
{
  rapidjson::StringBuffer buf;
  rapidjson::Writer<rapidjson::StringBuffer> w{buf};
  w.String(s.data(), (rapidjson::SizeType)s.size());
  return {buf.GetString(), buf.GetSize()};
}

inline std::string str(const json& v, const char* key, const std::string& fallback = {})
{
  auto it = v.FindMember(key);
  return it != v.MemberEnd() && it->value.IsString() ? std::string(it->value.GetString()) : fallback;
}

inline int num(const json& v, const char* key, int fallback)
{
  auto it = v.FindMember(key);
  return it != v.MemberEnd() && it->value.IsNumber() ? int(it->value.GetDouble()) : fallback;
}

inline bool flag(const json& v, const char* key, bool fallback)
{
  auto it = v.FindMember(key);
  return it != v.MemberEnd() && it->value.IsBool() ? it->value.GetBool() : fallback;
}

inline bool same_number(double a, double b)
{
  if(a != a || b != b)
    return false;
  return std::abs(a - b) <= 1e-6 * std::max({1.0, std::abs(a), std::abs(b)});
}

// Whether a received JSON value contains an expected one (spec/frames/README.md).
inline bool contains(const json& got, const json& want)
{
  if(want.IsObject())
  {
    if(!got.IsObject())
      return false;
    for(auto& m : want.GetObject())
    {
      auto it = got.FindMember(m.name);
      if(it == got.MemberEnd() || !contains(it->value, m.value))
        return false;
    }
    return true;
  }
  if(want.IsArray())
  {
    if(!got.IsArray())
      return false;
    for(auto& w : want.GetArray())
    {
      bool any = false;
      for(auto& g : got.GetArray())
        if(contains(g, w))
        {
          any = true;
          break;
        }
      if(!any)
        return false;
    }
    return true;
  }
  if(want.IsBool() || got.IsBool())
    return want.IsBool() && got.IsBool() && want.GetBool() == got.GetBool();
  if(want.IsNumber() && got.IsNumber())
    return same_number(got.GetDouble(), want.GetDouble());
  if(want.IsString() && got.IsString())
    return std::string(want.GetString()) == got.GetString();
  return want.IsNull() && got.IsNull();
}

inline bool equal(const json& got, const json& want)
{
  if(want.IsObject())
  {
    if(!got.IsObject() || got.MemberCount() != want.MemberCount())
      return false;
    for(auto& m : want.GetObject())
    {
      auto it = got.FindMember(m.name);
      if(it == got.MemberEnd() || !equal(it->value, m.value))
        return false;
    }
    return true;
  }
  if(want.IsArray())
  {
    if(!got.IsArray() || got.Size() != want.Size())
      return false;
    for(rapidjson::SizeType i = 0; i < want.Size(); i++)
      if(!equal(got[i], want[i]))
        return false;
    return true;
  }
  return contains(got, want);
}

// "${name}" as a whole JSON string becomes the integer it names.
inline std::string substitute(std::string text, const std::map<std::string, long>& names)
{
  for(auto& [name, value] : names)
  {
    const std::string token = "\"${" + name + "}\"";
    for(auto at = text.find(token); at != std::string::npos; at = text.find(token, at))
      text.replace(at, token.size(), std::to_string(value));
  }
  if(auto at = text.find("\"${"); at != std::string::npos)
    throw step_failed(text.substr(at + 1, text.find('}', at) - at) + " is not known at this step");
  return text;
}

// ------------------------------------------------------------------ values

// One value of a parameter: a number, a boolean or a string.
struct atom
{
  char kind{'0'}; // 'n' number, 'b' boolean, 's' string, '0' nothing
  double number{};
  std::string text;
  bool integer{}; // an argument whose type tag is i, set by typed()
};
using values = std::vector<atom>;

inline bool same(const values& a, const values& b)
{
  if(a.size() != b.size())
    return false;
  for(std::size_t i = 0; i < a.size(); i++)
  {
    if(a[i].kind != b[i].kind)
      return false;
    if(a[i].kind == 'n' && !same_number(a[i].number, b[i].number))
      return false;
    if(a[i].kind == 'b' && (a[i].number != 0) != (b[i].number != 0))
      return false;
    if(a[i].kind == 's' && a[i].text != b[i].text)
      return false;
  }
  return true;
}

inline std::string show(const values& v)
{
  std::string out = "[";
  for(std::size_t i = 0; i < v.size(); i++)
  {
    if(i)
      out += ", ";
    char buf[32];
    switch(v[i].kind)
    {
      case 'n':
        std::snprintf(buf, sizeof(buf), "%.9g", v[i].number);
        out += buf;
        break;
      case 'b':
        out += v[i].number != 0 ? "true" : "false";
        break;
      case 's':
        out += json_string(v[i].text.size() > 40 ? v[i].text.substr(0, 40) + "..." : v[i].text);
        break;
      default:
        out += "null";
    }
  }
  return out + "]";
}

inline std::string show(const std::optional<values>& v)
{
  return v ? show(*v) : std::string("nothing");
}

inline values from_json(const json& array)
{
  values out;
  if(!array.IsArray())
    return out;
  for(auto& v : array.GetArray())
  {
    if(v.IsBool())
      out.push_back({'b', v.GetBool() ? 1. : 0., {}});
    else if(v.IsNumber())
      out.push_back({'n', v.GetDouble(), {}});
    else if(v.IsString())
      out.push_back({'s', 0., v.GetString()});
    else
      out.push_back({});
  }
  return out;
}

// The arguments of a function take the types of its TYPE: JSON does not tell 1 from 1.0
inline values typed(values v, const std::string& type)
{
  for(std::size_t i = 0; i < v.size() && i < type.size(); i++)
    v[i].integer = v[i].kind == 'n' && type[i] == 'i';
  return v;
}

inline std::string to_json(const values& v)
{
  std::string out = "[";
  for(std::size_t i = 0; i < v.size(); i++)
  {
    if(i)
      out += ",";
    char buf[32];
    switch(v[i].kind)
    {
      case 'n':
        std::snprintf(buf, sizeof(buf), "%.9g", v[i].number);
        out += buf;
        break;
      case 'b':
        out += v[i].number != 0 ? "true" : "false";
        break;
      case 's':
        out += json_string(v[i].text);
        break;
      default:
        out += "null";
    }
  }
  return out + "]";
}

// ------------------------------------------------------------------ OSC

inline std::string unhex(const std::string& text)
{
  std::string out;
  int high = -1;
  for(char c : text)
  {
    int d = c >= '0' && c <= '9'   ? c - '0'
            : c >= 'a' && c <= 'f' ? c - 'a' + 10
            : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                   : -1;
    if(d < 0)
      continue;
    if(high < 0)
      high = d;
    else
    {
      out.push_back(char(high * 16 + d));
      high = -1;
    }
  }
  return out;
}

struct osc_message
{
  std::string address, tags, args;
  bool bundle{};
  int packet{};
  std::string via;
  bool is(const osc_message& o) const { return address == o.address && tags == o.tags && args == o.args; }
};

inline bool osc_string(const std::string& data, std::size_t& pos, std::string& out)
{
  auto end = data.find('\0', pos);
  if(end == std::string::npos)
    return false;
  out = data.substr(pos, end - pos);
  pos = (end + 4) & ~std::size_t(3);
  return true;
}

inline uint32_t be32(const std::string& data, std::size_t pos)
{
  return (uint32_t((unsigned char)data[pos]) << 24) | (uint32_t((unsigned char)data[pos + 1]) << 16)
         | (uint32_t((unsigned char)data[pos + 2]) << 8) | uint32_t((unsigned char)data[pos + 3]);
}

// The messages of a packet; a packet that cannot be read gives none.
inline void osc_split(const std::string& packet, std::vector<osc_message>& out, bool bundled = false, int depth = 0)
{
  if(packet.size() >= 16 && packet.compare(0, 8, std::string("#bundle\0", 8)) == 0)
  {
    std::size_t pos = 16;
    while(pos + 4 <= packet.size() && depth < 16)
    {
      const int32_t size = int32_t(be32(packet, pos));
      pos += 4;
      if(size <= 0 || pos + std::size_t(size) > packet.size())
        break;
      osc_split(packet.substr(pos, std::size_t(size)), out, true, depth + 1);
      pos += std::size_t(size);
    }
    return;
  }
  osc_message m;
  std::size_t pos = 0;
  if(!osc_string(packet, pos, m.address))
    return;
  if(pos < packet.size() && packet[pos] == ',')
  {
    std::string tags;
    if(!osc_string(packet, pos, tags))
      return;
    m.tags = tags.substr(1);
  }
  m.args = pos <= packet.size() ? packet.substr(pos) : std::string{};
  m.bundle = bundled;
  out.push_back(std::move(m));
}

inline std::optional<values> osc_values(const std::string& tags, const std::string& args)
{
  values out;
  std::size_t pos = 0;
  for(char tag : tags)
  {
    if(tag == 'f' || tag == 'i')
    {
      if(pos + 4 > args.size())
        return std::nullopt;
      const uint32_t bits = be32(args, pos);
      pos += 4;
      if(tag == 'f')
      {
        float f;
        std::memcpy(&f, &bits, 4);
        out.push_back({'n', double(f), {}});
      }
      else
        out.push_back({'n', double(int32_t(bits)), {}});
    }
    else if(tag == 'T' || tag == 'F')
      out.push_back({'b', tag == 'T' ? 1. : 0., {}});
    else if(tag == 's')
    {
      std::string s;
      if(!osc_string(args, pos, s))
        return std::nullopt;
      out.push_back({'s', 0., s});
    }
    else if(tag == 'N' || tag == 'I')
      continue;
    else
      return std::nullopt;
  }
  return out;
}

inline std::string show(const osc_message& m)
{
  auto v = osc_values(m.tags, m.args);
  return m.address + " ," + m.tags + " " + (v ? show(*v) : std::string("(unread)"));
}

inline osc_message first_message(const std::string& hex)
{
  std::vector<osc_message> all;
  osc_split(unhex(hex), all);
  if(all.empty())
    throw step_failed("the frame's own packet cannot be read: " + hex);
  return all.front();
}

// OSC messages in order of arrival, read once by the expectations.
class inbox
{
public:
  void packet(const std::string& data, const std::string& via)
  {
    std::vector<osc_message> all;
    osc_split(data, all);
    std::lock_guard lock{m_mutex};
    const int index = m_packets++;
    for(auto& m : all)
    {
      m.packet = index;
      m.via = via;
      if(auto v = osc_values(m.tags, m.args))
        m_holds[m.address] = *v;
      m_entries.push_back(std::move(m));
    }
  }
  void sent(const std::string& data)
  {
    std::vector<osc_message> all;
    osc_split(data, all);
    std::lock_guard lock{m_mutex};
    for(auto& m : all)
      if(auto v = osc_values(m.tags, m.args))
        m_holds[m.address] = *v;
  }
  std::vector<osc_message> unread()
  {
    std::lock_guard lock{m_mutex};
    return {m_entries.begin() + m_cursor, m_entries.end()};
  }
  void drain()
  {
    std::lock_guard lock{m_mutex};
    m_cursor = (long)m_entries.size();
  }
  std::optional<values> holds(const std::string& address)
  {
    std::lock_guard lock{m_mutex};
    auto it = m_holds.find(address);
    return it == m_holds.end() ? std::nullopt : std::optional<values>(it->second);
  }
  std::string unread_shown()
  {
    std::string out;
    for(auto& m : unread())
      out += (out.empty() ? "" : "; ") + show(m) + " (" + m.via + (m.bundle ? ", bundle" : "") + ")";
    return out.empty() ? "nothing" : out;
  }

  // A message equal to the packet `hex`, or any message for `address` when hex is empty.
  void expect(const std::string& hex, const std::string& address, int within_ms, const std::string& via = "any")
  {
    const bool exact = !hex.empty();
    osc_message want;
    if(exact)
      want = first_message(hex);
    else
      want.address = address;
    const bool ok = wait_for(
        [&] {
          std::lock_guard lock{m_mutex};
          for(long i = m_cursor; i < (long)m_entries.size(); i++)
          {
            auto& e = m_entries[i];
            if((exact ? e.is(want) : e.address == want.address) && (via == "any" || via == e.via))
            {
              m_cursor = i + 1;
              return true;
            }
          }
          return false;
        },
        within_ms);
    if(!ok)
      throw step_failed(
          "expected " + (exact ? show(want) : "a message for " + address) + (via == "any" ? "" : " over " + via)
          + ", received: " + unread_shown());
  }
  void expect_none(const std::string& address, int for_ms)
  {
    sleep_ms(for_ms);
    std::string got;
    for(auto& m : unread())
      if(m.address == address)
        got += (got.empty() ? "" : "; ") + show(m);
    drain();
    if(!got.empty())
      throw step_failed("expected nothing for " + address + ", received: " + got);
  }
  void expect_last(const std::string& hex, int for_ms)
  {
    const auto want = first_message(hex);
    sleep_ms(for_ms);
    std::vector<osc_message> got;
    for(auto& m : unread())
      if(m.address == want.address)
        got.push_back(m);
    drain();
    if(got.empty())
      throw step_failed("expected " + show(want) + " as the last message, received nothing for " + want.address);
    if(!got.back().is(want))
    {
      std::string all;
      for(auto& m : got)
        all += (all.empty() ? "" : "; ") + show(m);
      throw step_failed("expected " + show(want) + " as the last message, received: " + all);
    }
  }
  void expect_bundle(const std::set<std::string>& addresses, int within_ms)
  {
    const bool ok = wait_for(
        [&] {
          std::lock_guard lock{m_mutex};
          std::map<int, std::set<std::string>> seen;
          std::map<int, long> last;
          for(long i = m_cursor; i < (long)m_entries.size(); i++)
            if(m_entries[i].bundle)
            {
              seen[m_entries[i].packet].insert(m_entries[i].address);
              last[m_entries[i].packet] = i;
            }
          for(auto& [packet, in_it] : seen)
            if(std::includes(in_it.begin(), in_it.end(), addresses.begin(), addresses.end()))
            {
              m_cursor = last[packet] + 1;
              return true;
            }
          return false;
        },
        within_ms);
    if(!ok)
      throw step_failed("expected one bundle holding " + std::to_string(addresses.size())
                        + " addresses, received: " + unread_shown());
  }
  void expect_all(const std::set<std::string>& addresses, int within_ms)
  {
    auto missing = [&] {
      std::set<std::string> seen;
      for(auto& m : unread())
        seen.insert(m.address);
      std::vector<std::string> out;
      for(auto& a : addresses)
        if(!seen.count(a))
          out.push_back(a);
      return out;
    };
    const bool ok = wait_for([&] { return missing().empty(); }, within_ms);
    const auto left = missing();
    drain();
    if(!ok)
      throw step_failed("expected a message for each of " + std::to_string(addresses.size()) + " addresses, "
                        + std::to_string(left.size()) + " never came, first: " + left.front());
  }

private:
  std::mutex m_mutex;
  std::vector<osc_message> m_entries;
  long m_cursor{};
  int m_packets{};
  std::map<std::string, values> m_holds;
};

// WebSocket text frames received; an expectation consumes the one it matches.
class text_log
{
public:
  struct entry
  {
    std::string text;
    bool consumed{};
  };
  void add(const std::string& text)
  {
    std::lock_guard lock{m_mutex};
    m_entries.push_back({text, false});
  }
  void expect(const json& want, int within_ms)
  {
    if(!wait_for([&] { return match(want, true); }, within_ms))
      throw step_failed("expected a text frame containing " + dump(want) + ", received: " + unconsumed());
  }
  void expect_none(const json& want, int for_ms)
  {
    sleep_ms(for_ms);
    if(match(want, false))
      throw step_failed("expected no text frame containing " + dump(want) + ", received one");
  }
  void drain()
  {
    std::lock_guard lock{m_mutex};
    for(auto& e : m_entries)
      e.consumed = true;
  }
  // The first frame not consumed for which `test` holds is consumed.
  template <typename F>
  bool take_if(F&& test)
  {
    std::lock_guard lock{m_mutex};
    for(auto& e : m_entries)
      if(!e.consumed && test(e.text))
      {
        e.consumed = true;
        return true;
      }
    return false;
  }

private:
  bool match(const json& want, bool consume)
  {
    std::lock_guard lock{m_mutex};
    for(auto& e : m_entries)
    {
      if(e.consumed)
        continue;
      rapidjson::Document doc;
      doc.Parse(e.text.data(), e.text.size());
      if(!doc.HasParseError() && contains(doc, want))
      {
        e.consumed = consume;
        return true;
      }
    }
    return false;
  }
  std::string unconsumed()
  {
    std::lock_guard lock{m_mutex};
    std::string out;
    for(auto& e : m_entries)
      if(!e.consumed)
        out += (out.empty() ? "" : "; ") + e.text.substr(0, 200);
    return out.empty() ? "nothing" : out;
  }
  std::mutex m_mutex;
  std::vector<entry> m_entries;
};

// ------------------------------------------------------------------ sockets

using test_sockets::close_socket;

// Whether a socket has something to read, or to accept, within 50 ms
inline bool readable(int fd)
{
#if defined(_WIN32)
  WSAPOLLFD p{test_sockets::native(fd), POLLIN, 0};
  return ::WSAPoll(&p, 1, 50) > 0;
#else
  pollfd p{fd, POLLIN, 0};
  return ::poll(&p, 1, 50) > 0;
#endif
}

// Bytes from a socket, waiting 50 ms at most: >0 read, 0 closed, -1 nothing yet.
inline int read_some(int fd, std::string& buffer)
{
  if(!readable(fd))
    return -1;
  char buf[65536];
  auto n = ::recv(fd, buf, sizeof(buf), 0);
  if(n <= 0)
    return 0;
  buffer.append(buf, std::size_t(n));
  return int(n);
}

struct http_result
{
  int status{-1}; // -1: no connection, -2: no answer in time
  std::string body;
};

inline std::string dechunk(const std::string& body)
{
  std::string out;
  std::size_t pos = 0;
  for(;;)
  {
    auto end = body.find("\r\n", pos);
    if(end == std::string::npos)
      return out;
    const auto size = std::strtoul(body.substr(pos, end - pos).c_str(), nullptr, 16);
    if(size == 0)
      return out;
    out += body.substr(end + 2, size);
    pos = end + 2 + size + 2;
  }
}

// GET on a new connection, "Connection: close".
inline http_result http_fetch(uint16_t port, const std::string& target, int timeout_ms = 3000)
{
  http_result r;
  int fd = repro::connect_loopback(port, timeout_ms);
  if(fd < 0)
    return r;
  repro::send_all(fd, "GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port)
                          + "\r\nConnection: close\r\n\r\n");
  std::string raw, head;
  std::size_t expected = std::string::npos;
  bool chunked = false;
  const auto end = steady::now() + std::chrono::milliseconds(timeout_ms);
  while(steady::now() < end)
  {
    const int n = read_some(fd, raw);
    if(n == 0)
      break;
    if(n < 0)
      continue;
    auto head_end = raw.find("\r\n\r\n");
    if(head_end != std::string::npos && head.empty())
    {
      head = raw.substr(0, head_end);
      for(auto& c : head)
        c = (char)std::tolower(c);
      const int status = std::atoi(raw.c_str() + 9);
      if(head.find("transfer-encoding: chunked") != std::string::npos)
        chunked = true;
      else if(auto cl = head.find("content-length:"); cl != std::string::npos)
        expected = head_end + 4 + std::stoul(head.substr(cl + 15));
      else if(status == 204 || status == 304)
        expected = head_end + 4;
    }
    if(expected != std::string::npos && raw.size() >= expected)
      break;
    if(chunked && raw.size() >= 5 && raw.compare(raw.size() - 5, 5, "0\r\n\r\n") == 0)
      break;
  }
  close_socket(fd);
  if(raw.size() < 12)
  {
    r.status = -2;
    return r;
  }
  r.status = std::atoi(raw.c_str() + 9);
  if(auto head_end = raw.find("\r\n\r\n"); head_end != std::string::npos)
    r.body = chunked ? dechunk(raw.substr(head_end + 4)) : raw.substr(head_end + 4);
  return r;
}

// One end of a WebSocket on a connected socket, after the handshake.
class ws_end
{
public:
  using handler = std::function<void(const std::string&)>;
  ws_end(int fd, bool client, std::string leftover, handler on_text, handler on_binary)
      : m_fd{fd}
      , m_client{client}
      , m_buffer{std::move(leftover)}
      , m_text{std::move(on_text)}
      , m_binary{std::move(on_binary)}
  {
  }
  ~ws_end() { close(); }
  void start()
  {
    m_thread = std::thread([this] { run(); });
  }
  void send_text(const std::string& s) { frame(0x1, s); }
  void send_binary(const std::string& s) { frame(0x2, s); }
  // Before start(): whether a ping is answered, and who is told of a ping
  // received and of the other end closing.
  void answer_pings(bool on) { m_pong = on; }
  void on_ping(std::function<void()> f) { m_ping = std::move(f); }
  void on_closed(std::function<void()> f) { m_end = std::move(f); }
  void close()
  {
    if(m_fd < 0)
      return;
    if(!m_closed)
      frame(0x8, {});
    m_stop = true;
    if(m_thread.joinable())
      m_thread.join();
    close_socket(m_fd);
    m_fd = -1;
  }

private:
  void frame(int opcode, const std::string& payload)
  {
    std::string f;
    f.push_back(char(0x80 | opcode));
    const std::size_t n = payload.size();
    const int mask_bit = m_client ? 0x80 : 0;
    if(n < 126)
      f.push_back(char(mask_bit | n));
    else if(n < 65536)
    {
      f.push_back(char(mask_bit | 126));
      f.push_back(char(n >> 8));
      f.push_back(char(n & 0xff));
    }
    else
    {
      f.push_back(char(mask_bit | 127));
      for(int i = 7; i >= 0; i--)
        f.push_back(char((uint64_t(n) >> (8 * i)) & 0xff));
    }
    if(m_client)
    {
      const unsigned char mask[4] = {0x12, 0x34, 0x56, 0x78};
      f.append((const char*)mask, 4);
      for(std::size_t i = 0; i < n; i++)
        f.push_back(char(payload[i] ^ mask[i % 4]));
    }
    else
      f += payload;
    std::lock_guard lock{m_send};
    if(m_fd >= 0)
      repro::send_all(m_fd, f);
  }
  void run()
  {
    parse();
    while(!m_stop && !m_closed)
    {
      const int n = read_some(m_fd, m_buffer);
      if(n == 0)
        m_closed = true;
      else if(n > 0)
        parse();
    }
    // The other end closed: by a close frame or by closing the socket
    if(m_closed && m_end)
      m_end();
  }
  void parse()
  {
    for(;;)
    {
      if(m_buffer.size() < 2)
        return;
      const auto b0 = (unsigned char)m_buffer[0], b1 = (unsigned char)m_buffer[1];
      std::size_t len = b1 & 0x7f, head = 2;
      if(len == 126)
      {
        if(m_buffer.size() < 4)
          return;
        len = (std::size_t((unsigned char)m_buffer[2]) << 8) | (unsigned char)m_buffer[3];
        head = 4;
      }
      else if(len == 127)
      {
        if(m_buffer.size() < 10)
          return;
        len = 0;
        for(int i = 0; i < 8; i++)
          len = (len << 8) | (unsigned char)m_buffer[2 + i];
        head = 10;
      }
      const bool masked = b1 & 0x80;
      if(masked)
        head += 4;
      if(m_buffer.size() < head + len)
        return;
      std::string payload = m_buffer.substr(head, len);
      if(masked)
        for(std::size_t i = 0; i < len; i++)
          payload[i] ^= m_buffer[head - 4 + i % 4];
      m_buffer.erase(0, head + len);
      const int op = b0 & 0x0f;
      const bool fin = b0 & 0x80;
      if(op == 0x8)
      {
        m_closed = true;
        return;
      }
      if(op == 0x9)
      {
        if(m_ping)
          m_ping();
        if(m_pong)
          frame(0xA, payload);
        continue;
      }
      if(op == 0x1 || op == 0x2)
      {
        m_pending = std::move(payload);
        m_pending_text = op == 0x1;
        m_fragmented = !fin;
      }
      else if(op == 0x0 && m_fragmented)
      {
        m_pending += payload;
        m_fragmented = !fin;
      }
      else
        continue;
      if(!m_fragmented)
      {
        (m_pending_text ? m_text : m_binary)(m_pending);
        m_pending.clear();
      }
    }
  }

  int m_fd{-1};
  bool m_client{};
  std::atomic_bool m_closed{false}, m_stop{false};
  std::string m_buffer, m_pending;
  bool m_pending_text{}, m_fragmented{};
  bool m_pong{true};
  handler m_text, m_binary;
  std::function<void()> m_ping, m_end;
  std::mutex m_send;
  std::thread m_thread;
};

inline std::shared_ptr<ws_end> ws_connect(uint16_t port, ws_end::handler on_text, ws_end::handler on_binary)
{
  int fd = repro::connect_loopback(port, 3000);
  if(fd < 0)
    return {};
  repro::send_all(
      fd, "GET / HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port)
              + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
  std::string raw;
  const auto end = steady::now() + 3s;
  while(raw.find("\r\n\r\n") == std::string::npos)
    if(read_some(fd, raw) == 0 || steady::now() > end)
    {
      close_socket(fd);
      return {};
    }
  if(raw.compare(0, 12, "HTTP/1.1 101") != 0)
  {
    close_socket(fd);
    return {};
  }
  auto ws = std::make_shared<ws_end>(
      fd, true, raw.substr(raw.find("\r\n\r\n") + 4), std::move(on_text), std::move(on_binary));
  ws->start();
  return ws;
}

struct udp_port
{
  int fd{-1};
  uint16_t port{};
  std::atomic_bool stop{false};
  std::thread thread;
  explicit udp_port(std::function<void(const std::string&)> on_packet)
  {
    fd = (int)::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(fd, (sockaddr*)&a, sizeof(a));
    socklen_t len = sizeof(a);
    ::getsockname(fd, (sockaddr*)&a, &len);
    port = ntohs(a.sin_port);
    thread = std::thread([this, on_packet = std::move(on_packet)] {
      std::string buf;
      while(!stop)
      {
        buf.clear();
        if(read_some(fd, buf) > 0)
          on_packet(buf);
      }
    });
  }
  ~udp_port()
  {
    stop = true;
    thread.join();
    close_socket(fd);
  }
  void send_to(uint16_t to, const std::string& data)
  {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(to);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::sendto(fd, data.data(), data.size(), 0, (sockaddr*)&a, sizeof(a));
  }
};

// ------------------------------------------------------------------ ossia behind the adapters

inline std::optional<values> read_parameter(ossia::net::node_base& root, const std::string& address)
{
  auto* node = ossia::net::find_node(root, address);
  auto* p = node ? node->get_parameter() : nullptr;
  if(!p)
    return std::nullopt;
  const ossia::value v = p->value();
  switch(p->get_value_type())
  {
    case ossia::val_type::FLOAT:
      return values{{'n', double(ossia::convert<float>(v)), {}}};
    case ossia::val_type::INT:
      return values{{'n', double(ossia::convert<int>(v)), {}}};
    case ossia::val_type::BOOL:
      return values{{'b', ossia::convert<bool>(v) ? 1. : 0., {}}};
    case ossia::val_type::STRING:
      return values{{'s', 0., ossia::convert<std::string>(v)}};
    default:
      return values{};
  }
}

inline ossia::value list_to_ossia(const values& v)
{
  std::vector<ossia::value> out;
  for(auto& a : v)
  {
    if(a.kind == 'b')
      out.push_back(a.number != 0);
    else if(a.kind == 's')
      out.push_back(a.text);
    else if(a.integer)
      out.push_back(int(a.number));
    else
      out.push_back(float(a.number));
  }
  return out;
}

// The arguments of a call as the host receives them: an impulse has none
inline values from_ossia(const ossia::value& v)
{
  auto floats = [](const auto& a) {
    values out;
    for(float x : a)
      out.push_back({'n', double(x), {}});
    return out;
  };
  switch(v.get_type())
  {
    case ossia::val_type::VEC2F:
      return floats(v.get<ossia::vec2f>());
    case ossia::val_type::VEC3F:
      return floats(v.get<ossia::vec3f>());
    case ossia::val_type::VEC4F:
      return floats(v.get<ossia::vec4f>());
    case ossia::val_type::FLOAT:
      return {{'n', double(v.get<float>()), {}}};
    case ossia::val_type::INT:
      return {{'n', double(v.get<int>()), {}, true}};
    case ossia::val_type::BOOL:
      return {{'b', v.get<bool>() ? 1. : 0., {}}};
    case ossia::val_type::STRING:
      return {{'s', 0., v.get<std::string>()}};
    case ossia::val_type::LIST: {
      values out;
      for(auto& e : v.get<std::vector<ossia::value>>())
      {
        const auto one = from_ossia(e);
        out.push_back(one.size() == 1 ? one[0] : atom{});
      }
      return out;
    }
    default:
      return {};
  }
}

inline ossia::value to_ossia(ossia::net::parameter_base& p, const values& v)
{
  if(v.empty())
    return ossia::impulse{};
  switch(p.get_value_type())
  {
    case ossia::val_type::FLOAT:
      return float(v[0].number);
    case ossia::val_type::INT:
      return int(v[0].number);
    case ossia::val_type::BOOL:
      return v[0].number != 0;
    case ossia::val_type::STRING:
      return v[0].text;
    case ossia::val_type::LIST:
      return list_to_ossia(v);
    default:
      return ossia::impulse{};
  }
}

inline ossia::net::parameter_base& parameter_at(ossia::net::node_base& root, const std::string& address)
{
  auto* node = ossia::net::find_node(root, address);
  auto* p = node ? node->get_parameter() : nullptr;
  if(!p)
    throw step_failed("no parameter at " + address);
  return *p;
}

inline bool bundle_by_parameters()
{
  const char* how = std::getenv("OSSIA_SPEC_BUNDLE");
  return how && std::string(how) == "parameters";
}

// A server of this repository, its device and its tree built from a frame.
struct server_adapter
{
  std::set<std::string> provides{"host.set_many", "host.rename", "host.remove", "host.add", "host.calls"};
  std::map<std::string, std::shared_ptr<std::atomic_int>> fired;
  // host.calls: what the host received on each function, message by message
  struct call_log
  {
    std::mutex mutex;
    std::vector<values> calls;
  };
  std::map<std::string, std::shared_ptr<call_log>> functions;

  virtual ~server_adapter() = default;
  virtual ossia::net::generic_device& device() = 0;
  virtual uint16_t start(const json& tree) = 0;
  virtual void stop() = 0;
  // A tree the adapter cannot build: the frame is not applicable
  virtual std::optional<std::string> cannot_build(const json&) { return std::nullopt; }
  // host.deferred_writes: the writes of clients wait until apply_writes
  virtual void defer_writes() { throw step_failed("this host applies the writes of clients at once"); }
  virtual void apply_writes() { }
  // host.judged_calls (R20): the calls of clients wait until the host answers
  virtual void judge_calls() { throw step_failed("this host does not judge the calls"); }
  virtual void answer_call(const std::string&, const values&, bool, bool, int) { }
  virtual uint64_t refused_calls() { return 0; }
  // host.interval: the server sends at most one value of a parameter per
  // interval of time, and the application sets that interval
  virtual void interval(int) { throw step_failed("this server does not cap the rate of its host's values"); }
  ossia::net::node_base& root() { return device().get_root_node(); }

  // R19: ACCESS 2 and no VALUE
  static bool is_function(const json& leaf) { return num(leaf, "ACCESS", 3) == 2 && !leaf.HasMember("VALUE"); }

  void add(const std::string& address, const json& leaf)
  {
    auto& n = ossia::net::create_node(root(), address);
    const std::string type = str(leaf, "TYPE");
    const json* first = nullptr;
    if(auto it = leaf.FindMember("VALUE"); it != leaf.MemberEnd() && it->value.IsArray() && it->value.Size() > 0)
      first = &it->value[0];
    const json* range = nullptr;
    if(auto it = leaf.FindMember("RANGE"); it != leaf.MemberEnd() && it->value.IsArray() && it->value.Size() > 0)
      range = &it->value[0];
    ossia::net::parameter_base* p{};
    if(type == "f")
    {
      p = n.create_parameter(ossia::val_type::FLOAT);
      if(range && range->HasMember("MIN") && range->HasMember("MAX"))
        p->set_domain(ossia::make_domain(float((*range)["MIN"].GetDouble()), float((*range)["MAX"].GetDouble())));
      if(first)
        p->set_value(float(first->GetDouble()));
    }
    else if(type == "i")
    {
      p = n.create_parameter(ossia::val_type::INT);
      if(range && range->HasMember("MIN") && range->HasMember("MAX"))
        p->set_domain(ossia::make_domain(int((*range)["MIN"].GetDouble()), int((*range)["MAX"].GetDouble())));
      if(first)
        p->set_value(int(first->GetDouble()));
    }
    else if(type == "T" || type == "F")
    {
      p = n.create_parameter(ossia::val_type::BOOL);
      if(first)
        p->set_value(first->GetBool());
    }
    else if(type == "s")
    {
      p = n.create_parameter(ossia::val_type::STRING);
      if(first)
        p->set_value(std::string(first->GetString()));
    }
    else if(type == "I")
    {
      p = n.create_parameter(ossia::val_type::IMPULSE);
      auto count = std::make_shared<std::atomic_int>(0);
      fired[address] = count;
      p->add_callback([count](const ossia::value&) { (*count)++; });
    }
    else if(is_function(leaf) && type.size() > 1 && type.find_first_not_of("fis") == std::string::npos)
    {
      // Several arguments: a list. The servers give as its TYPE the type tags
      // of the value it holds, so it starts with one of each type
      values start;
      for(char c : type)
        start.push_back({c == 's' ? 's' : 'n', 0., {}, c == 'i'});
      p = n.create_parameter(ossia::val_type::LIST);
      p->set_value(list_to_ossia(start));
    }
    else
      throw step_failed(address + ": TYPE " + type + " is not one the frames use");
    if(auto it = leaf.FindMember("LISTEN_CALLS"); it != leaf.MemberEnd())
      ossia::net::set_listen_calls(n, it->value.GetBool());
    if(is_function(leaf))
    {
      auto log = std::make_shared<call_log>();
      functions[address] = log;
      p->add_callback([log](const ossia::value& v) {
        std::lock_guard lock{log->mutex};
        log->calls.push_back(from_ossia(v));
      });
    }
    const std::string clip = str(leaf, "CLIPMODE", "none");
    p->set_bounding(
        clip == "both"   ? ossia::bounding_mode::CLIP
        : clip == "low"  ? ossia::bounding_mode::CLAMP_LOW
        : clip == "high" ? ossia::bounding_mode::CLAMP_HIGH
                         : ossia::bounding_mode::FREE);
    const int access = num(leaf, "ACCESS", 3);
    p->set_access(
        access == 1 ? ossia::access_mode::GET : access == 2 ? ossia::access_mode::SET : ossia::access_mode::BI);
  }
  void build(const json& tree)
  {
    for(auto& m : tree.GetObject())
      add(m.name.GetString(), m.value);
  }
  virtual void set(const std::string& address, const values& v)
  {
    auto& p = parameter_at(root(), address);
    p.push_value(to_ossia(p, v));
  }
  // The values of a tick: set, then given to the server as one bundle, the way
  // ossia-max does at the end of a tick, push_bundle(std::span<bundle_element>).
  // With OSSIA_SPEC_BUNDLE=parameters: push_bundle(const std::vector<const
  // parameter_base*>&) on the protocol of the device, the other bundle call.
  void set_many(const json& all)
  {
    std::vector<ossia::bundle_element> elements;
    std::vector<const ossia::net::parameter_base*> params;
    for(auto& m : all.GetObject())
    {
      auto& p = parameter_at(root(), m.name.GetString());
      const ossia::value v = to_ossia(p, from_json(m.value));
      p.set_value(v);
      elements.push_back({&p, v});
      params.push_back(&p);
    }
    auto& protocol = device().get_protocol();
    if(bundle_by_parameters())
    {
      protocol.push_bundle(params);
      return;
    }
    std::span<ossia::bundle_element> span{elements};
    if(auto* multiplex = dynamic_cast<ossia::net::multiplex_protocol*>(&protocol))
      multiplex->for_each_protocol([&](ossia::net::protocol_base& p) { p.push_bundle(span); });
    else
      protocol.push_bundle(span);
  }
  virtual std::optional<values> get(const std::string& address) { return read_parameter(root(), address); }
  void pulse(const std::string& address) { parameter_at(root(), address).push_value(ossia::impulse{}); }
  int pulses(const std::string& address)
  {
    auto it = fired.find(address);
    return it == fired.end() ? 0 : it->second->load();
  }
  virtual std::vector<values> calls(const std::string& address)
  {
    auto it = functions.find(address);
    if(it == functions.end())
      throw step_failed("no function at " + address);
    std::lock_guard lock{it->second->mutex};
    return it->second->calls;
  }
  void rename(const std::string& from, const std::string& to)
  {
    auto* node = ossia::net::find_node(root(), from);
    if(!node)
      throw step_failed("no node at " + from);
    node->set_name(to.substr(to.rfind('/') + 1));
  }
  void remove(const std::string& address)
  {
    auto* node = ossia::net::find_node(root(), address);
    if(!node || !node->get_parent())
      throw step_failed("no node at " + address);
    node->get_parent()->remove_child(*node);
  }
};

// The calls a server of this repository gives its host to judge
struct call_judge
{
  struct call
  {
    uint64_t id{};
    std::string address;
    values arguments;
  };
  std::mutex mutex;
  std::vector<call> waiting;

  template <typename Server>
  void judge(Server& server)
  {
    server.set_call_judge([this](const auto& call) {
      std::lock_guard lock{mutex};
      waiting.push_back({call.id, std::string{call.address}, from_ossia(call.arguments)});
    });
  }
  template <typename Server>
  void answer(
      Server& server, const std::string& address, const values& arguments, bool accept, bool too_late,
      int within_ms)
  {
    std::optional<uint64_t> id;
    wait_for(
        [&] {
      std::lock_guard lock{mutex};
      auto it = std::find_if(waiting.begin(), waiting.end(), [&](auto& c) {
        return c.address == address && same(c.arguments, arguments);
      });
      if(it == waiting.end())
        return false;
      id = it->id;
      waiting.erase(it);
      return true;
        },
        within_ms);
    if(!id)
      throw step_failed("no call " + show(arguments) + " of " + address + " waits for the host");
    if((accept ? server.accept_call(*id) : server.refuse_call(*id)) == too_late)
      throw step_failed(
          too_late ? "the server took an answer that came too late" : "the server did not take the answer of the host");
  }
};

struct asio_adapter final : server_adapter
{
  call_judge judge;
  asio_adapter() { provides.insert({"host.listen_calls", "host.judged_calls"}); }
  void judge_calls() override { judge.judge(*server->server); }
  void answer_call(const std::string& a, const values& v, bool accept, bool too_late, int ms) override
  {
    judge.answer(*server->server, a, v, accept, too_late, ms);
  }
  uint64_t refused_calls() override { return server->server->calls_refused(); }

  std::unique_ptr<repro::asio_server> server;
  ossia::net::generic_device& device() override { return *server->dev; }
  uint16_t start(const json& tree) override
  {
    server = std::make_unique<repro::asio_server>("spec-server");
    server->dev->set_echo(true);
    build(tree);
    server->start();
    return server->ws;
  }
  void stop() override { server.reset(); }
};

struct classic_adapter final : server_adapter
{
  call_judge judge;
  classic_adapter() { provides.insert({"host.listen_calls", "host.judged_calls"}); }
  auto& protocol() { return static_cast<ossia::oscquery::oscquery_server_protocol&>(server->dev->get_protocol()); }
  void judge_calls() override { judge.judge(protocol()); }
  void answer_call(const std::string& a, const values& v, bool accept, bool too_late, int ms) override
  {
    judge.answer(protocol(), a, v, accept, too_late, ms);
  }
  uint64_t refused_calls() override { return protocol().calls_refused(); }
  std::unique_ptr<repro::api_server> server;
  ossia::net::generic_device& device() override { return *server->dev; }
  uint16_t start(const json& tree) override
  {
    server = std::make_unique<repro::api_server>("spec-server");
    server->dev->set_echo(true);
    build(tree);
    return server->ws;
  }
  void stop() override { server.reset(); }
};

// The client of this repository, connected to the device of a frame. It keeps
// one mirror for all the sessions of a frame, stopped on disconnect and
// connected again, as a host keeps its client: a mirror made anew at each
// connect would have no last value to send again when a session reopens.
struct mirror_adapter
{
  std::set<std::string> provides{"client.udp", "client.bind", "client.call", "client.listen_calls"};
  // What the host received at each address it listens to, one by one
  std::mutex received_mutex;
  std::map<std::string, std::vector<values>> received;
  std::unique_ptr<ossia::net::generic_device> dev;
  ossia::oscquery::oscquery_mirror_protocol* mirror{};
  bool open{};

  void connect(uint16_t port)
  {
    if(dev)
    {
      mirror->connect();
      open = true;
      if(!mirror->update(dev->get_root_node()))
        throw std::runtime_error("the tree was not read again (update() gave false)");
      return;
    }
    auto p = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
        "ws://127.0.0.1:" + std::to_string(port), 0);
    p->set_client_name("spec-client");
    mirror = p.get();
    dev = std::make_unique<ossia::net::generic_device>(std::move(p), "spec-client");
    open = true;
    if(!mirror->update(dev->get_root_node()))
      throw std::runtime_error("the tree was not read (update() gave false)");
  }
  void disconnect()
  {
    if(!open)
      return;
    open = false;
    // The controls let go of their leaves while the session is still open,
    // as a host does before it closes; nothing listens when it reopens
    ossia::net::iterate_all_children(
        &dev->get_root_node(), [](ossia::net::parameter_base& p) { p.callbacks_clear(); });
    mirror->stop();
  }
  void listen(const std::string& address)
  {
    parameter_at(dev->get_root_node(), address).add_callback([this, address](const ossia::value& v) {
      std::lock_guard lock{received_mutex};
      received[address].push_back(from_ossia(v));
    });
  }
  std::vector<values> calls(const std::string& address)
  {
    std::lock_guard lock{received_mutex};
    return received[address];
  }
  // A control of a host follows the leaf it is bound to, as ossia.remote in
  // Max and a Remote in Unity do: binding is listening
  void bind(const std::string& address) { listen(address); }
  void set(const std::string& address, const values& v)
  {
    auto& p = parameter_at(dev->get_root_node(), address);
    p.push_value(to_ossia(p, v));
  }
  // The mirror has one gesture, push_value, which filters and merges nothing
  // here: the host writes a setting and calls a function with it
  void call(const std::string& address, const values& v) { set(address, v); }
  std::optional<values> get(const std::string& address)
  {
    if(!dev || !open)
      return std::nullopt;
    mirror->run_commands(); // what the server said of its tree is applied by the thread that polls
    return read_parameter(dev->get_root_node(), address);
  }
};

// ------------------------------------------------------------------ results

struct outcome
{
  std::string status; // pass, fail, not applicable, manual
  int step{-1};
  std::string detail;
};

inline std::optional<std::string> missing_need(const json& frame, const std::set<std::string>& provides)
{
  auto it = frame.FindMember("needs");
  if(it == frame.MemberEnd())
    return std::nullopt;
  for(auto& need : it->value.GetArray())
    if(!provides.count(need.GetString()))
      return std::string(need.GetString());
  return std::nullopt;
}

inline outcome without(const std::string& need)
{
  return {"not applicable", -1, "needs " + need};
}

// The calls of a function the host received since the start, exactly
template <typename Adapter>
void expect_calls(Adapter& adapter, const json& step, int within_default)
{
  const std::string address = str(step, "address");
  std::vector<values> want;
  for(auto& c : step["calls"].GetArray())
    want.push_back(from_json(c));
  wait_for([&] { return adapter.calls(address).size() >= want.size(); }, num(step, "within_ms", within_default));
  sleep_ms(200); // one more than expected is a failure too
  const auto got = adapter.calls(address);
  if(std::equal(got.begin(), got.end(), want.begin(), want.end(), same))
    return;
  auto list = [](const std::vector<values>& all) {
    std::string out;
    for(auto& v : all)
      out += (out.empty() ? "" : ", ") + show(v);
    return out.empty() ? std::string("nothing") : out;
  };
  throw step_failed("expected the calls " + list(want) + " at " + address + ", the host received " + list(got));
}

template <typename Get>
void host_expect(Get&& get, const json& step, int within_default, const char* who)
{
  const std::string address = str(step, "address");
  const values want = from_json(step["value"]);
  std::optional<values> seen;
  if(!wait_for(
         [&] {
           seen = get(address);
           return seen && same(*seen, want);
         },
         num(step, "within_ms", within_default)))
    throw step_failed(
        std::string("expected ") + who + " to see " + show(want) + " at " + address + ", it sees " + show(seen));
}

// ------------------------------------------------------------------ server frames

struct peer
{
  std::string name;
  std::shared_ptr<ws_end> ws;
  std::unique_ptr<udp_port> udp;
  inbox in;
  text_log texts;
};

inline void check_http(const http_result& reply, const json& expect)
{
  const std::string where = "status " + std::to_string(reply.status) + ", body " + json_string(reply.body.substr(0, 300));
  if(auto it = expect.FindMember("status"); it != expect.MemberEnd())
  {
    bool ok = false;
    if(it->value.IsArray())
    {
      for(auto& s : it->value.GetArray())
        ok |= s.GetInt() == reply.status;
    }
    else
      ok = it->value.GetInt() == reply.status;
    if(!ok)
      throw step_failed("expected status " + dump(it->value) + ": " + where);
  }
  if(str(expect, "body") == "empty" && !reply.body.empty())
    throw step_failed("expected no body: " + where);
  if(auto it = expect.FindMember("body_lacks"); it != expect.MemberEnd())
    for(auto& needle : it->value.GetArray())
      if(reply.body.find(needle.GetString()) != std::string::npos)
        throw step_failed(std::string("expected a body without ") + needle.GetString() + ": " + where);
  if(!expect.HasMember("json") && !expect.HasMember("json_exact") && !expect.HasMember("json_any_of")
     && !expect.HasMember("strict_json"))
    return;
  rapidjson::Document doc;
  // JSON by RFC 8259 when the frame asks for it; NaN and Infinity read otherwise
  if(flag(expect, "strict_json", false))
    doc.Parse(reply.body.data(), reply.body.size());
  else
    doc.Parse<rapidjson::kParseNanAndInfFlag>(reply.body.data(), reply.body.size());
  if(doc.HasParseError())
    throw step_failed("the body is not JSON: " + where);
  if(auto it = expect.FindMember("json"); it != expect.MemberEnd() && !contains(doc, it->value))
    throw step_failed("expected a body containing " + dump(it->value) + ": " + where);
  if(auto it = expect.FindMember("json_exact"); it != expect.MemberEnd() && !equal(doc, it->value))
    throw step_failed("expected the body " + dump(it->value) + ": " + where);
  if(auto it = expect.FindMember("json_any_of"); it != expect.MemberEnd())
  {
    bool any = false;
    for(auto& w : it->value.GetArray())
      any |= equal(doc, w);
    if(!any)
      throw step_failed("expected one of " + dump(it->value) + ": " + where);
  }
}

inline std::set<std::string> string_set(const json& array)
{
  std::set<std::string> out;
  for(auto& v : array.GetArray())
    out.insert(v.GetString());
  return out;
}

// `report` is called with the result before the server and the peers are taken down.
inline void replay_server(const json& frame, server_adapter& adapter, const std::function<void(outcome)>& report)
{
  if(str(frame, "kind") == "manual")
    return report({"manual", -1, {}});
  if(auto need = missing_need(frame, adapter.provides))
    return report(without(*need));
  if(auto why = adapter.cannot_build(frame["tree"]))
    return report({"not applicable", -1, "the tree has " + *why});
  std::map<std::string, std::unique_ptr<peer>> peers;
  std::map<std::string, long> names;
  bool stopped = false;
  int index = -1;
  outcome result{"pass", -1, {}};
  try
  {
    const uint16_t port = adapter.start(frame["tree"]);
    rapidjson::Document info;
    {
      const auto reply = http_fetch(port, "/?HOST_INFO");
      info.Parse(reply.body.data(), reply.body.size());
      if(reply.status != 200 || info.HasParseError() || !info.IsObject())
        info.SetObject();
    }
    const uint16_t osc_port = uint16_t(num(info, "OSC_PORT", port));
    const uint16_t ws_port = uint16_t(num(info, "WS_PORT", port));
    names["server.osc_port"] = osc_port;
    names["server.http_port"] = port;
    auto declared = [&](const std::string& key) {
      auto e = info.FindMember("EXTENSIONS");
      if(e == info.MemberEnd() || !e->value.IsObject())
        return false;
      auto it = e->value.FindMember(key.c_str());
      return it != e->value.MemberEnd() && it->value.IsBool() && it->value.GetBool();
    };
    std::string left_out;
    int replayed = 0;
    for(auto& raw : frame["steps"].GetArray())
    {
      index++;
      if(auto w = raw.FindMember("when"); w != raw.MemberEnd())
        if(declared(str(w->value, "extension")) != flag(w->value, "is", true))
        {
          left_out += std::string(left_out.empty() ? "" : "; ") + "step " + std::to_string(index + 1)
                      + " not replayed: EXTENSIONS " + (flag(w->value, "is", true) ? "does not declare " : "declares ")
                      + str(w->value, "extension");
          continue;
        }
      replayed++;
      rapidjson::Document step;
      const std::string text = substitute(dump(raw), names);
      step.Parse(text.data(), text.size());
      if(step.HasMember("wait_ms"))
        sleep_ms(step["wait_ms"].GetInt());
      else if(step.HasMember("peer"))
      {
        const std::string name = str(step, "peer"), what = str(step, "do");
        auto& slot = peers[name];
        if(!slot)
        {
          slot = std::make_unique<peer>();
          slot->name = name;
        }
        peer& p = *slot;
        if(what == "http_get")
          check_http(http_fetch(port, str(step, "target")), step["expect"]);
        else if(what == "ws_open")
        {
          p.ws = ws_connect(
              ws_port, [&p](const std::string& t) { p.texts.add(t); },
              [&p](const std::string& d) { p.in.packet(d, "ws"); });
          if(!p.ws)
            throw step_failed("the WebSocket did not open");
        }
        else if(what == "ws_close")
          p.ws->close();
        else if(what == "ws_text")
          p.ws->send_text(step.HasMember("json") ? dump(step["json"]) : str(step, "text"));
        else if(what == "udp_open")
        {
          p.udp = std::make_unique<udp_port>([&p](const std::string& d) { p.in.packet(d, "udp"); });
          names[name + ".udp_port"] = p.udp->port;
        }
        else if(what == "send_osc")
        {
          const std::string data = unhex(str(step, "osc"));
          for(int i = 0; i < num(step, "repeat", 1); i++)
          {
            if(str(step, "via", "ws") == "udp")
              p.udp->send_to(osc_port, data);
            else
              p.ws->send_binary(data);
          }
          p.in.sent(data);
        }
        else if(what == "expect_osc")
          p.in.expect(str(step, "osc"), str(step, "address"), num(step, "within_ms", 1000));
        else if(what == "expect_no_osc")
          p.in.expect_none(str(step, "address"), num(step, "for_ms", 300));
        else if(what == "expect_last_osc")
          p.in.expect_last(str(step, "osc"), num(step, "for_ms", 500));
        else if(what == "expect_bundle")
          p.in.expect_bundle(string_set(step["addresses"]), num(step, "within_ms", 1000));
        else if(what == "expect_all_osc")
          p.in.expect_all(string_set(step["addresses"]), num(step, "within_ms", 2000));
        else if(what == "expect_ws_text")
          p.texts.expect(step["json"], num(step, "within_ms", 1000));
        else if(what == "expect_no_ws_text")
          p.texts.expect_none(step["json"], num(step, "for_ms", 300));
        else if(what == "drain")
        {
          p.in.drain();
          p.texts.drain();
        }
        else
          throw step_failed("unknown step: peer " + what);
      }
      else if(step.HasMember("host"))
      {
        const std::string what = str(step, "host"), address = str(step, "address");
        if(what == "set")
          adapter.set(address, from_json(step["value"]));
        else if(what == "set_many")
          adapter.set_many(step["values"]);
        else if(what == "expect")
          host_expect([&](const std::string& a) { return adapter.get(a); }, step, 1000, "the host");
        else if(what == "expect_stays")
        {
          const values want = from_json(step["value"]);
          const auto end = steady::now() + std::chrono::milliseconds(num(step, "for_ms", 300));
          for(;;)
          {
            const auto got = adapter.get(address);
            if(!got || !same(*got, want))
              throw step_failed(
                  "expected the host to stay on " + show(want) + " at " + address + ", it sees " + show(got));
            if(steady::now() >= end)
              break;
            sleep_ms(5);
          }
        }
        else if(what == "pulse")
          adapter.pulse(address);
        else if(what == "expect_pulses")
        {
          const int count = step["count"].GetInt();
          wait_for([&] { return adapter.pulses(address) >= count; }, num(step, "within_ms", 1000));
          sleep_ms(200); // one more than expected is a failure too
          if(adapter.pulses(address) != count)
            throw step_failed("expected " + std::to_string(count) + " pulse(s) at " + address + ", the host counted "
                              + std::to_string(adapter.pulses(address)));
        }
        else if(what == "expect_calls")
          expect_calls(adapter, step, 1000);
        else if(what == "call")
          adapter.set(address, from_json(step["arguments"]));
        else if(what == "judge_calls")
          adapter.judge_calls();
        else if(what == "accept_call" || what == "refuse_call")
          adapter.answer_call(
              address, from_json(step["arguments"]), what == "accept_call", flag(step, "too_late", false),
              num(step, "within_ms", 1000));
        else if(what == "expect_refused_calls")
        {
          const uint64_t count = step["count"].GetInt();
          wait_for([&] { return adapter.refused_calls() >= count; }, num(step, "within_ms", 1000));
          if(adapter.refused_calls() != count)
            throw step_failed("expected " + std::to_string(count) + " call(s) refused, the server counted "
                              + std::to_string(adapter.refused_calls()));
        }
        else if(what == "rename")
          adapter.rename(str(step, "from"), str(step, "to"));
        else if(what == "remove")
          adapter.remove(address);
        else if(what == "add")
          adapter.add(address, step["leaf"]);
        else if(what == "stop")
        {
          adapter.stop();
          stopped = true;
        }
        else if(what == "defer_writes")
          adapter.defer_writes();
        else if(what == "apply_writes")
          adapter.apply_writes();
        else if(what == "interval")
          adapter.interval(num(step, "interval_ms", 0));
        else
          throw step_failed("unknown step: host " + what);
      }
      else if(step.HasMember("expect_converged"))
      {
        const json& c = step["expect_converged"];
        const std::string address = str(c, "address");
        sleep_ms(num(c, "for_ms", 500));
        const auto held = adapter.get(address);
        for(auto& n : c["peers"].GetArray())
        {
          const auto theirs = peers.at(n.GetString())->in.holds(address);
          if(!held || !theirs || !same(*theirs, *held))
            throw step_failed("at " + address + " the host holds " + show(held) + " and peer " + n.GetString()
                              + " holds " + show(theirs));
        }
      }
      else
        throw step_failed("unknown step: " + text);
    }
    // which steps `when` left out, and whether any step was replayed
    if(replayed == 0 && !left_out.empty())
      result = {"not applicable", -1, "no step applies to this server: " + left_out};
    else
      result.detail = left_out;
  }
  catch(const step_failed& e)
  {
    result = {"fail", index, e.what()};
  }
  catch(const std::exception& e)
  {
    result = {"fail", index, std::string("exception: ") + e.what()};
  }
  report(result);
  for(auto& [name, p] : peers)
    if(p->ws)
      p->ws->close();
  peers.clear();
  if(!stopped)
    adapter.stop();
}

// ------------------------------------------------------------------ client frames

// The server a `client` frame talks to: fixed behaviour, everything recorded.
class device
{
public:
  struct request
  {
    std::string target;
    bool consumed{};
  };

  explicit device(const json& frame)
  {
    if(auto it = frame.FindMember("device"); it != frame.MemberEnd())
    {
      const json& o = it->value;
      if(o.HasMember("host_info"))
        m_host_info = dump(o["host_info"]);
      m_chunked = flag(o, "chunked", false);
      m_keep_alive = flag(o, "keep_alive", false);
      m_ws_queries = flag(o, "ws_queries", false);
      m_bare_values = flag(o, "bare_value_answers", false);
      m_answers_pings = flag(o, "answers_pings", true);
      m_reply_delay = num(o, "reply_delay_ms", 0);
      m_value_delay = num(o, "value_reply_delay_ms", m_reply_delay);
    }
    if(auto it = frame.FindMember("tree"); it != frame.MemberEnd())
      for(auto& m : it->value.GetObject())
        add(m.name.GetString(), m.value);
    m_tcp = (int)::socket(AF_INET, SOCK_STREAM, 0);
    test_sockets::set_option(m_tcp, SOL_SOCKET, SO_REUSEADDR, 1);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(m_tcp, (sockaddr*)&a, sizeof(a));
    ::listen(m_tcp, 64);
    socklen_t len = sizeof(a);
    ::getsockname(m_tcp, (sockaddr*)&a, &len);
    http_port = ntohs(a.sin_port);
    do // OSC_PORT is never the HTTP port
    {
      auto other = std::make_unique<udp_port>([this](const std::string& d) { received(d, "udp"); });
      m_udp = std::move(other);
    } while(m_udp->port == http_port);
    osc_port = m_udp->port;
    names["device.http_port"] = http_port;
    names["device.osc_port"] = osc_port;
    m_accept = std::thread([this] { accept_loop(); });
  }
  ~device()
  {
    m_stop = true;
    m_accept.join();
    for(auto& t : m_serving)
      t.join();
    {
      std::lock_guard lock{m_mutex};
      if(m_ws)
        m_ws->close();
    }
    close_socket(m_tcp);
  }

  void add(const std::string& address, const json& leaf)
  {
    std::lock_guard lock{m_mutex};
    m_leaves[address] = dump(leaf);
    if(auto it = leaf.FindMember("VALUE"); it != leaf.MemberEnd() && it->value.IsArray())
      m_held[address] = dump(it->value);
  }
  void hold(const std::string& address, const std::string& array)
  {
    std::lock_guard lock{m_mutex};
    m_held[address] = array;
  }
  // The values of a packet become the values the device holds.
  void hold_packet(const std::string& data)
  {
    std::vector<osc_message> all;
    osc_split(data, all);
    std::lock_guard lock{m_mutex};
    for(auto& m : all)
      if(auto v = osc_values(m.tags, m.args); v && !v->empty() && m_held.count(m.address))
        m_held[m.address] = to_json(*v);
  }
  void send_osc(const std::string& data, std::string via)
  {
    if(via == "auto")
      via = client_udp_port ? "udp" : "ws";
    if(via == "udp")
    {
      if(!client_udp_port)
        throw step_failed("the client declared no UDP port (START_OSC_STREAMING)");
      m_udp->send_to(uint16_t(client_udp_port.load()), data);
      return;
    }
    send_text_or_binary(data, false);
  }
  void send_text(const std::string& text) { send_text_or_binary(text, true); }
  void drain()
  {
    {
      std::lock_guard lock{m_mutex};
      for(auto& r : m_http)
        r.consumed = true;
    }
    texts.drain();
    in.drain();
  }
  void expect_http(const std::set<std::string>& targets, int within_ms)
  {
    const bool ok = wait_for(
        [&] {
          std::lock_guard lock{m_mutex};
          for(auto& r : m_http)
            if(!r.consumed && targets.count(r.target))
            {
              r.consumed = true;
              return true;
            }
          return false;
        },
        within_ms);
    if(!ok)
      throw step_failed("expected GET " + *targets.begin() + ", the client asked: " + asked());
  }
  void expect_no_http(const std::string& target, int for_ms)
  {
    sleep_ms(for_ms);
    std::lock_guard lock{m_mutex};
    for(auto& r : m_http)
      if(!r.consumed && r.target == target)
        throw step_failed("expected no GET " + target + ", the client asked it");
  }
  void expect_read(const std::string& address, int within_ms)
  {
    auto asks = [&](const std::string& target) {
      const auto q = target.find('?');
      if(q == std::string::npos || target.substr(0, q) != address)
        return false;
      const auto keys = query_keys(target.substr(q + 1));
      return std::find(keys.begin(), keys.end(), "VALUE") != keys.end();
    };
    const bool ok = wait_for(
        [&] {
          {
            std::lock_guard lock{m_mutex};
            for(auto& r : m_http)
              if(!r.consumed && asks(r.target))
              {
                r.consumed = true;
                return true;
              }
          }
          return texts.take_if([&](const std::string& t) { return !t.empty() && t[0] == '/' && asks(t); });
        },
        within_ms);
    if(!ok)
      throw step_failed("expected the client to read " + address
                        + "?VALUE, over HTTP or on the WebSocket; over HTTP it asked: " + asked());
  }
  int max_http()
  {
    std::lock_guard lock{m_mutex};
    return m_max_http;
  }
  // The client pinged the device, since the ping an earlier step took
  void expect_ws_ping(int within_ms)
  {
    const auto t0 = steady::now();
    if(!wait_for([&] { return m_pings > m_pings_taken; }, within_ms))
      throw step_failed("expected a WebSocket ping within " + std::to_string(within_ms)
                        + " ms, the client sent none");
    m_pings_taken++;
    std::printf("spec: ping after %lld ms\n", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(steady::now() - t0).count());
    std::fflush(stdout);
  }
  // The client keeps its WebSocket open for this long
  void expect_ws_open(int for_ms)
  {
    {
      std::lock_guard lock{m_mutex};
      if(!m_ws)
        throw step_failed("the client opened no WebSocket");
    }
    const auto t0 = steady::now();
    if(wait_for([&] { return m_ws_closed > m_closed_taken; }, for_ms))
      throw step_failed("expected the WebSocket open for " + std::to_string(for_ms)
                        + " ms, the client closed it after "
                        + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(steady::now() - t0).count())
                        + " ms");
  }
  // The client closes its WebSocket, by a close frame or by closing the socket
  void expect_ws_closed(int within_ms)
  {
    const auto t0 = steady::now();
    if(!wait_for([&] { return m_ws_closed > m_closed_taken; }, within_ms))
      throw step_failed("expected the client to close its WebSocket within " + std::to_string(within_ms)
                        + " ms, it kept it open");
    m_closed_taken++;
    std::printf("spec: WebSocket closed after %lld ms\n", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(steady::now() - t0).count());
    std::fflush(stdout);
  }

  uint16_t http_port{}, osc_port{};
  std::map<std::string, long> names;
  std::atomic_int client_udp_port{0};
  inbox in;
  text_log texts;

private:
  static std::vector<std::string> query_keys(const std::string& query)
  {
    std::vector<std::string> keys;
    std::stringstream ss{query};
    for(std::string k; std::getline(ss, k, '&');)
      if(!k.empty())
        keys.push_back(k.substr(0, k.find('=')));
    return keys;
  }
  std::string asked()
  {
    std::lock_guard lock{m_mutex};
    std::string out;
    for(auto& r : m_http)
      if(!r.consumed)
        out += (out.empty() ? "" : ", ") + r.target;
    return out.empty() ? "nothing" : out;
  }
  // The node at a path as OSCQuery JSON, empty when there is none. Lock held.
  std::string node(const std::string& asked_path)
  {
    std::string path = asked_path;
    while(path.size() > 1 && path.back() == '/')
      path.pop_back();
    if(path.empty())
      path = "/";
    if(auto it = m_leaves.find(path); it != m_leaves.end())
    {
      rapidjson::Document leaf;
      leaf.Parse(it->second.data(), it->second.size());
      std::string out = "{\"FULL_PATH\":" + json_string(path);
      for(auto& m : leaf.GetObject())
      {
        const std::string key = m.name.GetString();
        out += "," + json_string(key) + ":" + (key == "VALUE" && m_held.count(path) ? m_held[path] : dump(m.value));
      }
      return out + "}";
    }
    const std::string prefix = path == "/" ? std::string{} : path;
    std::vector<std::string> kids;
    for(auto& [address, leaf] : m_leaves)
      if(address.compare(0, prefix.size() + 1, prefix + "/") == 0)
      {
        const auto rest = address.substr(prefix.size() + 1);
        const auto name = rest.substr(0, rest.find('/'));
        if(std::find(kids.begin(), kids.end(), name) == kids.end())
          kids.push_back(name);
      }
    if(kids.empty() && path != "/")
      return {};
    std::string out = "{\"FULL_PATH\":" + json_string(path) + ",\"CONTENTS\":{";
    for(std::size_t i = 0; i < kids.size(); i++)
      out += (i ? "," : "") + json_string(kids[i]) + ":" + node(prefix + "/" + kids[i]);
    return out + "}}";
  }
  // {"VALUE": ...} of a node, {} when it has none; empty when there is no node. Lock held.
  std::string value_of(const std::string& path, bool with_path)
  {
    const std::string n = node(path);
    if(n.empty())
      return {};
    rapidjson::Document doc;
    doc.Parse(n.data(), n.size());
    std::string out = "{";
    if(with_path)
      out += "\"FULL_PATH\":" + json_string(path);
    if(auto it = doc.FindMember("VALUE"); it != doc.MemberEnd())
    {
      // the array of the proposal, or the bare value when the frame asks
      const bool bare = m_bare_values && it->value.IsArray() && it->value.Size() == 1;
      out += std::string(with_path ? "," : "") + "\"VALUE\":" + dump(bare ? it->value[0] : it->value);
    }
    return out + "}";
  }
  void reply_to(const std::string& target, int& status, std::string& body)
  {
    const auto q = target.find('?');
    const std::string path = target.substr(0, q);
    const auto keys = q == std::string::npos ? std::vector<std::string>{} : query_keys(target.substr(q + 1));
    auto has = [&](const char* k) { return std::find(keys.begin(), keys.end(), k) != keys.end(); };
    std::lock_guard lock{m_mutex};
    if(has("HOST_INFO"))
    {
      status = 200;
      body = substitute(m_host_info, names);
      return;
    }
    const std::string n = node(path);
    if(n.empty())
      status = 404;
    else if(keys.empty())
    {
      status = 200;
      body = n;
    }
    else if(has("VALUE"))
    {
      status = 200;
      body = value_of(path, false);
    }
    else
      status = 204;
  }
  void received(const std::string& data, const char* via)
  {
    in.packet(data, via);
    hold_packet(data);
  }
  void on_text(const std::string& text)
  {
    texts.add(text);
    rapidjson::Document doc;
    doc.Parse(text.data(), text.size());
    if(!doc.HasParseError() && doc.IsObject() && str(doc, "COMMAND") == "START_OSC_STREAMING"
       && doc.HasMember("DATA") && doc["DATA"].IsObject())
      client_udp_port = num(doc["DATA"], "LOCAL_SERVER_PORT", 0);
    const auto q = text.find('?');
    if(m_ws_queries && !text.empty() && text[0] == '/' && q != std::string::npos)
    {
      const auto keys = query_keys(text.substr(q + 1));
      if(std::find(keys.begin(), keys.end(), "VALUE") == keys.end())
        return;
      std::string answer;
      std::shared_ptr<ws_end> ws;
      {
        std::lock_guard lock{m_mutex};
        answer = value_of(text.substr(0, q), true);
        ws = m_ws;
      }
      if(!answer.empty() && ws)
        ws->send_text(answer);
    }
  }
  void send_text_or_binary(const std::string& data, bool text)
  {
    std::shared_ptr<ws_end> ws;
    {
      std::lock_guard lock{m_mutex};
      ws = m_ws;
    }
    if(!ws)
      throw step_failed("the client opened no WebSocket");
    text ? ws->send_text(data) : ws->send_binary(data);
  }
  void accept_loop()
  {
    while(!m_stop)
    {
      if(!readable(m_tcp))
        continue;
      int fd = (int)::accept(m_tcp, nullptr, nullptr);
      if(fd < 0)
        continue;
      {
        std::lock_guard lock{m_mutex};
        m_open_http++;
        m_max_http = std::max(m_max_http, m_open_http);
      }
      m_serving.emplace_back([this, fd] { serve(fd); });
    }
  }
  void serve(int fd)
  {
    bool counted = true;
    std::string buffer;
    while(!m_stop)
    {
      bool closed = false;
      while(buffer.find("\r\n\r\n") == std::string::npos && !m_stop && !closed)
        closed = read_some(fd, buffer) == 0;
      const auto head_end = buffer.find("\r\n\r\n");
      if(head_end == std::string::npos)
        break;
      const std::string head = buffer.substr(0, head_end);
      buffer.erase(0, head_end + 4);
      const auto sp1 = head.find(' '), sp2 = head.find(' ', sp1 + 1);
      const std::string target = sp1 == std::string::npos ? "/" : head.substr(sp1 + 1, sp2 - sp1 - 1);
      std::string lower = head;
      for(auto& c : lower)
        c = (char)std::tolower(c);
      if(lower.find("upgrade: websocket") != std::string::npos)
      {
        std::string key;
        if(auto k = lower.find("sec-websocket-key:"); k != std::string::npos)
        {
          key = head.substr(k + 18, head.find("\r\n", k) - k - 18);
          key.erase(0, key.find_first_not_of(' '));
          key.erase(key.find_last_not_of(" \r") + 1);
        }
        boost::beast::websocket::detail::sec_ws_accept_type accept;
        boost::beast::websocket::detail::make_sec_ws_accept(accept, key);
        repro::send_all(
            fd, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                "Sec-WebSocket-Accept: "
                    + std::string(accept.data(), accept.size()) + "\r\n\r\n");
        auto ws = std::make_shared<ws_end>(
            fd, false, buffer, [this](const std::string& t) { on_text(t); },
            [this](const std::string& d) { received(d, "ws"); });
        ws->answer_pings(m_answers_pings);
        ws->on_ping([this] { m_pings++; });
        ws->on_closed([this] { m_ws_closed++; });
        {
          std::lock_guard lock{m_mutex};
          m_open_http--;
          m_ws = ws;
        }
        ws->start();
        return;
      }
      {
        std::lock_guard lock{m_mutex};
        m_http.push_back({target, false});
      }
      int status = 200;
      std::string body;
      reply_to(target, status, body);
      const auto q = target.find('?');
      const auto keys = q == std::string::npos ? std::vector<std::string>{} : query_keys(target.substr(q + 1));
      const bool value = std::find(keys.begin(), keys.end(), "VALUE") != keys.end();
      if(const int delay = value ? m_value_delay : m_reply_delay; delay > 0)
        sleep_ms(delay);
      std::string out = "HTTP/1.1 " + std::to_string(status)
                        + (status == 200 ? " OK" : status == 204 ? " No Content" : " Not Found") + "\r\n";
      if(status == 200)
        out += "Content-Type: application/json\r\n";
      if(status == 200 && m_chunked)
      {
        const std::size_t half = std::max<std::size_t>(1, body.size() / 2);
        std::string chunks;
        for(const auto& part : {body.substr(0, half), body.substr(std::min(half, body.size()))})
          if(!part.empty())
          {
            char size[20];
            std::snprintf(size, sizeof(size), "%zx\r\n", part.size());
            chunks += size + part + "\r\n";
          }
        out += "Transfer-Encoding: chunked\r\n";
        body = chunks + "0\r\n\r\n";
      }
      else
        out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
      out += m_keep_alive ? "Connection: keep-alive\r\n\r\n" : "Connection: close\r\n\r\n";
      repro::send_all(fd, out + body);
      if(!m_keep_alive || closed)
        break;
    }
    close_socket(fd);
    if(counted)
    {
      std::lock_guard lock{m_mutex};
      m_open_http--;
    }
  }

  std::mutex m_mutex;
  std::map<std::string, std::string> m_leaves; // address -> the JSON of its attributes
  std::map<std::string, std::string> m_held;   // address -> the JSON array of its value
  std::vector<request> m_http;
  std::string m_host_info{"{}"};
  bool m_chunked{}, m_keep_alive{}, m_ws_queries{}, m_bare_values{}, m_answers_pings{true};
  int m_reply_delay{}, m_value_delay{};
  int m_open_http{}, m_max_http{};
  int m_tcp{-1};
  std::unique_ptr<udp_port> m_udp;
  std::shared_ptr<ws_end> m_ws;
  std::atomic_bool m_stop{false};
  std::atomic_int m_pings{0}, m_ws_closed{0};
  int m_pings_taken{}, m_closed_taken{};
  std::thread m_accept;
  std::vector<std::thread> m_serving;
};

// Any client adapter with the members of mirror_adapter: the adapter of
// PRISM Automation (tests/spec-adapters/prism-automation) replays the client
// frames against the engine of the plugin with this function.
template <typename Adapter>
inline void replay_client(const json& frame, Adapter& adapter, const std::function<void(outcome)>& report)
{
  if(str(frame, "kind") == "manual")
    return report({"manual", -1, {}});
  if(auto need = missing_need(frame, adapter.provides))
    return report(without(*need));
  device dev{frame};
  int index = -1;
  outcome result{"pass", -1, {}};
  try
  {
    for(auto& raw : frame["steps"].GetArray())
    {
      index++;
      rapidjson::Document step;
      const std::string text = substitute(dump(raw), dev.names);
      step.Parse(text.data(), text.size());
      if(step.HasMember("wait_ms"))
        sleep_ms(step["wait_ms"].GetInt());
      else if(step.HasMember("client"))
      {
        const std::string what = str(step, "client"), address = str(step, "address");
        if(what == "connect")
        {
          try
          {
            adapter.connect(dev.http_port);
          }
          catch(const std::exception& e)
          {
            throw step_failed(std::string("the client did not connect: ") + e.what());
          }
        }
        else if(what == "disconnect")
          adapter.disconnect();
        else if(what == "listen")
          adapter.listen(address);
        else if(what == "bind")
        {
          // Only a frame that needs client.bind has this step
          if constexpr(requires { adapter.bind(address); })
            adapter.bind(address);
          else
            throw step_failed("this adapter binds no control");
        }
        else if(what == "set" || what == "call")
        {
          const json& tree = frame["tree"];
          const auto leaf = tree.FindMember(address.c_str());
          const std::string type = leaf != tree.MemberEnd() ? str(leaf->value, "TYPE") : "";
          if(what == "set")
            adapter.set(address, typed(from_json(step["value"]), type));
          // Only a frame that needs client.call has this step
          else if constexpr(requires { adapter.call(address, values{}); })
            adapter.call(address, typed(from_json(step["arguments"]), type));
          else
            throw step_failed("this adapter calls no function");
        }
        else if(what == "expect")
          host_expect([&](const std::string& a) { return adapter.get(a); }, step, 2000, "the client");
        // Only a frame that needs client.listen_calls has this step
        else if(what == "expect_calls")
        {
          if constexpr(requires { adapter.calls(address); })
            expect_calls(adapter, step, 2000);
          else
            throw step_failed("this adapter does not see the calls it receives");
        }
        else
          throw step_failed("unknown step: client " + what);
      }
      else if(step.HasMember("device"))
      {
        const std::string what = str(step, "device"), address = str(step, "address");
        if(what == "expect_http")
          dev.expect_http(
              step.HasMember("target_any_of") ? string_set(step["target_any_of"])
                                              : std::set<std::string>{str(step, "target")},
              num(step, "within_ms", 2000));
        else if(what == "expect_no_http")
          dev.expect_no_http(str(step, "target"), num(step, "for_ms", 500));
        else if(what == "expect_ws_text")
          dev.texts.expect(step["json"], num(step, "within_ms", 2000));
        else if(what == "expect_no_ws_text")
          dev.texts.expect_none(step["json"], num(step, "for_ms", 500));
        else if(what == "expect_osc")
          dev.in.expect(str(step, "osc"), address, num(step, "within_ms", 2000), str(step, "via", "any"));
        else if(what == "expect_no_osc")
          dev.in.expect_none(address, num(step, "for_ms", 500));
        else if(what == "expect_read")
          dev.expect_read(address, num(step, "within_ms", 2000));
        else if(what == "send_osc")
        {
          const std::string data = unhex(str(step, "osc"));
          dev.send_osc(data, str(step, "via", "auto"));
          if(flag(step, "hold", true)) // a device that sends a value holds it
            dev.hold_packet(data);
        }
        else if(what == "send_text")
          dev.send_text(dump(step["json"]));
        else if(what == "set")
          dev.hold(address, dump(step["value"]));
        else if(what == "add")
          dev.add(address, step["leaf"]);
        else if(what == "expect_max_http_connections")
        {
          if(dev.max_http() > step["max"].GetInt())
            throw step_failed("expected at most " + std::to_string(step["max"].GetInt())
                              + " HTTP connections at once, the client had " + std::to_string(dev.max_http()));
        }
        else if(what == "expect_ws_ping")
          dev.expect_ws_ping(num(step, "within_ms", 2000));
        else if(what == "expect_ws_open")
          dev.expect_ws_open(num(step, "for_ms", 500));
        else if(what == "expect_ws_closed")
          dev.expect_ws_closed(num(step, "within_ms", 2000));
        else if(what == "drain")
          dev.drain();
        else
          throw step_failed("unknown step: device " + what);
      }
      else
        throw step_failed("unknown step: " + text);
    }
  }
  catch(const step_failed& e)
  {
    result = {"fail", index, e.what()};
  }
  catch(const std::exception& e)
  {
    result = {"fail", index, std::string("exception: ") + e.what()};
  }
  report(result);
  adapter.disconnect();
}

// ------------------------------------------------------------------ one process per frame

inline std::string one_line(std::string s)
{
  for(auto& c : s)
    if(c == '\n' || c == '\r' || c == '\t')
      c = ' ';
  return s;
}

inline std::string report_line(const outcome& o)
{
  return o.status + "\t" + std::to_string(o.step) + "\t" + one_line(o.detail) + "\n";
}

inline outcome read_line(const std::string& line, std::size_t nl)
{
  outcome o;
  const auto t1 = line.find('\t'), t2 = line.find('\t', t1 + 1);
  o.status = line.substr(0, t1);
  o.step = std::atoi(line.substr(t1 + 1, t2 - t1 - 1).c_str());
  o.detail = line.substr(t2 + 1, nl - t2 - 1);
  return o;
}

inline void add_detail(outcome& o, const std::string& what)
{
  o.detail += (o.detail.empty() ? "" : "; ") + what;
}

#if defined(_WIN32)
// Windows has no fork: a frame runs in this program started again, for that
// frame and that target alone, which the environment names. It writes its
// result in a file.
inline std::string child_env(const char* name)
{
  const char* v = std::getenv(name);
  return v ? v : "";
}
inline bool is_child()
{
  return !child_env("OSSIA_SPEC_CHILD").empty();
}
inline bool is_child_of(const std::string& target, const std::string& key)
{
  return child_env("OSSIA_SPEC_CHILD") == target + " " + key;
}

// In the child: runs the frame, writes its result, and ends the process
[[noreturn]] inline void run_child(const std::function<void(const std::function<void(outcome)>&)>& run)
{
  ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // no dialog on a crash
  const std::filesystem::path file = child_env("OSSIA_SPEC_CHILD_RESULT");
  auto report = [&](outcome o) {
    std::ofstream out{file, std::ios::app | std::ios::binary};
    out << report_line(o);
  };
  try
  {
    run(report);
  }
  catch(const std::exception& e)
  {
    report({"fail", -1, std::string("exception: ") + e.what()});
  }
  catch(...)
  {
    report({"fail", -1, "exception"});
  }
  std::fflush(stdout);
  std::fflush(stderr);
  std::_Exit(0);
}

inline outcome isolated(const std::string& target, const std::string& key, int timeout_s)
{
  std::error_code ec;
  const auto file = std::filesystem::temp_directory_path()
                    / ("ossia_spec_" + std::to_string(::GetCurrentProcessId()) + ".result");
  std::filesystem::remove(file, ec);
  char exe[4096]{};
  ::GetModuleFileNameA(nullptr, exe, sizeof(exe) - 1);
  std::string command = "\"" + std::string(exe) + "\" [spec]";
  // The child inherits the environment
  ::SetEnvironmentVariableA("OSSIA_SPEC_CHILD", (target + " " + key).c_str());
  ::SetEnvironmentVariableA("OSSIA_SPEC_CHILD_RESULT", file.string().c_str());
  STARTUPINFOA si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  std::fflush(stdout);
  const BOOL started = ::CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
  ::SetEnvironmentVariableA("OSSIA_SPEC_CHILD", nullptr);
  ::SetEnvironmentVariableA("OSSIA_SPEC_CHILD_RESULT", nullptr);
  if(!started)
    return {"fail", -1, "CreateProcess failed: " + std::to_string(::GetLastError())};
  const bool hung = ::WaitForSingleObject(pi.hProcess, DWORD(timeout_s) * 1000) != WAIT_OBJECT_0;
  DWORD code = 0;
  if(hung)
  {
    ::TerminateProcess(pi.hProcess, 1);
    ::WaitForSingleObject(pi.hProcess, 5000);
  }
  else
    ::GetExitCodeProcess(pi.hProcess, &code);
  ::CloseHandle(pi.hThread);
  ::CloseHandle(pi.hProcess);
  std::string line;
  {
    std::ifstream in{file, std::ios::binary};
    std::stringstream ss;
    ss << in.rdbuf();
    line = ss.str();
  }
  std::filesystem::remove(file, ec);
  char hex[32];
  std::snprintf(hex, sizeof(hex), "0x%08lx", (unsigned long)code);
  if(auto nl = line.find('\n'); nl != std::string::npos)
  {
    outcome o = read_line(line, nl);
    if(hung)
      add_detail(o, "the process did not end within " + std::to_string(timeout_s) + " s");
    else if(code != 0)
      add_detail(o, "the process ended with the code " + std::string(hex) + " after its result");
    return o;
  }
  if(hung)
    return {"fail", -1, "no result within " + std::to_string(timeout_s) + " s"};
  return {"fail", -1, "the process ended with the code " + std::string(hex) + " and no result"};
}
#else
// Runs `run` in a child process. The child reports its result before it takes
// its sockets down; a child that ends on a signal or does not end is a failure.
inline outcome isolated(const std::function<void(const std::function<void(outcome)>&)>& run, int timeout_s)
{
  int fds[2];
  if(::pipe(fds) != 0)
    return {"fail", -1, "pipe() failed"};
  std::fflush(stdout);
  std::fflush(stderr);
  const pid_t pid = ::fork();
  if(pid == 0)
  {
    ::close(fds[0]);
    ::signal(SIGPIPE, SIG_IGN);
    // a crash of the child is told by its signal, not by the handlers of the test framework
    for(int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGTERM, SIGINT})
      ::signal(sig, SIG_DFL);
    auto report = [&](outcome o) {
      const std::string line = report_line(o);
      (void)!::write(fds[1], line.data(), line.size());
    };
    try
    {
      run(report);
    }
    catch(const std::exception& e)
    {
      report({"fail", -1, std::string("exception: ") + e.what()});
    }
    catch(...)
    {
      report({"fail", -1, "exception"});
    }
    ::close(fds[1]);
    ::_exit(0);
  }
  ::close(fds[1]);
  std::string line;
  const auto end = steady::now() + std::chrono::seconds(timeout_s);
  bool eof = false;
  while(!eof && steady::now() < end)
  {
    pollfd p{fds[0], POLLIN, 0};
    if(::poll(&p, 1, 100) <= 0)
      continue;
    char buf[4096];
    const auto n = ::read(fds[0], buf, sizeof(buf));
    if(n <= 0)
      eof = true;
    else
      line.append(buf, std::size_t(n));
  }
  ::close(fds[0]);
  bool hung = false;
  int status = 0;
  if(!eof)
  {
    hung = true;
    ::kill(pid, SIGKILL);
  }
  ::waitpid(pid, &status, 0);
  if(auto nl = line.find('\n'); nl != std::string::npos)
  {
    outcome o = read_line(line, nl);
    if(hung)
      add_detail(o, "the process did not end within " + std::to_string(timeout_s) + " s after its result");
    else if(WIFSIGNALED(status))
      add_detail(o, "the process ended on signal " + std::to_string(WTERMSIG(status)) + " after its result");
    return o;
  }
  if(hung)
    return {"fail", -1, "no result within " + std::to_string(timeout_s) + " s"};
  if(WIFSIGNALED(status))
    return {"fail", -1, "the process ended on signal " + std::to_string(WTERMSIG(status)) + " before any result"};
  return {"fail", -1, "the process ended with no result"};
}
#endif

inline bool load(const std::filesystem::path& path, rapidjson::Document& doc)
{
  std::ifstream in{path, std::ios::binary};
  if(!in)
    return false;
  std::stringstream ss;
  ss << in.rdbuf();
  const std::string text = ss.str();
  doc.Parse(text.data(), text.size());
  return !doc.HasParseError() && doc.IsObject();
}
}

#if defined(OSSIA_SPEC_FRAMES_JUCE)
// The ossia-juce module: tests/Juce/CMakeLists.txt builds this file again with
// its adapter, for the server frames only
#include "../Juce/JuceSpecAdapter.hpp"
#endif

TEST_CASE("spec: every frame gives the result expected of it", "[spec]")
{
  namespace fs = std::filesystem;
  const char* env_root = std::getenv("OSSIA_SPEC_ROOT");
  const char* env_only = std::getenv("OSSIA_SPEC_ONLY");
  const char* env_results = std::getenv("OSSIA_SPEC_RESULTS");
  const fs::path root = env_root ? env_root : ".";
  const std::string only = env_only ? env_only : "";

  std::vector<fs::path> files;
  for(const char* role : {"server", "client"})
  {
    const fs::path dir = root / "spec" / "frames" / role;
    REQUIRE(fs::is_directory(dir));
    for(auto& e : fs::directory_iterator(dir))
      if(e.path().extension() == ".json")
        files.push_back(e.path());
  }
  std::sort(files.begin(), files.end());
  REQUIRE(!files.empty());

  rapidjson::Document known;
  REQUIRE(spec::load(root / "tests" / "Network" / "SpecFramesKnown.json", known));
  std::set<std::string> frame_names;
  std::ofstream results;
  if(env_results)
    results.open(env_results, std::ios::app);

  int count = 0;
  for(auto& file : files)
  {
    rapidjson::Document frame;
    REQUIRE(spec::load(file, frame));
    const std::string role = spec::str(frame, "role"), id = spec::str(frame, "id");
    const std::string key = role + "/" + id, kind = spec::str(frame, "kind", "rule");
    CHECK(id == file.stem().string());
    CHECK(role == file.parent_path().filename().string());
    frame_names.insert(key);
    if(!only.empty() && key.find(only) == std::string::npos)
      continue;
#if defined(OSSIA_SPEC_FRAMES_JUCE)
    const std::vector<std::string> targets
        = role == "server" ? std::vector<std::string>{"ossia-juce"} : std::vector<std::string>{};
#else
    const std::vector<std::string> targets
        = role == "server" ? std::vector<std::string>{"asio", "classic"} : std::vector<std::string>{"mirror"};
#endif
    for(auto& target : targets)
    {
      const std::function<void(const std::function<void(spec::outcome)>&)> run
          = [&](const std::function<void(spec::outcome)>& report) {
          if(target == "asio")
          {
            spec::asio_adapter a;
            spec::replay_server(frame, a, report);
          }
#if defined(OSSIA_SPEC_FRAMES_JUCE)
          else if(target == "ossia-juce")
            spec::run_juce_frame(frame, report);
#endif
          else if(target == "classic")
          {
            spec::classic_adapter a;
            spec::replay_server(frame, a, report);
          }
          else
          {
            spec::mirror_adapter a;
            spec::replay_client(frame, a, report);
          }
        };
#if defined(_WIN32)
      if(spec::is_child_of(target, key))
        spec::run_child(run);
      if(spec::is_child())
        continue;
      const auto o = spec::isolated(target, key, 60);
#else
      const auto o = spec::isolated(run, 60);
#endif
      count++;
      std::string shown = o.status;
      if(kind == "observation" && (o.status == "pass" || o.status == "fail"))
        shown = o.status == "pass" ? "observed: yes" : "observed: no";
      const std::string detail = (o.step >= 0 ? "step " + std::to_string(o.step + 1) + ": " : "") + o.detail;
      std::printf("spec: %-8s %-52s %-16s %s\n", target.c_str(), key.c_str(), shown.c_str(), detail.c_str());
      if(results)
        results << target << '\t' << key << '\t' << kind << '\t' << shown << '\t' << detail << '\n';
      if(kind == "observation" || o.status == "manual" || o.status == "not applicable"
         || o.status == "not replayed")
        continue;
      if(spec::bundle_by_parameters())
        continue;
      const auto of_target = known.FindMember(target.c_str());
      const bool gap = of_target != known.MemberEnd() && of_target->value.HasMember(key.c_str());
      INFO(target << " " << key << ": " << shown << " " << detail);
      if(gap && std::string(of_target->value[key.c_str()].GetString()).rfind("Intermittent:", 0) == 0)
        continue; // fails on some runs only
      if(gap)
        CHECK(o.status == "fail"); // a known gap that closed: remove it from SpecFramesKnown.json
      else
        CHECK(o.status == "pass");
    }
  }
  std::fflush(stdout);
  REQUIRE(count > 0);

  // every known gap names a frame of its role and says why
  for(auto& target : known.GetObject())
    for(auto& gap : target.value.GetObject())
    {
      INFO(target.name.GetString() << " " << gap.name.GetString());
      CHECK(frame_names.count(gap.name.GetString()) == 1);
      CHECK(gap.value.IsString());
    }
}
