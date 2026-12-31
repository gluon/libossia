// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <algorithm>
#include <deque>
#include <optional>
#include <unordered_map>
#include "oscquery_mirror.hpp"

#include <ossia/detail/thread.hpp>
#include <ossia/network/context_functions.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/common/node_visitor.hpp>
#include <ossia/network/exceptions.hpp>
#include <ossia/network/http/http_client.hpp>
#include <ossia/network/osc/detail/osc.hpp>
#include <ossia/network/osc/detail/osc_receive.hpp>
#include <ossia/network/osc/detail/receiver.hpp>
#include <ossia/network/osc/detail/sender.hpp>
#include <ossia/detail/flat_set.hpp>
#include <ossia/network/base/node_attributes.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/oscquery/detail/attributes.hpp>
#include <ossia/network/oscquery/detail/json_parser.hpp>
#include <ossia/network/oscquery/detail/json_reader_detail.hpp>
#include <ossia/network/oscquery/detail/function_calls.hpp>
#include <ossia/network/oscquery/detail/json_writer.hpp>
#include <ossia/network/oscquery/detail/osc_writer.hpp>
#include <ossia/network/oscquery/detail/outbound_visitor.hpp>
#include <ossia/network/oscquery/detail/value_to_json.hpp>
#include <ossia/network/sockets/websocket_client_beast.hpp>
#include <ossia/network/sockets/websocket_common.hpp>

#include <boost/algorithm/string.hpp>
#include <boost/algorithm/string/erase.hpp>
#include <boost/endian/conversion.hpp>
namespace ossia::oscquery
{
struct http_answer
{
  static constexpr auto reserve_expect = 65536 * 8;
  oscquery_mirror_protocol& self;

  template <typename T, typename S>
  void operator()(T& req, const S& str)
  {
    self.on_WSMessage({}, str);
  }
};

// The answer to /?HOST_INFO
struct http_host_info_answer
{
  static constexpr auto reserve_expect = 4096;
  oscquery_mirror_protocol& self;

  template <typename T, typename S>
  void operator()(T& req, const S& str)
  {
    self.on_host_info_answer(str);
  }
};

// The answer to the reading of the namespace
struct http_namespace_answer
{
  static constexpr auto reserve_expect = 65536 * 8;
  oscquery_mirror_protocol& self;

  template <typename T, typename S>
  void operator()(T& req, const S& str)
  {
    self.on_tree_answered();
    self.on_WSMessage({}, str);
  }
};

// The answer to the reading of an address that changed
struct http_path_answer
{
  static constexpr auto reserve_expect = 65536 * 8;
  oscquery_mirror_protocol& self;
  std::string path;

  template <typename T, typename S>
  void operator()(T& req, const S& str)
  {
    self.on_tree_answered();
    self.on_path_read(path, str);
  }
};

struct http_path_error
{
  oscquery_mirror_protocol& self;
  std::string path;

  template <typename T>
  void operator()(T& req)
  {
    req.close();
    if(req.body_too_large())
      self.on_subtree_too_large(
          path, tree_too_large_error::limit_kind::bytes, max_bytes, 0);
    else if(req.status() == 404)
      self.on_path_gone(path);
  }
  std::size_t max_bytes{};
};

// The namespace could not be read: whoever waits for it knows at once
struct http_namespace_error
{
  oscquery_mirror_protocol& self;

  std::size_t max_bytes{};

  template <typename T>
  void operator()(T& req)
  {
    req.close();
    if(req.body_too_large())
      self.on_namespace_too_large(tree_too_large_error::limit_kind::bytes, max_bytes, 0);
    else
      self.on_namespace_failed(req.status(), req.error());
  }
  // 204 for the tree: there is none to wait for
  template <typename T>
  void no_content(T& req)
  {
    self.on_namespace_failed(req.status(), req.error());
  }
};

struct http_error
{
  template <typename T>
  void operator()(T& req)
  {
    req.close();
  }
};

// The answer to a value read: the value alone, for the address it was asked for
struct http_value_answer
{
  static constexpr auto reserve_expect = 65536;
  oscquery_mirror_protocol& self;
  std::shared_ptr<oscquery_mirror_protocol::value_read> read;

  template <typename T, typename S>
  void operator()(T& req, const S& str)
  {
    self.on_value_read(read, str);
  }
};

// The mirror writes these errors itself, at most one line a second
struct http_value_error
{
  static constexpr bool quiet = true;
  oscquery_mirror_protocol& self;
  std::shared_ptr<oscquery_mirror_protocol::value_read> read;

  template <typename T>
  void operator()(T& req)
  {
    req.close();
    self.on_value_read_failed(read, req.status(), req.error(), req.target());
  }
};

using http_request = ossia::net::http_get_request<http_answer, http_error>;

struct http_client_context
{
  http_client_context() { ossia::net::start_winsock(); }

  std::thread thread;
  boost::asio::io_context context;
  std::shared_ptr<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>> worker;
};

struct oscquery_mirror_protocol::crossing_state
{
  static constexpr std::chrono::milliseconds crossing_window{500};
  static constexpr std::chrono::milliseconds settle_delay{100};

  std::mutex mutex;
  bool alive{true};
  struct sent_value
  {
    std::chrono::steady_clock::time_point time;
    ossia::value value;
  };
  // By address, the last value this client wrote
  std::unordered_map<std::string, sent_value> sent;
  // By address, the reading to come
  std::unordered_map<std::string, std::unique_ptr<boost::asio::steady_timer>> rereads;
  // By address read again once, when its last value came from the server: an
  // answer asked for before is older
  std::unordered_map<std::string, std::chrono::steady_clock::time_point> received;
};
// The reads that follow a LISTEN. Every member under the mutex, but `tracked`.
struct oscquery_mirror_protocol::listen_reads
{
  using clock = std::chrono::steady_clock;
  std::mutex mutex;
  bool alive{true};
  listen_read_mode mode{listen_read_mode::unknown};
  bool sent_any{};
  // Sent on the WebSocket, not answered yet: by address, oldest first, when,
  // and the value the parameter had then
  struct sent_read
  {
    clock::time_point time;
    ossia::value value;
  };
  // (a vector: almost always one read an address; a deque takes 4 KB each,
  // 1.4 GB for a client that follows 342,992 parameters)
  std::unordered_map<std::string, std::vector<sent_read>> waiting;
  std::size_t waiting_count{};
  // Answered, or sent over HTTP, and not applied yet: by address, how many
  std::unordered_map<std::string, int> applying;
  // By address, when a value last came while one of its reads was in one of
  // the two above
  std::unordered_map<std::string, clock::time_point> arrived;
  // By address, when the last read after a LISTEN that was answered was
  // sent: the answer to a value read sent before it is older
  std::unordered_map<std::string, clock::time_point> answered;

  void note_answered(const std::string& address, clock::time_point sent)
  {
    if(answered.size() > 4096)
    {
      const auto now = clock::now();
      std::erase_if(answered, [&](const auto& e) { return now - e.second > std::chrono::seconds(10); });
    }
    auto& t = answered[address];
    t = std::max(t, sent);
  }
  bool answered_since(const std::string& address, clock::time_point t) const
  {
    auto it = answered.find(address);
    return it != answered.end() && it->second > t;
  }
  // By address, when the answer to a read after a LISTEN last changed the
  // value: the first read of a new parameter then gives only a change
  std::unordered_map<std::string, clock::time_point> applied;
  void note_applied(const std::string& address)
  {
    const auto now = clock::now();
    if(applied.size() > 4096)
      std::erase_if(applied, [&](const auto& e) { return now - e.second > std::chrono::seconds(10); });
    applied[address] = now;
  }
  bool applied_within(const std::string& address, clock::duration d) const
  {
    auto it = applied.find(address);
    return it != applied.end() && clock::now() - it->second < d;
  }
  // Addresses in waiting or applying: the path of every value checks it
  // before taking the mutex
  std::atomic<std::size_t> tracked{0};
  std::unique_ptr<boost::asio::steady_timer> timer;
  bool timer_armed{};

  void update_tracked() { tracked = waiting.size() + applying.size(); }

  // A read of address sent at `sent` is applied now, or dropped: whether a
  // value of address came after it was sent
  bool finish(const std::string& address, clock::time_point sent)
  {
    bool overtaken = false;
    if(auto it = arrived.find(address); it != arrived.end())
      overtaken = it->second >= sent;
    if(auto it = applying.find(address); it != applying.end() && --it->second <= 0)
      applying.erase(it);
    if(!waiting.contains(address) && !applying.contains(address))
      arrived.erase(address);
    update_tracked();
    return overtaken;
  }
};

struct oscquery_mirror_protocol::value_read
{
  std::string address;
  std::optional<std::promise<void>> promise;
  // Read again after a crossing: the same value is not a new one
  bool only_if_changed{};
  // When a read of our own was asked: a value this client writes after is
  // newer than the answer
  std::chrono::steady_clock::time_point asked{};
  // When it was put in the queue
  std::chrono::steady_clock::time_point queued{};
  // The first read of a parameter the server just added: its value comes
  // whatever it is, once
  bool first_of_new{};
  // The read that follows a LISTEN, over HTTP
  std::weak_ptr<listen_reads> listen;
  bool listen_done{};
  // Applied only if the parameter still holds this value: the client changed
  // it since the read was sent (a value set and not pushed yet, as a bundle
  // holds it until it is flushed)
  std::optional<ossia::value> unless_changed_from;

  value_read() = default;
  value_read(const value_read&) = delete;
  value_read& operator=(const value_read&) = delete;
  ~value_read() { finish_listen(false); }

  // Whether a value of the address came after the read was asked: its answer
  // is then older and is dropped. answered: it came, and was not
  bool finish_listen(bool answered)
  {
    if(listen_done)
      return false;
    listen_done = true;
    auto st = listen.lock();
    if(!st)
      return false;
    std::lock_guard lock{st->mutex};
    const bool overtaken = st->finish(address, asked);
    if(answered && !overtaken)
      st->note_answered(address, asked);
    return overtaken;
  }

  void fulfil()
  {
    if(promise)
      try
      {
        promise->set_value();
      }
      catch(const std::future_error&)
      {
      }
  }
  void fail(const std::string& why)
  {
    if(promise)
      try
      {
        promise->set_exception(std::make_exception_ptr(ossia::connection_error{why}));
      }
      catch(const std::future_error&)
      {
      }
  }
};

struct oscquery_mirror_protocol::http_queues
{
  std::mutex mutex;
  bool alive{true};

  // Values, HOST_INFO, commands: in order, one at a time. A value read has
  // its read; the others not.
  bool value_busy{};
  struct queued
  {
    std::string target;
    std::shared_ptr<value_read> read;
    bool host_info{};
  };
  std::deque<queued> values;
  std::size_t reads_sent{}, reads_failed{}, reads_cancelled{};
  // By address, the value reads queued or under way
  std::unordered_map<std::string, int> reading;
  void read_done(const std::string& address)
  {
    if(auto it = reading.find(address); it != reading.end() && --it->second <= 0)
      reading.erase(it);
  }

  // The errors of value reads not written yet, and when the last line was
  std::chrono::steady_clock::time_point last_error_line{};
  std::size_t errors_since{};
  std::string first_error;
  std::unique_ptr<boost::asio::steady_timer> error_timer;

  // Paths removed, and when: a value read sent before is not an error
  std::deque<std::pair<std::string, std::chrono::steady_clock::time_point>> removed;
  // Paths added, and when: read once the server has had time to describe them
  std::deque<std::pair<std::string, std::chrono::steady_clock::time_point>> added;
  std::unique_ptr<boost::asio::steady_timer> added_timer;
  // Readings of the tree answered, by path, and when
  std::unordered_map<std::string, std::chrono::steady_clock::time_point> tree_reads;

  // The tree: the reading under way, and those to come
  struct tree_reading
  {
    std::string path;
    bool name_space{};
  };
  std::optional<tree_reading> tree_current;
  // The server answered it; it is under way until its answer is applied
  bool tree_answered{};
  std::deque<tree_reading> tree_pending;
};

namespace
{
// a is the path p or one of its ancestors
bool covers(std::string_view a, std::string_view p)
{
  if(a == "/" || a == p)
    return true;
  return p.size() > a.size() && p.substr(0, a.size()) == a && p[a.size()] == '/';
}
}

/*
auto wait_for(std::future<void>& fut, std::chrono::milliseconds dur)
{
  using clk = std::chrono::high_resolution_clock;
  std::future_status status = std::future_status::deferred;
  while(dur.count() > 0 || !(status == std::future_status::ready))
  {
    auto start = clk::now();
    auto next = start;
    for(int n = 0; n < 1000; n++)
    {
      next = std::chrono::system_clock::now();
    }
    dur -= std::chrono::duration_cast<std::chrono::milliseconds>(next - start);
    status = fut.wait_for(std::chrono::milliseconds(dur / 8));
    start = std::chrono::system_clock::now();
    dur -= std::chrono::duration_cast<std::chrono::milliseconds>(start - next);
  }
  return status;
}
*/

oscquery_mirror_protocol::oscquery_mirror_protocol(
    std::string host, uint16_t local_osc_port, std::string local_osc_address)
    : protocol_base{flags{SupportsMultiplex}}
    , m_queryHost{std::move(host)}
    , m_httpHost{m_queryHost}
    , m_osc_port{local_osc_port}
    , m_osc_address{std::move(local_osc_address)}
    , m_http{std::make_unique<http_client_context>()}
    , m_id{*this, {}}
{
  m_crossing = std::make_shared<crossing_state>();
  m_queues = std::make_shared<http_queues>();
  m_listenReads = std::make_shared<listen_reads>();
  // For HTTP, the host alone, e.g. example.com for ws://example.com:1234, and
  // ::1 for ws://[::1]:1234: an IPv6 address is written between brackets
  const auto url = ossia::net::parse_websocket_uri(m_queryHost);
  m_httpHost = url.host;
  m_queryPort = url.port;
}

void oscquery_mirror_protocol::stop()
{
  cleanup_connections();
}

void oscquery_mirror_protocol::cleanup_connections()
{
  m_oscPending = 0;
  m_oscTarget = 0;
  try
  {
    if(m_oscServer)
      m_oscServer->stop();
  }
  catch(...)
  {
    logger().error("Error when stopping osc server");
  }

  if(query_connected())
  {
    try
    {
      query_stop();
    }
    catch(...)
    {
      logger().error("Error when stopping WS server");
    }
  }

  if(m_wsThread.joinable())
  {
    try
    {
      query_stop();
      m_wsThread.join();
    }
    catch(std::exception& e)
    {
      logger().error("Error when stopping WS thread: {}", e.what());
    }
    catch(...)
    {
      logger().error("Error when stopping WS thread");
    }
  }

  {
    // No request after the connections are gone
    std::lock_guard lock{m_queues->mutex};
    m_queues->alive = false;
    m_queues->values.clear();
    m_queues->reading.clear();
    m_queues->tree_pending.clear();
  }
  {
    // No reading after the connections are gone
    std::lock_guard lock{m_crossing->mutex};
    m_crossing->alive = false;
    for(auto& [address, timer] : m_crossing->rereads)
      timer->cancel();
    m_crossing->rereads.clear();
  }
  {
    // No read after a LISTEN once the connections are gone
    std::lock_guard lock{m_listenReads->mutex};
    auto& st = *m_listenReads;
    st.alive = false;
    if(st.timer)
      st.timer->cancel();
    st.waiting.clear();
    st.waiting_count = 0;
    st.update_tracked();
  }

  try
  {
    m_http->context.stop();
    m_http->worker.reset();
    if(m_http->thread.joinable())
      m_http->thread.join();
  }
  catch(...)
  {
    logger().error("Error when stopping HTTP thread");
  }
  {
    std::lock_guard lock{m_queues->mutex};
    m_queues->error_timer.reset();
    m_queues->added_timer.reset();
    m_queues->added.clear();
  }
  {
    std::lock_guard lock{m_listenReads->mutex};
    m_listenReads->timer.reset();
    m_listenReads->timer_armed = false;
  }
}

void oscquery_mirror_protocol::http_send_message(const std::string& str)
{
  queue_value_request(str);
}

void oscquery_mirror_protocol::http_send_message(const rapidjson::StringBuffer& str)
{
  queue_value_request(str.GetString());
}

void oscquery_mirror_protocol::queue_value_request(std::string target)
{
  {
    std::lock_guard lock{m_queues->mutex};
    if(!m_queues->alive)
      return;
    m_queues->values.push_back({std::move(target), nullptr, false});
  }
  pump_value_queue();
}

void oscquery_mirror_protocol::queue_host_info_request()
{
  m_hostInfoRead.store(false, std::memory_order_release);
  {
    std::lock_guard lock{m_queues->mutex};
    if(!m_queues->alive)
      return;
    // The proposal: HOST_INFO has no value
    m_queues->values.push_back({"/?HOST_INFO", nullptr, true});
  }
  pump_value_queue();
}

void oscquery_mirror_protocol::queue_value_read(
    std::string address, std::optional<std::promise<void>> promise, bool only_if_changed,
    bool after_listen, bool first_of_new, std::optional<ossia::value> unless_changed_from)
{
  auto r = std::make_shared<value_read>();
  r->queued = std::chrono::steady_clock::now();
  r->first_of_new = first_of_new;
  r->unless_changed_from = std::move(unless_changed_from);
  r->promise = std::move(promise);
  // After a LISTEN, the value the client has already is not a new one
  r->only_if_changed = only_if_changed || after_listen;
  if(only_if_changed || after_listen)
    r->asked = std::chrono::steady_clock::now();
  if(after_listen)
  {
    auto st = m_listenReads;
    std::lock_guard lock{st->mutex};
    if(!st->alive)
      return;
    st->applying[address]++;
    st->update_tracked();
    r->listen = st;
    r->address = address;
  }
  std::string target = address + std::string{detail::query_value()};
  r->address = std::move(address);
  {
    std::lock_guard lock{m_queues->mutex};
    if(!m_queues->alive)
      return;
    m_queues->reading[r->address]++;
    m_queues->values.push_back({std::move(target), std::move(r), false});
  }
  pump_value_queue();
}

bool oscquery_mirror_protocol::value_read_pending(const std::string& address)
{
  std::lock_guard lock{m_queues->mutex};
  return m_queues->reading.contains(address);
}

void oscquery_mirror_protocol::pump_value_queue()
{
  auto queues = m_queues;
  http_queues::queued next;
  {
    std::lock_guard lock{queues->mutex};
    if(!queues->alive || queues->value_busy || queues->values.empty())
      return;
    queues->value_busy = true;
    next = std::move(queues->values.front());
    queues->values.pop_front();
    if(next.read)
      queues->reads_sent++;
  }
  // Once the connections are gone (alive false), this is not touched again
  auto finished = [this, weak = std::weak_ptr<http_queues>{queues},
                   read_of = next.read ? next.read->address : std::string{},
                   was_read = bool(next.read)] {
    auto q = weak.lock();
    if(!q)
      return;
    {
      std::lock_guard lock{q->mutex};
      if(!q->alive)
        return;
      q->value_busy = false;
      if(was_read)
        q->read_done(read_of);
    }
    pump_value_queue();
  };
  if(next.read)
  {
    using request = ossia::net::http_get_request<http_value_answer, http_value_error>;
    auto hrq = std::make_shared<request>(
        http_value_answer{*this, next.read}, http_value_error{*this, next.read},
        m_http->context, m_httpHost, next.target);
    hrq->on_finished(std::move(finished));
    hrq->resolve(m_httpHost, m_queryPort);
  }
  else if(next.host_info)
  {
    using request = ossia::net::http_get_request<http_host_info_answer, http_error>;
    auto hrq = std::make_shared<request>(
        http_host_info_answer{*this}, http_error{}, m_http->context, m_httpHost,
        next.target);
    hrq->on_finished(std::move(finished));
    hrq->resolve(m_httpHost, m_queryPort);
  }
  else
  {
    auto hrq = std::make_shared<http_request>(
        http_answer{*this}, http_error{}, m_http->context, m_httpHost, next.target);
    hrq->on_finished(std::move(finished));
    hrq->resolve(m_httpHost, m_queryPort);
  }
}

void oscquery_mirror_protocol::on_value_read(
    const std::shared_ptr<value_read>& r, const std::string& message)
{
  std::shared_ptr<rapidjson::Document> doc;
  try
  {
    doc = json_parser::parse(message);
  }
  catch(...)
  {
  }
  if(!doc || doc->HasParseError())
  {
    r->fail("unreadable value");
    return;
  }
  auto apply = [this, r, doc] {
    try
    {
      // Unpolled, the answers come on the HTTP and WebSocket threads: the
      // first value of a new parameter and the read after its LISTEN decide
      // and apply one at a time, else both give it
      std::unique_lock<std::recursive_mutex> one_at_a_time;
      if(!m_polled && (r->first_of_new || !r->listen.expired()))
        one_at_a_time = std::unique_lock{m_firstValueMutex};
      // The read that follows a LISTEN: a value that came since is newer.
      // Another read: one after a LISTEN, sent after it and answered, is newer
      bool older = false;
      if(r->listen.expired())
      {
        std::lock_guard lock{m_listenReads->mutex};
        older = m_listenReads->answered_since(r->address, r->queued);
        // The value of a new parameter came already, by the read after the
        // LISTEN of what follows it: once is enough
        if(r->first_of_new && m_listenReads->applied_within(r->address, std::chrono::seconds(5)))
          r->only_if_changed = true;
      }
      if(!r->finish_listen(true) && !older)
        apply_value(*r, *doc);
    }
    catch(...)
    {
    }
    r->fulfil();
  };
  // A polled mirror's tree is the polling thread's only
  if(m_polled)
  {
    m_functionQueue.enqueue(std::move(apply));
    if(m_commandCallback)
      m_commandCallback();
  }
  else
    apply();
}

bool oscquery_mirror_protocol::apply_value(const value_read& r, const rapidjson::Value& data)
{
  const rapidjson::Value* obj_value = &data;
  if(obj_value->IsObject())
    if(auto it = obj_value->FindMember("VALUE"); it != obj_value->MemberEnd())
      obj_value = &it->value;

  ossia::net::tree_reading reading{*m_device};
  auto node = ossia::net::find_node(m_device->get_root_node(), r.address);
  if(!node)
  {
    // Removed while the read was on its way
    if(!removed_recently(r.address))
      m_device->on_unhandled_message(r.address, detail::ReadValue(*obj_value));
    return false;
  }
  if(auto addr = node->get_parameter())
  {
    // An answer older than a write of this client would bring back the value
    // the write replaced
    // nor one older than a value the server sent since it was asked
    const bool stale = (r.asked != std::chrono::steady_clock::time_point{}
                        && (written_since(r.address, r.asked)
                            || received_since(r.address, r.asked)))
                       || (r.unless_changed_from && addr->value() != *r.unless_changed_from);
    if(!stale && (!r.only_if_changed || json_parser::value_differs(*addr, *obj_value)))
    {
      json_parser::parse_value(*addr, *obj_value);
      m_device->on_message(*addr);
      return true;
    }
    return false;
  }
  m_device->on_unhandled_message(r.address, detail::ReadValue(*obj_value));
  return false;
}

void oscquery_mirror_protocol::on_value_read_failed(
    const std::shared_ptr<value_read>& r, unsigned int status, const std::string& error,
    const std::string& target)
{
  {
    std::lock_guard lock{m_queues->mutex};
    m_queues->reads_failed++;
  }
  r->fail(error);
  if(status == 404 && removed_recently(r->address))
  {
    logger().debug("HTTP Error: {}: {} (removed meanwhile)", target, error);
    return;
  }
  log_value_read_error(target + ": " + error);
}

void oscquery_mirror_protocol::log_value_read_error(const std::string& what)
{
  using namespace std::chrono;
  auto& q = *m_queues;
  {
    std::lock_guard lock{q.mutex};
    if(!q.alive)
      return;
    const auto now = steady_clock::now();
    if(q.errors_since == 0 && now - q.last_error_line >= seconds(1))
    {
      q.last_error_line = now;
    }
    else
    {
      if(q.errors_since++ == 0)
        q.first_error = what;
      if(!q.error_timer)
      {
        q.error_timer = std::make_unique<boost::asio::steady_timer>(m_http->context);
        q.error_timer->expires_at(q.last_error_line + seconds(1));
        q.error_timer->async_wait(
            [this, weak = std::weak_ptr<http_queues>{m_queues}](
                const boost::system::error_code& ec) {
          if(ec)
            return;
          if(auto q = weak.lock())
            flush_value_read_errors();
        });
      }
      return;
    }
  }
  logger().error("HTTP Error: {}", what);
}

void oscquery_mirror_protocol::flush_value_read_errors()
{
  // On the HTTP thread, from the timer
  std::size_t n{};
  std::string first;
  {
    std::lock_guard lock{m_queues->mutex};
    auto& q = *m_queues;
    if(!q.alive)
      return;
    n = q.errors_since;
    first = std::move(q.first_error);
    q.errors_since = 0;
    q.first_error.clear();
    q.last_error_line = std::chrono::steady_clock::now();
    q.error_timer.reset();
  }
  if(n == 1)
    logger().error("HTTP Error: {}", first);
  else if(n > 1)
    logger().error("HTTP Error: {} value reads failed in the last second; the first: {}", n, first);
}

void oscquery_mirror_protocol::cancel_value_reads(const std::string& path)
{
  std::vector<std::shared_ptr<value_read>> dropped;
  {
    std::lock_guard lock{m_queues->mutex};
    auto& q = *m_queues;
    std::erase_if(q.values, [&](http_queues::queued& e) {
      if(e.read && covers(path, e.read->address))
      {
        q.read_done(e.read->address);
        dropped.push_back(std::move(e.read));
        return true;
      }
      return false;
    });
    q.reads_cancelled += dropped.size();
    const auto now = std::chrono::steady_clock::now();
    while(!q.removed.empty() && now - q.removed.front().second > std::chrono::seconds(10))
      q.removed.pop_front();
    q.removed.emplace_back(path, now);
  }
  for(auto& r : dropped)
    r->fail("removed");
  std::lock_guard lock{m_unfollowedMutex};
  std::erase_if(m_unfollowed, [&](const auto& e) { return covers(path, e.first); });
}

bool oscquery_mirror_protocol::removed_recently(const std::string& address)
{
  std::lock_guard lock{m_queues->mutex};
  const auto now = std::chrono::steady_clock::now();
  for(const auto& [path, when] : m_queues->removed)
    if(now - when <= std::chrono::seconds(10) && covers(path, address))
      return true;
  return false;
}

void oscquery_mirror_protocol::note_tree_read(const std::string& path)
{
  std::lock_guard lock{m_queues->mutex};
  const auto now = std::chrono::steady_clock::now();
  std::erase_if(m_queues->tree_reads, [&](const auto& e) {
    return now - e.second > tree_fresh_window;
  });
  m_queues->tree_reads[path] = now;
}

bool oscquery_mirror_protocol::fresh_from_tree(const std::string& address)
{
  std::lock_guard lock{m_queues->mutex};
  const auto now = std::chrono::steady_clock::now();
  for(const auto& [path, when] : m_queues->tree_reads)
    if(now - when < tree_fresh_window && covers(path, address))
      return true;
  return false;
}

void oscquery_mirror_protocol::read_path(const std::string& path)
{
  queue_tree_reading(path, false);
}

// A node comes back where one was removed, and the client kept what it
// followed there (the node stayed, as a zombie): the server forgot who
// listened when the node went. The client asks again.
void oscquery_mirror_protocol::listen_again(const std::string& path)
{
  if(!m_hasWS)
    return;
  for(const auto& address : m_listening.keys_at_or_under(path))
  {
    auto node = ossia::net::find_node(m_device->get_root_node(), address);
    auto param = node ? node->get_parameter() : nullptr;
    if(param && param->get_access() == ossia::access_mode::SET)
    {
      {
        std::lock_guard lock{m_callsMutex};
        m_callsFollowed.erase(address);
      }
      follow_calls(*param);
      continue;
    }
    ws_send_message(json_writer::listen(address));
    if(param)
      read_after_listen(address, param->value());
  }
}

void oscquery_mirror_protocol::follow_calls(const ossia::net::parameter_base& p)
{
  const auto& address = p.get_node().osc_address();
  const auto listened = m_listening.find(address);
  const bool follow = m_hasWS && m_serverListensCalls && listened && *listened
                      && detail::calls_listened(p).value_or(false);
  {
    std::lock_guard lock{m_callsMutex};
    if(follow == m_callsFollowed.contains(address))
      return;
    if(follow)
      m_callsFollowed.insert(address);
    else
      m_callsFollowed.erase(address);
  }
  if(m_hasWS)
    ws_send_message(follow ? json_writer::listen(address) : json_writer::ignore(address));
}

void oscquery_mirror_protocol::follow_all_calls()
{
  if(!m_device)
    return;
  ossia::net::tree_reading reading{*m_device};
  for(const auto& address : m_listening.keys_at_or_under("/"))
    if(auto node = ossia::net::find_node(m_device->get_root_node(), address))
      if(auto param = node->get_parameter();
         param && param->get_access() == ossia::access_mode::SET)
        follow_calls(*param);
}

void oscquery_mirror_protocol::on_attributeModified(
    ossia::net::node_base& n, const std::string& attribute)
{
  if(attribute != ossia::net::text_listen_calls()
     && attribute != ossia::net::text_access_mode())
    return;
  if(auto param = n.get_parameter())
    if(m_listening.find(n.osc_address()))
      follow_calls(*param);
}

void oscquery_mirror_protocol::note_path_added(std::string path)
{
  {
    std::lock_guard lock{m_queues->mutex};
    if(!m_queues->alive)
      return;
    m_queues->added.emplace_back(std::move(path), std::chrono::steady_clock::now());
  }
  arm_added_timer();
}

void oscquery_mirror_protocol::arm_added_timer()
{
  std::lock_guard lock{m_queues->mutex};
  auto& q = *m_queues;
  if(!q.alive || q.added.empty() || q.added_timer)
    return;
  q.added_timer = std::make_unique<boost::asio::steady_timer>(m_http->context);
  q.added_timer->expires_at(q.added.front().second + added_settle_delay);
  q.added_timer->async_wait(
      [this, weak = std::weak_ptr<http_queues>{m_queues}](
          const boost::system::error_code& ec) {
    if(ec)
      return;
    if(auto q = weak.lock())
      check_added_paths();
  });
}

void oscquery_mirror_protocol::check_added_paths()
{
  // On the HTTP thread, from the timer
  std::vector<std::string> due;
  {
    std::lock_guard lock{m_queues->mutex};
    auto& q = *m_queues;
    if(!q.alive)
      return;
    q.added_timer.reset();
    const auto now = std::chrono::steady_clock::now();
    while(!q.added.empty() && now - q.added.front().second >= added_settle_delay)
    {
      due.push_back(std::move(q.added.front().first));
      q.added.pop_front();
    }
  }
  arm_added_timer();
  if(due.empty())
    return;
  // The tree belongs to the thread that runs the commands; in commands of a
  // few paths each, so that a polled mirror stops between two when a large
  // tree is being added
  constexpr std::size_t per_command = 256;
  for(std::size_t begin = 0; begin < due.size(); begin += per_command)
  {
    const auto end = std::min(due.size(), begin + per_command);
    m_functionQueue.enqueue(
        [this, paths = std::vector<std::string>(
                   std::make_move_iterator(due.begin() + begin),
                   std::make_move_iterator(due.begin() + end))] {
      for(const auto& path : paths)
      {
        auto node = ossia::net::find_node(m_device->get_root_node(), path);
        // Described since, by its server or by a reading of an ancestor
        if(!node || node->get_parameter() || !node->children().empty())
          continue;
        read_path(path);
      }
    });
  }
  if(m_commandCallback)
    m_commandCallback();
}

void oscquery_mirror_protocol::queue_tree_reading(std::string path, bool name_space)
{
  {
    std::lock_guard lock{m_queues->mutex};
    auto& q = *m_queues;
    if(!q.alive)
      return;
    if(name_space)
    {
      q.tree_pending.push_back({std::move(path), true});
    }
    else
    {
      // A reading of it or of an ancestor still to be asked is asked after
      // this change: it covers it
      for(const auto& r : q.tree_pending)
        if(covers(r.path, path))
          return;
      // The reading under way of it or of an ancestor was asked before this
      // change: that reading once more, after it. Not once it is answered:
      // the change came after all it read, and is read alone.
      if(q.tree_current && !q.tree_answered && covers(q.tree_current->path, path))
      {
        q.tree_pending.push_back({q.tree_current->path, false});
        return;
      }
      // Its descendants still to be asked are covered by it
      std::erase_if(q.tree_pending, [&](const http_queues::tree_reading& r) {
        return !r.name_space && covers(path, r.path);
      });
      q.tree_pending.push_back({std::move(path), false});
    }
  }
  pump_tree_queue();
}

void oscquery_mirror_protocol::pump_tree_queue()
{
  auto queues = m_queues;
  http_queues::tree_reading next;
  {
    std::lock_guard lock{queues->mutex};
    if(!queues->alive || queues->tree_current || queues->tree_pending.empty())
      return;
    queues->tree_current = std::move(queues->tree_pending.front());
    queues->tree_answered = false;
    queues->tree_pending.pop_front();
    next = *queues->tree_current;
  }
  on_tree_heard();
  auto finished = [this, weak = std::weak_ptr<http_queues>{queues}] {
    auto q = weak.lock();
    if(!q)
      return;
    {
      std::lock_guard lock{q->mutex};
      if(!q->alive)
        return;
      q->tree_current.reset();
    }
    on_tree_heard();
    pump_tree_queue();
  };
  const std::size_t max_bytes = max_tree_bytes();
  if(next.name_space)
  {
    using request = ossia::net::http_get_request<http_namespace_answer, http_namespace_error>;
    auto hrq = std::make_shared<request>(
        http_namespace_answer{*this}, http_namespace_error{*this, max_bytes},
        m_http->context, m_httpHost, next.path);
    hrq->set_body_limit(max_bytes);
    hrq->on_finished(std::move(finished));
    hrq->on_heard([this] { on_tree_heard(); });
    hrq->resolve(m_httpHost, m_queryPort);
  }
  else
  {
    using request = ossia::net::http_get_request<http_path_answer, http_path_error>;
    auto hrq = std::make_shared<request>(
        http_path_answer{*this, next.path}, http_path_error{*this, next.path, max_bytes},
        m_http->context, m_httpHost, next.path);
    hrq->set_body_limit(max_bytes);
    hrq->on_finished(std::move(finished));
    hrq->on_heard([this] { on_tree_heard(); });
    hrq->resolve(m_httpHost, m_queryPort);
  }
}

void oscquery_mirror_protocol::on_tree_answered()
{
  m_treeHeard.store(0, std::memory_order_relaxed);
  std::lock_guard lock{m_queues->mutex};
  m_queues->tree_answered = true;
}

void oscquery_mirror_protocol::on_tree_heard() noexcept
{
  m_treeHeard.store(
      std::chrono::steady_clock::now().time_since_epoch().count(),
      std::memory_order_relaxed);
}

std::chrono::milliseconds oscquery_mirror_protocol::tree_silence() const noexcept
{
  using clock = std::chrono::steady_clock;
  const auto heard = m_treeHeard.load(std::memory_order_relaxed);
  if(heard == 0)
    return std::chrono::milliseconds{0};
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      clock::now() - clock::time_point{clock::duration{heard}});
}

// A reading applied by a polled mirror, one node per step, on the polling
// thread: the node's own parameter and its children (found or made), then each
// child in turn. A path read again keeps the children the server did not give,
// as zombies, as json_parser::parse_path_added does; the tree read again
// (replace) removes them, one subtree per step, and the parameter of a node
// that has none any more.
struct oscquery_mirror_protocol::tree_job
{
  struct item
  {
    ossia::net::node_base* node{};
    const rapidjson::Value* obj{};
  };
  oscquery_mirror_protocol* owner{};
  std::shared_ptr<rapidjson::Document> doc;
  bool replace{};
  std::vector<item> stack;
  // Subtrees to remove, one node per step, the deepest first
  std::vector<ossia::net::node_base*> removals;
  std::function<void()> done;

  // A node and what is under it removed (PATH_REMOVED, a reading gone)
  static std::shared_ptr<tree_job>
  removal(oscquery_mirror_protocol& owner, ossia::net::node_base& node)
  {
    auto j = std::make_shared<tree_job>();
    j->owner = &owner;
    owner.cancel_value_reads(node.osc_address());
    j->removals.push_back(&node);
    return j;
  }

  static std::shared_ptr<tree_job> start(
      oscquery_mirror_protocol& owner, ossia::net::node_base& root, const std::string& path,
      std::shared_ptr<rapidjson::Document> doc, bool replace)
  {
    auto j = std::make_shared<tree_job>();
    j->owner = &owner;
    j->replace = replace;
    ossia::net::node_base* node = nullptr;
    if(replace)
    {
      // The tree read again: from its FULL_PATH, the root without one
      node = &root;
      auto it = doc->FindMember(detail::attribute_full_path());
      if(it != doc->MemberEnd() && it->value.IsString())
        node = ossia::net::find_node(
            root, std::string_view{it->value.GetString(), it->value.GetStringLength()});
    }
    else if(path == "/")
      node = &root;
    else
    {
      const auto slash = path.rfind('/');
      const std::string parent_path = slash == 0 ? "/" : path.substr(0, slash);
      const std::string name = path.substr(slash + 1);
      if(auto* parent = ossia::net::find_node(root, parent_path))
      {
        node = parent->find_child(name);
        if(!node)
          node = parent->create_child(name);
        else
          ossia::net::set_zombie(*node, false);
      }
      else
        node = &ossia::net::create_node(root, path);
    }
    if(!node)
      return {};
    j->stack.push_back({node, doc.get()});
    j->doc = std::move(doc);
    return j;
  }

  // One node; true while more is left
  bool step()
  {
    if(!removals.empty())
    {
      // The deepest first, as clear_children removes: a leaf of the subtree
      auto* top = removals.back();
      auto* n = top;
      for(;;)
      {
        auto children = n->children();
        if(children.empty())
          break;
        n = children.front().get();
      }
      if(n == top)
        removals.pop_back();
      if(auto* parent = n->get_parent())
        parent->remove_child(*n);
      return !stack.empty() || !removals.empty();
    }
    if(stack.empty())
      return false;
    const item it = stack.back();
    stack.pop_back();
    auto& node = *it.node;
    const auto& obj = *it.obj;
    if(obj.FindMember(detail::attribute_full_path()) != obj.MemberEnd())
      detail::json_parser_impl::readParameter(node, obj);
    else if(replace && node.get_parameter())
      node.remove_parameter();

    std::vector<item> children;
    ossia::flat_set<std::string> given;
    auto contents = obj.FindMember(detail::contents());
    if(contents != obj.MemberEnd() && contents->value.IsObject())
    {
      for(auto c = contents->value.MemberBegin(); c != contents->value.MemberEnd(); ++c)
      {
        std::string name{c->name.GetString(), c->name.GetStringLength()};
        auto* child = node.find_child(name);
        if(!child)
          child = node.create_child(name);
        else
          ossia::net::set_zombie(*child, false);
        given.insert(std::move(name));
        children.push_back({child, &c->value});
      }
    }
    for(auto& child : node.children())
    {
      if(given.find(child->get_name()) == given.end())
      {
        if(replace)
        {
          owner->cancel_value_reads(child->osc_address());
          removals.push_back(child.get());
        }
        else
          ossia::net::set_zombie(*child, true);
      }
    }
    // In their order
    for(auto c = children.rbegin(); c != children.rend(); ++c)
      stack.push_back(*c);
    return !stack.empty() || !removals.empty();
  }
};

bool oscquery_mirror_protocol::run_commands_for(std::chrono::microseconds budget)
{
  const auto end = std::chrono::steady_clock::now() + budget;
  for(;;)
  {
    if(!m_jobs.empty())
    {
      auto job = m_jobs.front();
      while(job->step())
        if(std::chrono::steady_clock::now() >= end)
          return true;
      m_jobs.pop_front();
      if(job->done)
        job->done();
    }
    else
    {
      std::function<void()> cmd;
      if(!m_functionQueue.try_dequeue(cmd))
        return false;
      if(cmd)
        cmd();
    }
    if(std::chrono::steady_clock::now() >= end)
      return !m_jobs.empty() || m_functionQueue.size_approx() > 0;
  }
}

void oscquery_mirror_protocol::on_path_read(
    const std::string& path, const std::string& message)
{
  std::shared_ptr<rapidjson::Document> doc = json_parser::parse(message);
  if(doc->IsNull() || !doc->IsObject())
    return;
  if(const auto leaves = leaves_over_limit(*doc))
    return on_subtree_too_large(
        path, tree_too_large_error::limit_kind::leaves, max_tree_leaves(), leaves);
  note_tree_read(path);
  if(m_polled)
  {
    m_functionQueue.enqueue([this, path, doc = std::move(doc)]() mutable {
      if(auto job = tree_job::start(*this, m_device->get_root_node(), path, std::move(doc), path == "/"))
        m_jobs.push_back(std::move(job));
    });
    if(m_commandCallback)
      m_commandCallback();
    return;
  }
  m_functionQueue.enqueue([this, path, doc = std::move(doc)] {
    auto& root = m_device->get_root_node();
    if(path == "/")
      json_parser::parse_namespace(root, *doc);
    else
      json_parser::parse_path_added(root, path, *doc);
  });
  if(m_commandCallback)
    m_commandCallback();
}

void oscquery_mirror_protocol::on_namespace_failed(
    unsigned int status, const std::string& error)
{
  std::string what = "the tree of " + m_queryHost + " could not be read";
  // A status other than 200 is the reason; after a 200, or before any status,
  // it is what the connection says
  if(status && status != 200)
    what += ": status " + std::to_string(status);
  else if(!error.empty())
    what += ": " + error;
  std::lock_guard lock{m_namespaceMutex};
  try
  {
    m_namespacePromise.set_exception(
        std::make_exception_ptr(ossia::connection_error{what}));
  }
  catch(const std::future_error&)
  {
    // A namespace nobody waits for any more
  }
}

namespace
{
std::string too_large(
    const std::string& tree, tree_too_large_error::limit_kind kind, std::size_t limit,
    std::size_t counted)
{
  if(kind == tree_too_large_error::limit_kind::bytes)
    return tree + " is larger than " + std::to_string(limit) + " bytes";
  return tree + " has " + std::to_string(counted) + " leaves, more than "
         + std::to_string(limit);
}

// The nodes with a TYPE in a tree as the server describes it, its CONTENTS
// within CONTENTS
std::size_t count_leaves(const rapidjson::Value& tree)
{
  std::size_t n = 0;
  std::vector<const rapidjson::Value*> todo{&tree};
  while(!todo.empty())
  {
    const auto* v = todo.back();
    todo.pop_back();
    if(!v->IsObject())
      continue;
    if(v->HasMember("TYPE"))
      ++n;
    const auto contents = v->FindMember("CONTENTS");
    if(contents != v->MemberEnd() && contents->value.IsObject())
      for(auto it = contents->value.MemberBegin(); it != contents->value.MemberEnd(); ++it)
        todo.push_back(&it->value);
  }
  return n;
}
}

tree_too_large_error::tree_too_large_error(
    const std::string& host, limit_kind k, std::size_t lim, std::size_t n)
    : ossia::connection_error{too_large("the tree of " + host, k, lim, n)}
    , kind{k}
    , limit{lim}
    , counted{n}
{
}

tree_too_large_error::~tree_too_large_error() = default;

std::size_t oscquery_mirror_protocol::leaves_over_limit(const rapidjson::Value& tree) const
{
  const std::size_t max = max_tree_leaves();
  if(max == 0)
    return 0;
  const std::size_t n = count_leaves(tree);
  return n > max ? n : 0;
}

void oscquery_mirror_protocol::on_namespace_too_large(
    tree_too_large_error::limit_kind kind, std::size_t limit, std::size_t counted)
{
  ossia::logger().error(
      "{}: not built", too_large("the tree of " + m_queryHost, kind, limit, counted));
  std::lock_guard lock{m_namespaceMutex};
  try
  {
    m_namespacePromise.set_exception(std::make_exception_ptr(
        tree_too_large_error{m_queryHost, kind, limit, counted}));
  }
  catch(const std::future_error&)
  {
    // A namespace nobody waits for any more
  }
}

void oscquery_mirror_protocol::on_subtree_too_large(
    const std::string& path, tree_too_large_error::limit_kind kind, std::size_t limit,
    std::size_t counted)
{
  ossia::logger().error(
      "{}: not built",
      too_large("the tree at " + path + " of " + m_queryHost, kind, limit, counted));
}

void oscquery_mirror_protocol::on_path_gone(const std::string& path)
{
  m_functionQueue.enqueue([this, path] {
    if(auto node = ossia::net::find_node(m_device->get_root_node(), path))
    {
      if(m_zombie_on_remove)
        ossia::net::set_zombie(*node, true);
      else if(m_polled && node->get_parent())
        m_jobs.push_back(tree_job::removal(*this, *node));
      else if(auto parent = node->get_parent())
      {
        cancel_value_reads(path);
        parent->remove_child(*node);
      }
    }
  });
  if(m_commandCallback)
    m_commandCallback();
}

void oscquery_mirror_protocol::ws_send_message(const std::string& str)
{
  if(m_hasWS)
    m_websocketClient->send_message(str);
}

void oscquery_mirror_protocol::ws_send_message(const rapidjson::StringBuffer& str)
{
  if(m_hasWS)
    m_websocketClient->send_message(str);
}

void oscquery_mirror_protocol::ws_send_binary_message(const std::string& str)
{
  if(m_hasWS)
    m_websocketClient->send_binary_message(str);
}

bool oscquery_mirror_protocol::query_connected()
{
  if(m_hasWS)
    return m_websocketClient->connected();
  return true;
}

void oscquery_mirror_protocol::query_stop()
{
  if(m_hasWS)
  {
    m_hasWS = false;
    m_websocketClient->stop();
  }
}

oscquery_mirror_protocol::~oscquery_mirror_protocol()
{
  stop();
}

bool oscquery_mirror_protocol::pull(net::parameter_base& address)
{
#if defined(OSSIA_BENCHMARK)
  auto t1 = std::chrono::high_resolution_clock::now();
#endif
  auto fut = pull_async(address);
  auto status = fut.wait_for(std::chrono::milliseconds(3000));
  bool ok = status == std::future_status::ready;
  if(ok)
    try
    {
      fut.get();
    }
    catch(...)
    {
      // The read failed, or the node was removed
      ok = false;
    }

#if defined(OSSIA_BENCHMARK)
  auto t2 = std::chrono::high_resolution_clock::now();
  ossia::logger().info(
      "Time taken: {}",
      std::chrono::duration_cast<std::chrono::microseconds>(t2 - t1).count());
#endif
  return ok;
}

std::future<void> oscquery_mirror_protocol::pull_async(net::parameter_base& address)
{
  std::promise<void> promise;
  auto fut = promise.get_future();
  queue_value_read(address.get_node().osc_address(), std::move(promise), false);
  return fut;
}

void oscquery_mirror_protocol::request(net::parameter_base& address)
{
  queue_value_read(address.get_node().osc_address(), std::nullopt, false);
}

void oscquery_mirror_protocol::set_feedback(bool b)
{
  m_feedback = b;
}

bool oscquery_mirror_protocol::push(
    const net::parameter_base& addr, const ossia::value& v)
{
  if(!m_feedback)
    return false;

  if(addr.get_access() == ossia::access_mode::GET)
    return false;

  auto val = bound_value(addr, v);
  if(val.valid())
  {
    // Push to server
    auto critical = addr.get_critical();
    const auto& osc_addr = addr.get_node().osc_address();
    // Before it leaves: the server's value may come back before this returns.
    // A call is no value: nothing crosses it, and nothing is read back.
    if(!detail::is_function(addr))
    {
      record_sent(osc_addr, val);
      reread_if_crossed(addr, v);
    }
    if((!critical || !m_hasWS) && osc_udp_ready())
    {
      if(m_logger.outbound_logger)
      {
        m_logger.outbound_logger->info("Out: {} {}", osc_addr, val);
      }
      const auto msg = osc_writer::to_message(addr, val);
      osc_udp_send(msg.data(), msg.size());
    }
    else if(m_hasWS)
    {
      if(m_logger.outbound_logger)
      {
        m_logger.outbound_logger->info("Out: {} {}", osc_addr, val);
      }
      ws_send_binary_message(osc_writer::to_message(addr, val));
    }

    if(m_logger.outbound_listened_logger)
      m_logger.outbound_listened_logger->info("Out: {0}", osc_addr, val);
    return true;
  }
  return false;
}

bool oscquery_mirror_protocol::echo_incoming_message(
    const ossia::net::message_origin_identifier& id,
    const ossia::net::parameter_base& addr, const value& val)
{
  if(!m_feedback)
    return false;

  if(&id.protocol == this && id.identifier == (uintptr_t)this->m_websocketClient.get())
    return true;

  auto critical = addr.get_critical();
  if((!critical || !m_hasWS) && osc_udp_ready())
  {
    if(m_logger.outbound_logger)
    {
      m_logger.outbound_logger->info("Out: {} {}", addr.get_node().osc_address(), val);
    }
    const auto msg = osc_writer::to_message(addr, val);
    osc_udp_send(msg.data(), msg.size());
    return true;
  }
  else if(m_hasWS)
  {
    if(m_logger.outbound_logger)
    {
      m_logger.outbound_logger->info("Out: {} {}", addr.get_node().osc_address(), val);
    }
    ws_send_binary_message(osc_writer::to_message(addr, val));
    return true;
  }
  return false;
}

bool oscquery_mirror_protocol::push_raw(const net::full_parameter_data& addr)
{
  if(!m_feedback)
    return false;

  if(addr.get_access() == ossia::access_mode::GET)
    return false;

  auto val = bound_value(addr, addr.value());
  if(val.valid())
  {
    // Push to server
    auto critical = addr.get_critical();
    if((!critical || !m_hasWS) && osc_udp_ready())
    {
      if(m_logger.outbound_logger)
      {
        m_logger.outbound_logger->info("Out: {} {}", addr.address, val);
      }
      const auto msg = osc_writer::to_message(addr, val);
      osc_udp_send(msg.data(), msg.size());
    }
    else if(m_hasWS)
    {
      if(m_logger.outbound_logger)
      {
        m_logger.outbound_logger->info("Out: {} {}", addr.address, val);
      }
      ws_send_binary_message(osc_writer::to_message(addr, val));
    }
    return true;
  }
  return false;
}

namespace
{
// OSC bundles built from messages already encoded. Over UDP a bundle stays
// under a usual Ethernet MTU: the messages are split into several bundles,
// and a message too large for a bundle of its own goes alone. Over the
// WebSocket, which has no such limit, all the messages make one bundle.
constexpr std::size_t osc_bundle_header_size = 16; // "#bundle\0" and the time tag
constexpr std::size_t osc_udp_bundle_limit = 1400;

void append_osc_bundle_element(std::string& bundle, const std::string& message)
{
  const uint32_t size = boost::endian::native_to_big(static_cast<uint32_t>(message.size()));
  bundle.append(reinterpret_cast<const char*>(&size), 4);
  bundle.append(message);
}

std::string make_osc_bundle(const std::vector<std::string>& messages)
{
  std::string bundle;
  std::size_t size = osc_bundle_header_size;
  for(const auto& m : messages)
    size += 4 + m.size();
  bundle.reserve(size);
  bundle.append("#bundle\0", 8);
  // time tag 1: immediately
  static constexpr char immediately[8] = {0, 0, 0, 0, 0, 0, 0, 1};
  bundle.append(immediately, 8);
  for(const auto& m : messages)
    append_osc_bundle_element(bundle, m);
  return bundle;
}

// Calls send(data, size) once per datagram.
template <typename Send>
void split_osc_bundles(const std::vector<std::string>& messages, Send&& send)
{
  std::vector<std::string> group;
  std::size_t size = osc_bundle_header_size;
  auto flush = [&] {
    if(group.size() == 1)
      send(group.front().data(), group.front().size());
    else if(!group.empty())
    {
      const auto bundle = make_osc_bundle(group);
      send(bundle.data(), bundle.size());
    }
    group.clear();
    size = osc_bundle_header_size;
  };
  for(const auto& m : messages)
  {
    if(!group.empty() && size + 4 + m.size() > osc_udp_bundle_limit)
      flush();
    group.push_back(m);
    size += 4 + m.size();
  }
  flush();
}

const ossia::net::parameter_base& bundle_parameter(const ossia::net::parameter_base* p)
{
  return *p;
}
const ossia::net::full_parameter_data& bundle_parameter(const ossia::net::full_parameter_data& p)
{
  return p;
}
const ossia::net::parameter_base& bundle_parameter(const ossia::bundle_element& e)
{
  return *e.parameter;
}

// The value sent: the parameter's current one, or the one of the element,
// so that a parameter may appear several times with different values.
ossia::value bundle_value(const ossia::net::parameter_base* p)
{
  return p->value();
}
ossia::value bundle_value(const ossia::net::full_parameter_data& p)
{
  return p.value();
}
const ossia::value& bundle_value(const ossia::bundle_element& e)
{
  return e.values;
}
}

template <typename Parameters>
bool oscquery_mirror_protocol::push_bundle_impl(const Parameters& parameters, bool bounded)
{
  if(!m_feedback)
    return false;

  // Same routing as push: UDP unless the parameter is critical and the
  // WebSocket is up.
  std::vector<std::string> udp, ws;
  for(const auto& p : parameters)
  {
    const auto& param = bundle_parameter(p);
    if(param.get_access() == ossia::access_mode::GET)
      continue;
    ossia::value val = bounded ? ossia::value(bundle_value(p)) : bound_value(param, bundle_value(p));
    if(!val.valid())
      continue;
    const bool critical = param.get_critical();
    if((!critical || !m_hasWS) && osc_udp_ready())
      udp.push_back(osc_writer::to_message(param, val));
    else if(m_hasWS)
      ws.push_back(osc_writer::to_message(param, val));
    else
      continue;
    if(detail::is_function(param))
      continue;
    if constexpr(requires { param.get_node(); })
    {
      const auto& address = param.get_node().osc_address();
      record_sent(address, val);
      reread_if_crossed(param, val);
    }
    else
      record_sent(param.address, val);
  }

  if(!udp.empty())
  {
    split_osc_bundles(udp, [this](const char* data, std::size_t size) {
      osc_udp_send(data, size);
    });
  }
  if(!ws.empty())
    ws_send_binary_message(ws.size() == 1 ? ws.front() : make_osc_bundle(ws));

  if(m_logger.outbound_logger && (!udp.empty() || !ws.empty()))
    m_logger.outbound_logger->info("Out: bundle of {} messages", udp.size() + ws.size());

  return !udp.empty() || !ws.empty();
}

bool oscquery_mirror_protocol::push_bundle(
    const std::vector<const ossia::net::parameter_base*>& addresses)
{
  return push_bundle_impl(addresses);
}

bool oscquery_mirror_protocol::push_raw_bundle(
    const std::vector<ossia::net::full_parameter_data>& addresses)
{
  return push_bundle_impl(addresses);
}

bool oscquery_mirror_protocol::push_bundle(std::span<ossia::bundle_element> elements)
{
  return push_bundle_impl(elements);
}

bool oscquery_mirror_protocol::push_bundle_bounded(std::span<ossia::bundle_element> elements)
{
  return push_bundle_impl(elements, true);
}

bool oscquery_mirror_protocol::observe(net::parameter_base& address, bool enable)
{
  if(enable)
  {
    auto str = address.get_node().osc_address();

    m_listening.insert(std::make_pair(str, &address));
    // What can only be written has no value to listen to
    if(address.get_access() == ossia::access_mode::SET)
    {
      follow_calls(address);
    }
    else if(m_hasWS)
    {
      ws_send_message(json_writer::listen(str));
      // A value the server changes before it applies the LISTEN is not sent:
      // read it again behind the LISTEN
      read_after_listen(str, address.value());
    }
  }
  else
  {
    const auto& str = address.get_node().osc_address();

    m_listening.erase(str);
    if(address.get_access() == ossia::access_mode::SET)
      follow_calls(address);
    else if(m_hasWS)
      ws_send_message(json_writer::ignore(str));
  }
  return true;
}

bool oscquery_mirror_protocol::observe_quietly(net::parameter_base& address, bool enable)
{
  if(enable)
    m_listening.insert(std::make_pair(address.get_node().osc_address(), &address));
  else
    m_listening.erase(address.get_node().osc_address());

  return true;
}

bool oscquery_mirror_protocol::update(net::node_base& b)
{
  auto fut = update_async(b);
  if(fut.wait_for(std::chrono::seconds(3)) != std::future_status::ready)
    return false;
  try
  {
    fut.get();
    return true;
  }
  catch(...)
  {
    // The namespace could not be read
    return false;
  }
}

std::future<void> oscquery_mirror_protocol::update_async(net::node_base& b)
{
  std::future<void> fut;
  {
    std::lock_guard lock{m_namespaceMutex};
    m_namespacePromise = std::promise<void>{};
    fut = m_namespacePromise.get_future();
  }
  queue_tree_reading(b.osc_address(), true);
  return fut;
}

void oscquery_mirror_protocol::on_nodeRenamed(
    const net::node_base& n, std::string oldname)
try
{
  // Normally, the only reason this function could be called
  // is because of a path_renamed oscquery message
  {
    // Local listening
    auto old_addr = n.osc_address();
    auto it = old_addr.find_last_of('/');
    old_addr.resize(it + 1);
    old_addr += oldname;
    const std::string new_addr = n.osc_address();
    m_listening.rename(old_addr, new_addr);
    // The server renames what it knows of its clients the same way
    std::lock_guard lock{m_callsMutex};
    std::set<std::string, std::less<>> followed;
    for(auto& address : m_callsFollowed)
    {
      const bool renamed = address == old_addr || address.starts_with(old_addr + "/");
      followed.insert(renamed ? new_addr + address.substr(old_addr.size()) : address);
    }
    m_callsFollowed = std::move(followed);
  }
}
catch(const std::exception& e)
{
  logger().error("oscquery_mirror_protocol::on_nodeRenamed: {}", e.what());
}
catch(...)
{
  logger().error("oscquery_mirror_protocol::on_nodeRenamed: error.");
}

void oscquery_mirror_protocol::set_device(net::device_base& dev)
{
  if(m_device)
  {
    auto& old = *m_device;
    old.on_node_renamed.disconnect<&oscquery_mirror_protocol::on_nodeRenamed>(this);
    old.on_attribute_modified
        .disconnect<&oscquery_mirror_protocol::on_attributeModified>(this);

    ossia::net::visit_parameters(
        old.get_root_node(),
        [&](ossia::net::node_base& n, ossia::net::parameter_base& p) {
      if(p.callback_count() > 0)
        observe(p, false);
        });
  }

  m_device = &dev;

  init();

  m_device->on_node_renamed.connect<&oscquery_mirror_protocol::on_nodeRenamed>(this);
  m_device->on_attribute_modified
      .connect<&oscquery_mirror_protocol::on_attributeModified>(this);
  ossia::net::visit_parameters(
      dev.get_root_node(), [&](ossia::net::node_base& n, ossia::net::parameter_base& p) {
        if(p.callback_count() > 0)
          observe(p, true);
      });
}

void oscquery_mirror_protocol::run_commands()
{
  // Everything waiting, the readings of a polled mirror whole
  while(run_commands_for(std::chrono::hours(1)))
    ;
}

void oscquery_mirror_protocol::set_command_callback(std::function<void()> cb)
{
  m_commandCallback = std::move(cb);
}

void oscquery_mirror_protocol::request_remove_node(net::node_base& self)
{
  if(auto parent = self.get_parent())
  {
    std::string req;
    req.reserve(64);
    req = parent->osc_address();
    req += '?';
    req += detail::remove_node();
    req += '=';
    req += self.get_name();

    http_send_message(std::move(req));
  }
}

void oscquery_mirror_protocol::request_rename_node(
    net::node_base& node, const std::string& new_name)
{
  std::string req;
  req.reserve(64);
  req = node.osc_address();
  req += '?';
  req += detail::rename_node();
  req += '=';
  req += new_name;

  http_send_message(std::move(req));
}

host_info oscquery_mirror_protocol::get_host_info() const noexcept
{
  std::lock_guard lock{m_host_info_mutex};
  return m_host_info;
}

void oscquery_mirror_protocol::osc_udp_send(const char* data, std::size_t size)
{
  const uint64_t target = m_oscTarget.load();
  if(!target || !m_oscServer)
    return;
  try
  {
    m_oscServer->send_to(
        oscpack::IpEndpointName(
            (unsigned long)((target >> 16) & 0xFFFFFFFFul), int(target & 0xFFFF)),
        data, size);
  }
  catch(...)
  {
  }
}

void oscquery_mirror_protocol::connect()
{
  init();
}

void oscquery_mirror_protocol::init()
{
  if(!m_queues->alive)
    m_queues = std::make_shared<http_queues>();
  if(!m_listenReads->alive)
    m_listenReads = std::make_shared<listen_reads>();
  // Connected again after stop(): the crossings are followed anew, and the
  // context of the HTTP requests, stopped, runs again
  if(!m_crossing->alive)
    m_crossing = std::make_shared<crossing_state>();
  m_http->context.restart();
  // One socket for OSC: bound here, it receives the values of the server and
  // sends those of the client
  m_oscPending = 0;
  m_oscTarget = 0;
  m_serverListensCalls = false;
  {
    std::lock_guard lock{m_callsMutex};
    m_callsFollowed.clear();
  }
  m_oscServer = std::make_unique<osc::receiver>(
      m_osc_address, m_osc_port,
      [this](const oscpack::ReceivedMessage& m, const oscpack::IpEndpointName& ip) {
    this->on_OSCMessage(m, ip);
      });
  m_osc_bound_port = m_oscServer->port();

  m_websocketClient = std::make_unique<ossia::net::websocket_client_beast>(
      ossia::net::ws_client_message_handler{[this](
          const ossia::net::ws_connection_handle& hdl, ossia::net::ws_opcode op,
          std::string& msg) {
    switch(op)
    {
      case ossia::net::ws_opcode::text:
        this->on_WSMessage(hdl, msg);
        break;
      case ossia::net::ws_opcode::binary:
        this->on_BinaryWSMessage(hdl, msg);
        break;
      default:
        break;
    }
  }});
  m_id.identifier = (uintptr_t)m_websocketClient.get();

  m_websocketClient->on_close.connect<&oscquery_mirror_protocol::on_ws_disconnected>(
      *this);
  m_websocketClient->on_fail.connect<&oscquery_mirror_protocol::on_ws_disconnected>(
      *this);

  m_websocketClient->on_open.connect(this->on_connection_open);
  m_websocketClient->on_close.connect(this->on_connection_closed);
  m_websocketClient->on_fail.connect(this->on_connection_failure);

  start_http();

  m_hasWS = true;
  std::atomic_bool started{false};
  m_wsThread = std::thread([this, &started] {
    ossia::set_thread_name("ossia oscq ws");
    try
    {
      started = true;
      m_websocketClient->connect_and_run(m_queryHost);
    }
    catch(...)
    {
      // Websocket does not connect, so let's try http requests
      // m_websocketClient.reset(); // TODO unsafe non-atomic access
    }
    m_hasWS = false;

    // m_websocketClient.reset(); TODO
  });

  while(!started)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  int n = 0;
  while(!query_connected())
  {
    n++;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if(n > 1500)
    {
      cleanup_connections();
      throw ossia::connection_error{
          "oscquery_mirror_protocol::oscquery_mirror_protocol: "
          "Could not connect to "
          + m_queryHost};
    }
  }

  queue_host_info_request();
  m_oscServer->run();
}

void oscquery_mirror_protocol::start_http()
{
  m_http->worker = std::make_shared<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>>(m_http->context.get_executor());
  m_http->thread = std::thread([this] {
    ossia::set_thread_name("ossia oscq http");
    m_http->context.run();
  });
}

void oscquery_mirror_protocol::request_add_node(
    net::node_base& parent, const net::parameter_data& dat)
{
  std::string req;
  req.reserve(64);
  req += parent.osc_address();
  req += '?';
  req += detail::add_node();
  req += '=';
  req += dat.name;

  // TODO the other attributes
  http_send_message(std::move(req));
}

void oscquery_mirror_protocol::record_sent(
    const std::string& address, const ossia::value& v)
{
  std::lock_guard lock{m_crossing->mutex};
  m_crossing->sent.insert_or_assign(
      address, crossing_state::sent_value{std::chrono::steady_clock::now(), v});
}

// A value that is not the one the parameter holds: the application set it,
// and a value of the server was applied before it left. The server sent that
// one before it gets this one, so the two crossed, though no write was
// recorded when the server's came: read again as for any crossing, unless
// the server answers it first. After record_sent(): a value of the server
// that comes once the write is recorded is checked then.
void oscquery_mirror_protocol::reread_if_crossed(
    const ossia::net::parameter_base& param, const ossia::value& sent)
{
  if(param.value() == sent)
    return;
  std::lock_guard lock{m_crossing->mutex};
  if(m_crossing->alive && m_device)
    arm_reread(param.get_node().osc_address(), std::chrono::steady_clock::now());
}

bool oscquery_mirror_protocol::written_since(
    const std::string& address, std::chrono::steady_clock::time_point t)
{
  std::lock_guard lock{m_crossing->mutex};
  auto it = m_crossing->sent.find(address);
  return it != m_crossing->sent.end() && it->second.time > t;
}

bool oscquery_mirror_protocol::written_recently(const std::string& address)
{
  std::lock_guard lock{m_crossing->mutex};
  auto it = m_crossing->sent.find(address);
  return it != m_crossing->sent.end()
         && std::chrono::steady_clock::now() - it->second.time
                <= crossing_state::crossing_window;
}

void oscquery_mirror_protocol::note_received(std::string_view address)
{
  std::lock_guard lock{m_crossing->mutex};
  // Only where a crossing was read again: the other addresses have no
  // answer on its way that a value could overtake
  if(m_crossing->rereads.empty())
    return;
  std::string a{address};
  if(m_crossing->rereads.contains(a))
    m_crossing->received[std::move(a)] = std::chrono::steady_clock::now();
}

bool oscquery_mirror_protocol::received_since(
    const std::string& address, std::chrono::steady_clock::time_point t)
{
  std::lock_guard lock{m_crossing->mutex};
  auto it = m_crossing->received.find(address);
  return it != m_crossing->received.end() && it->second > t;
}

void oscquery_mirror_protocol::check_crossing(std::string_view address)
{
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard lock{m_crossing->mutex};
  if(!m_crossing->alive || !m_device)
    return;
  auto it = m_crossing->sent.find(std::string(address));
  if(it == m_crossing->sent.end() || now - it->second.time > crossing_state::crossing_window)
    return;
  ossia::net::tree_reading reading{*m_device};
  auto node = ossia::net::find_node(m_device->get_root_node(), address);
  auto param = node ? node->get_parameter() : nullptr;
  if(!param || detail::is_function(*param) || param->value() == it->second.value)
    return;

  // The server's value crossed ours: what it holds now is read again once
  // the values that cross have arrived
  arm_reread(std::string(address), now);
}

// With the mutex of m_crossing held
void oscquery_mirror_protocol::arm_reread(
    const std::string& address, std::chrono::steady_clock::time_point now)
{
  auto& timer = m_crossing->rereads[address];
  if(!timer)
    timer = std::make_unique<boost::asio::steady_timer>(m_http->context);
  timer->expires_after(crossing_state::settle_delay);
  timer->async_wait([this, weak = std::weak_ptr<crossing_state>{m_crossing},
                     path = address, asked = now](const boost::system::error_code& ec) {
    if(ec)
      return;
    auto st = weak.lock();
    if(!st)
      return;
    std::lock_guard lock{st->mutex};
    if(!st->alive || !m_device)
      return;
    // A write of ours since: the server takes it after
    auto sent = st->sent.find(path);
    if(sent != st->sent.end() && sent->second.time > asked)
      return;
    ossia::net::tree_reading reading{*m_device};
    auto node = ossia::net::find_node(m_device->get_root_node(), path);
    if(auto param = node ? node->get_parameter() : nullptr)
    {
      queue_value_read(param->get_node().osc_address(), std::nullopt, true);
    }
  });
}

void oscquery_mirror_protocol::on_OSCMessage(
    const oscpack::ReceivedMessage& m, const oscpack::IpEndpointName& ip)
{
#if defined(OSSIA_BENCHMARK)
  auto t1 = std::chrono::high_resolution_clock::now();
#endif

  // Before it is applied: a read answered meanwhile is older
  listen_value_arrived(m.AddressPattern());
  note_received(m.AddressPattern());
  // A polled mirror's tree is the polling thread's only: the value is
  // applied there, and its callbacks called there (ossia.client's outlets,
  // on Max's main thread, not on the thread of this socket). In the order
  // it came, behind what the queue holds already.
  if(m_polled)
  {
    m_functionQueue.enqueue(
        [this, packet = std::string(m.data(), m.size())] {
      try
      {
        const oscpack::ReceivedPacket p{packet.data(), packet.size()};
        const oscpack::ReceivedMessage m{p};
        ossia::net::on_input_message<true>(
            m.AddressPattern(), ossia::net::osc_message_applier{m_id, m}, m_listening,
            *m_device, m_logger);
        check_crossing(m.AddressPattern());
      }
      catch(...)
      {
      }
    });
    if(m_commandCallback)
      m_commandCallback();
    return;
  }
  ossia::net::on_input_message<true>(
      m.AddressPattern(), ossia::net::osc_message_applier{m_id, m}, m_listening,
      *m_device, m_logger);
  check_crossing(m.AddressPattern());

#if defined(OSSIA_BENCHMARK)
  auto t2 = std::chrono::high_resolution_clock::now();
  ossia::logger().info(
      "on_OSCMessage : Time taken: {}",
      std::chrono::duration_cast<std::chrono::microseconds>(t2 - t1).count());
#endif
}

// The address alone of a URL, an address:port or an address: 192.0.2.1 for
// ws://192.0.2.1:1234, ::1 for ws://[::1]:1234, [::1]:1234, [::1] or ::1
std::string to_ip(std::string uri)
{
  uri = boost::algorithm::ierase_first_copy(uri, "http://");
  uri = boost::algorithm::ierase_first_copy(uri, "https://");
  uri = boost::algorithm::ierase_first_copy(uri, "ws://");
  uri = boost::algorithm::ierase_first_copy(uri, "wss://");
  if(auto path = uri.find('/'); path != std::string::npos)
    uri.erase(path);

  if(!uri.empty() && uri.front() == '[')
  {
    auto close = uri.find(']');
    return close == std::string::npos ? uri.substr(1) : uri.substr(1, close - 1);
  }
  // An IPv6 address without brackets has no port
  if(std::count(uri.begin(), uri.end(), ':') == 1)
    uri.erase(uri.find(':'));

  return uri;
}

void oscquery_mirror_protocol::on_host_info_answer(const std::string& message)
{
  try
  {
    const auto data = json_parser::parse(message);
    // Every member of HOST_INFO is optional: an object is enough
    if(data->IsObject())
      on_host_info(*data);
    if(m_logger.inbound_logger)
      m_logger.inbound_logger->info("HOST_INFO: {}", message);
  }
  catch(std::exception& e)
  {
    if(m_logger.inbound_logger)
      m_logger.inbound_logger->warn("Error while parsing: {} ==> {}", e.what(), message);
  }
}

void oscquery_mirror_protocol::on_host_info(const rapidjson::Value& data)
{
  // TODO oscquery_mirror should actually take a host_info
  // as argument - or we should provide a factory function.
  auto info = json_parser::parse_host_info(data);
  // The ip of the OSC server on the server
  if(!info.osc_ip)
    info.osc_ip = m_queryHost;
  if(!info.osc_port)
    info.osc_port = std::stoi(m_queryPort);
  {
    std::lock_guard lock{m_host_info_mutex};
    m_host_info = info;
  }
  m_hostInfoRead.store(true, std::memory_order_release);
  // From here on, the copy: get_host_info() reads m_host_info on other threads
  const auto declares = [&info](std::string_view extension) {
    auto it = info.extensions.find(extension);
    return it != info.extensions.end() && it->second;
  };
  // Its name, to a server that takes it
  if(declares("CLIENT_NAME") && m_device)
  {
    rapidjson::StringBuffer buf;
    rapidjson::Writer<rapidjson::StringBuffer> wr{buf};
    wr.StartObject();
    wr.Key("COMMAND");
    wr.String("CLIENT_NAME");
    wr.Key("DATA");
    wr.String(
        m_clientName.empty() ? m_device->get_name().c_str() : m_clientName.c_str());
    wr.EndObject();
    ws_send_message(std::string(buf.GetString(), buf.GetSize()));
  }
  if(declares("LISTEN_CALLS"))
  {
    m_serverListensCalls = true;
    // The tree of a polled mirror is its thread's
    if(m_polled)
    {
      m_functionQueue.enqueue([this] { follow_all_calls(); });
      if(m_commandCallback)
        m_commandCallback();
    }
    else
      follow_all_calls();
  }
  // The UDP sockets of OSC are IPv4 only: with a server at an IPv6
  // address, the values go over the WebSocket, both ways (without
  // START_OSC_STREAMING, the server sends them there). A server that names
  // no OSC_TRANSPORT takes OSC over UDP, the default of the proposal.
  const auto osc_ip = to_ip(*info.osc_ip);
  if(info.osc_transport.value_or(host_info::UDP) == host_info::UDP
     && osc_ip.find(':') == std::string::npos)
  {
    // The values of the client leave from the socket that receives
    // those of the server: one port, declared for both directions
    const oscpack::IpEndpointName target{osc_ip.c_str(), *info.osc_port};
    if(target.address != 0 && target.port > 0 && target.port < 65536)
    {
      if(declares("OSC_STREAMING"))
      {
        ws_send_message(
            json_writer::start_osc_streaming(m_oscServer->port(), m_oscServer->port()));
      }
      const uint64_t udp = (uint64_t(1) << 48)
                           | (uint64_t(target.address & 0xFFFFFFFFul) << 16)
                           | uint64_t(target.port);
      // The values written so far went over the WebSocket, and some may
      // still wait there: a value sent over UDP at once would reach the
      // server before them. UDP starts once they have left.
      m_oscPending = udp;
      if(m_hasWS && m_websocketClient)
        m_websocketClient->after_pending_writes([this, udp] { start_udp(udp); });
      else
        start_udp(udp);
    }
  }
}

void oscquery_mirror_protocol::start_udp(uint64_t target) noexcept
{
  // Unless the connection was closed or made again since
  if(m_oscPending.compare_exchange_strong(target, 0))
    m_oscTarget = target;
}

bool oscquery_mirror_protocol::on_WSMessage(
    oscquery_mirror_protocol::connection_handler, const std::string& message)
{
#if defined(OSSIA_BENCHMARK)
  auto t1 = std::chrono::high_resolution_clock::now();
#endif
  try
  {
    std::shared_ptr<rapidjson::Document> data = json_parser::parse(message);
    if(data->IsNull())
    {
      if(m_logger.inbound_logger)
        m_logger.inbound_logger->warn("Invalid WS message received: {}", message);
      return false;
    }
    if(!data->IsObject())
    {
      // An array, a bare value: nothing a server sends a client
    }
    else if(on_listen_read_answer(data))
    {
      // The answer to a read that follows a LISTEN
    }
    else
    {

      switch(json_parser::message_type(*data))
      {
        case message_type::HostInfo: {
          on_host_info(*data);
          break;
        }
        case message_type::Namespace: {
          if(const auto leaves = leaves_over_limit(*data))
          {
            on_namespace_too_large(
                tree_too_large_error::limit_kind::leaves, max_tree_leaves(), leaves);
            break;
          }
          // Its values are fresh: not read one by one now
          note_tree_read("/");
          if(m_polled)
          {
            // Applied by the polling thread, which may be walking the tree now
            m_functionQueue.enqueue([this, data = std::move(data)]() mutable {
              auto finish = [this] {
                std::lock_guard lock{m_namespaceMutex};
                try
                {
                  m_namespacePromise.set_value();
                }
                catch(const std::future_error&)
                {
                  // A namespace nobody waits for any more
                }
              };
              auto job = tree_job::start(*this, m_device->get_root_node(), {}, std::move(data), true);
              if(!job)
                return finish();
              job->done = std::move(finish);
              m_jobs.push_back(std::move(job));
            });
            if(m_commandCallback)
              m_commandCallback();
            break;
          }
          json_parser::parse_namespace(m_device->get_root_node(), *data);
          std::lock_guard lock{m_namespaceMutex};
          try
          {
            m_namespacePromise.set_value();
          }
          catch(const std::future_error&)
          {
            // A namespace nobody waits for any more
          }
          break;
        }
        case message_type::Value: {
          // Values the server sends over the WebSocket, by address (critical
          // parameters). The answers to value reads come with their request.
          {
            for(auto it = data->MemberBegin(), end = data->MemberEnd(); it != end; ++it)
            {
              auto path = get_string_view(it->name);
              if(path.empty() || path[0] != '/')
                continue;
              listen_value_arrived(path);
              note_received(path);
              ossia::net::tree_reading reading{*m_device};
              auto node = ossia::net::find_node(m_device->get_root_node(), path);
              if(node)
              {
                auto addr = node->get_parameter();
                if(addr)
                {
                  json_parser::parse_value(*addr, it->value);
                  m_device->on_message(*addr);
                  continue;
                }
              }

              m_device->on_unhandled_message(
                  std::string(path), detail::ReadValue(it->value));
            }
          }

          break;
        }

        case message_type::PathAdded: {
          auto dat_it = data->FindMember(detail::data());
          if(dat_it != data->MemberEnd())
          {
            auto& dat = dat_it->value;
            if(dat.IsString())
            {
              std::string full_path{dat.GetString(), dat.GetStringLength()};

              m_functionQueue.enqueue(
                  [this, f = std::move(full_path), doc = std::move(data)] {
                json_parser::parse_path_added(m_device->get_root_node(), f, *doc);
                note_path_added(f);
                listen_again(f);
              });
            }
          }
          if(m_commandCallback)
            m_commandCallback();
          break;
        }

        case message_type::PathRenamed: {
          m_functionQueue.enqueue([this, doc = std::move(data)] {
            json_parser::parse_path_renamed(m_device->get_root_node(), *doc);
          });
          if(m_commandCallback)
            m_commandCallback();
          break;
        }

        case message_type::PathChanged: {
          // The proposal: the client asks for the structure of that address
          auto dat_it = data->FindMember(detail::data());
          if(dat_it != data->MemberEnd() && dat_it->value.IsString())
            read_path(get_string(dat_it->value));
          break;
        }

        case message_type::PathRemoved: {
          m_functionQueue.enqueue([this, doc = std::move(data)] {
            auto dat_it = doc->FindMember(detail::data());
            if(dat_it == doc->MemberEnd() || !dat_it->value.IsString())
              return;
            const std::string path{get_string_view(dat_it->value)};
            if(!m_zombie_on_remove)
            {
              auto node = ossia::net::find_node(m_device->get_root_node(), path);
              if(!node || !node->get_parent())
                return;
              // A polled mirror removes in slices, on the polling thread
              if(m_polled)
              {
                m_jobs.push_back(tree_job::removal(*this, *node));
                return;
              }
              cancel_value_reads(path);
            }
            json_parser::parse_path_removed(
                m_device->get_root_node(), *doc, m_zombie_on_remove);
          });
          if(m_commandCallback)
            m_commandCallback();
          break;
        }

        case message_type::AttributesChanged: {
          m_functionQueue.enqueue([this, doc = std::move(data), message] {
            ossia::net::parameter_base* request_value = nullptr;
            json_parser::parse_attributes_changed(
                m_device->get_root_node(), *doc, request_value);
            // For one new parameter the server sends two ATTRIBUTES_CHANGED
            // with a TYPE (the type, then the parameter): its value is read
            // once, not once for each, else what follows it gets it twice.
            if(request_value)
            {
              auto address = request_value->get_node().osc_address();
              const auto now = std::chrono::steady_clock::now();
              // Read again a little later only if the value differs: the
              // answer to the first reading may already have come.
              bool read = false, first = false;
              {
                std::lock_guard lock{m_attributeReadsMutex};
                auto [it, added] = m_attributeReads.try_emplace(address, now);
                const auto elapsed = now - it->second;
                first = added || elapsed > std::chrono::seconds(5);
                if(first || elapsed > std::chrono::seconds(1))
                {
                  it->second = now;
                  read = true;
                }
              }
              if(read)
              {
                queue_value_read(address, std::nullopt, !first, false, first);
              }
            }
          });
          if(m_commandCallback)
            m_commandCallback();
          break;
        }
        default:
          break;
      }
    }
  }
  catch(std::exception& e)
  {
    if(m_logger.inbound_logger)
      m_logger.inbound_logger->warn("Error while parsing: {} ==> {}", e.what(), message);
    return false;
  }

  if(m_logger.inbound_logger)
    m_logger.inbound_logger->info("WS In: {}", message);
#if defined(OSSIA_BENCHMARK)
  auto t2 = std::chrono::high_resolution_clock::now();
  ossia::logger().info(
      "on_WSMessage : Time taken: {}",
      std::chrono::duration_cast<std::chrono::microseconds>(t2 - t1).count());
#endif
  return true;
}

bool oscquery_mirror_protocol::on_BinaryWSMessage(
    oscquery_mirror_protocol::connection_handler hdl, const std::string& message)
{
  auto handler
      = [this](const oscpack::ReceivedMessage& m, const oscpack::IpEndpointName& ip) {
    this->on_OSCMessage(m, ip);
  };
  osc::listener<decltype(handler)> h{handler};
  // TODO use proper ip / port
  h.ProcessPacket(message.data(), message.size(), {});

  return {};
}

void oscquery_mirror_protocol::refresh_unfollowed(
    const std::string& address, bool unless_fresh_tree)
{
  using namespace std::chrono;
  // A bulk refresh: its value came with a reading of the tree a moment ago
  if(unless_fresh_tree && fresh_from_tree(address))
    return;
  const auto now = steady_clock::now();
  std::promise<void> promise;
  {
    std::lock_guard lock{m_unfollowedMutex};
    // The addresses read long ago are forgotten
    if(m_unfollowed.size() > 4096)
      std::erase_if(m_unfollowed, [&](const auto& e) { return now - e.second.asked > seconds(10); });
    auto& r = m_unfollowed[address];
    // An answer that never comes does not hold the address for good
    const bool in_flight = r.answer.valid()
                           && r.answer.wait_for(seconds(0)) != std::future_status::ready
                           && now - r.asked < seconds(1);
    if(in_flight || now - r.asked < refresh_interval)
      return;
    r.answer = promise.get_future();
    r.asked = now;
  }
  // A callback added while the request is in flight (a Remote that binds
  // reads the value, then follows it) gets the answer only if it differs
  queue_value_read(address, std::move(promise), true);
}

ossia::value read_followed_value(ossia::net::parameter_base& param)
{
  auto* mirror = dynamic_cast<oscquery_mirror_protocol*>(
      &param.get_node().get_device().get_protocol());
  // What this client has just written may not have reached the server yet
  if(mirror && param.callback_count() == 0
     && param.get_access() != ossia::access_mode::SET
     && !mirror->written_recently(param.get_node().osc_address()))
    mirror->refresh_unfollowed(param.get_node().osc_address());
  return param.value();
}

namespace
{
// The deepest path that holds a and b: "/" at least
std::string common_parent(std::string_view a, std::string_view b)
{
  std::size_t end = 0;
  for(std::size_t i = 1;; i++)
  {
    const bool a_end = i >= a.size() || a[i] == '/';
    const bool b_end = i >= b.size() || b[i] == '/';
    if(a_end && b_end)
    {
      end = i;
      if(i >= a.size() || i >= b.size())
        break;
      continue;
    }
    if(a_end != b_end || a[i] != b[i])
      break;
  }
  return end == 0 ? std::string{"/"} : std::string{a.substr(0, end)};
}
}

void refresh_followed_values(const std::vector<ossia::net::parameter_base*>& params)
{
  struct group
  {
    std::vector<std::string> addresses;
    std::string parent;
  };
  std::unordered_map<oscquery_mirror_protocol*, group> groups;
  for(auto* p : params)
  {
    if(!p || p->callback_count() != 0 || p->get_access() == ossia::access_mode::SET)
      continue;
    auto* mirror = dynamic_cast<oscquery_mirror_protocol*>(
        &p->get_node().get_device().get_protocol());
    if(!mirror)
      continue;
    const auto& address = p->get_node().osc_address();
    // What this client has just written may not have reached the server yet
    if(mirror->written_recently(address))
      continue;
    auto& g = groups[mirror];
    g.parent = g.addresses.empty() ? address : common_parent(g.parent, address);
    g.addresses.push_back(address);
  }
  for(auto& [mirror, g] : groups)
  {
    if(g.addresses.size() > oscquery_mirror_protocol::bulk_refresh_threshold)
      mirror->refresh_tree(g.parent);
    else
      for(const auto& a : g.addresses)
        mirror->refresh_unfollowed(a, true);
  }
}

void oscquery_mirror_protocol::refresh_tree(const std::string& path)
{
  if(fresh_from_tree(path))
    return;
  {
    std::lock_guard lock{m_queues->mutex};
    auto& q = *m_queues;
    if(!q.alive)
      return;
    if(q.tree_current && covers(q.tree_current->path, path))
      return;
    for(const auto& r : q.tree_pending)
      if(covers(r.path, path))
        return;
  }
  queue_tree_reading(path, false);
}

oscquery_mirror_protocol::value_read_stats
oscquery_mirror_protocol::get_value_read_stats() const
{
  std::lock_guard lock{m_queues->mutex};
  value_read_stats st;
  for(const auto& e : m_queues->values)
    if(e.read)
      st.queued++;
  st.sent = m_queues->reads_sent;
  st.failed = m_queues->reads_failed;
  st.cancelled = m_queues->reads_cancelled;
  return st;
}

oscquery_mirror_protocol::listen_read_mode
oscquery_mirror_protocol::get_listen_read_mode() const
{
  std::lock_guard lock{m_listenReads->mutex};
  return m_listenReads->mode;
}

void oscquery_mirror_protocol::read_after_listen(
    const std::string& address, const ossia::value& current)
{
  auto st = m_listenReads;
  bool over_ws{};
  {
    std::lock_guard lock{st->mutex};
    if(!st->alive)
      return;
    // Unless the server does not answer on the WebSocket
    over_ws = st->mode != listen_read_mode::http;
    if(over_ws)
    {
      st->waiting[address].push_back({listen_reads::clock::now(), current});
      st->waiting_count++;
      st->sent_any = true;
      st->update_tracked();
    }
  }
  if(!over_ws)
  {
    queue_value_read(address, std::nullopt, false, true, false, current);
    return;
  }
  // Behind the LISTEN, on the same connection: the server answers it once
  // the LISTEN is applied. FULL_PATH says which read it answers.
  std::string query;
  query.reserve(address.size() + 16);
  query += address;
  query += "?VALUE&FULL_PATH";
  ws_send_message(query);
  arm_listen_read_timer();
}

bool oscquery_mirror_protocol::on_listen_read_answer(
    const std::shared_ptr<rapidjson::Document>& doc)
{
  const auto& d = *doc;
  if(!d.IsObject())
    return false;
  auto full_path = d.FindMember(detail::attribute_full_path());
  if(full_path == d.MemberEnd() || !full_path->value.IsString()
     || d.HasMember(detail::contents()) || d.HasMember(detail::command()))
    return false;

  auto st = m_listenReads;
  std::string address = get_string(full_path->value);
  listen_reads::clock::time_point sent;
  ossia::value held;
  {
    std::lock_guard lock{st->mutex};
    // Not a mirror that reads after LISTEN: the earlier meaning (a node)
    if(!st->sent_any)
      return false;
    // The server answers on the WebSocket, if slowly
    st->mode = listen_read_mode::websocket;
    auto it = st->waiting.find(address);
    if(it == st->waiting.end())
      // Answered after it was sent again over HTTP: nothing to do
      return true;
    sent = it->second.front().time;
    held = std::move(it->second.front().value);
    it->second.erase(it->second.begin());
    st->waiting_count--;
    if(it->second.empty())
      st->waiting.erase(it);
    st->applying[address]++;
    st->update_tracked();
  }

  auto apply = [this, st, address = std::move(address), sent, held = std::move(held), doc] {
    // Only an HTTP value read of that address, queued or under way, can be
    // older than this answer: kept only then (a client that follows 342,992
    // parameters would keep as many entries)
    const bool http_read = value_read_pending(address);
    bool overtaken{};
    {
      std::lock_guard lock{st->mutex};
      overtaken = st->finish(address, sent);
      if(!overtaken && http_read)
        st->note_answered(address, sent);
    }
    // A write-only parameter has no VALUE
    if(overtaken || !doc->HasMember(detail::attribute_value()))
      return;
    std::unique_lock<std::recursive_mutex> one_at_a_time;
    if(!m_polled)
      one_at_a_time = std::unique_lock{m_firstValueMutex};
    try
    {
      value_read r;
      r.address = address;
      // A write of this client since the read was sent is newer, and so is a
      // value it set and has not pushed yet
      r.asked = sent;
      r.unless_changed_from = held;
      // The value the client has already is not a new one
      r.only_if_changed = true;
      if(apply_value(r, *doc))
      {
        std::lock_guard lock{st->mutex};
        st->note_applied(address);
      }
    }
    catch(...)
    {
    }
  };
  // A polled mirror's tree is the polling thread's only; the value that
  // overtakes the answer may come before that thread applies it
  if(m_polled)
  {
    m_functionQueue.enqueue(std::move(apply));
    if(m_commandCallback)
      m_commandCallback();
  }
  else
    apply();
  return true;
}

void oscquery_mirror_protocol::listen_value_arrived(std::string_view address)
{
  auto& st = *m_listenReads;
  if(st.tracked.load(std::memory_order_acquire) == 0)
    return;
  std::string a{address};
  std::lock_guard lock{st.mutex};
  if(st.waiting.contains(a) || st.applying.contains(a))
    st.arrived[std::move(a)] = listen_reads::clock::now();
}

void oscquery_mirror_protocol::arm_listen_read_timer()
{
  auto st = m_listenReads;
  std::lock_guard lock{st->mutex};
  if(!st->alive || st->timer_armed || !m_http)
    return;
  if(!st->timer)
    st->timer = std::make_unique<boost::asio::steady_timer>(m_http->context);
  st->timer_armed = true;
  st->timer->expires_after(std::chrono::milliseconds(100));
  st->timer->async_wait(
      [this, weak = std::weak_ptr<listen_reads>{st}](const boost::system::error_code& ec) {
    if(ec)
      return;
    if(auto s = weak.lock())
      check_listen_reads();
  });
}

void oscquery_mirror_protocol::check_listen_reads()
{
  // On the HTTP thread, from the timer
  auto st = m_listenReads;
  const auto now = listen_reads::clock::now();
  std::vector<std::pair<std::string, ossia::value>> resend;
  bool again{};
  {
    std::lock_guard lock{st->mutex};
    st->timer_armed = false;
    if(!st->alive)
      return;
    if(st->mode == listen_read_mode::unknown)
    {
      // No answer at all yet: a server that does not answer on the WebSocket
      bool silent = false;
      for(const auto& [address, sent] : st->waiting)
        if(!sent.empty() && now - sent.front().time >= listen_read_probe)
          silent = true;
      if(silent)
      {
        st->mode = listen_read_mode::http;
        for(auto& [address, sent] : st->waiting)
          for(auto& r : sent)
            resend.emplace_back(address, std::move(r.value));
        st->waiting.clear();
        st->waiting_count = 0;
      }
    }
    else
    {
      // A read the server left unanswered (an address it does not have, a
      // query it refused)
      for(auto it = st->waiting.begin(); it != st->waiting.end();)
      {
        auto& sent = it->second;
        while(!sent.empty() && now - sent.front().time >= listen_read_timeout)
        {
          resend.emplace_back(it->first, std::move(sent.front().value));
          sent.erase(sent.begin());
          st->waiting_count--;
        }
        if(sent.empty())
          it = st->waiting.erase(it);
        else
          ++it;
      }
    }
    for(const auto& [address, value] : resend)
      if(!st->waiting.contains(address) && !st->applying.contains(address))
        st->arrived.erase(address);
    st->update_tracked();
    again = st->waiting_count > 0;
  }
  if(!resend.empty())
    read_over_http(resend);
  if(again)
    arm_listen_read_timer();
}

void oscquery_mirror_protocol::read_over_http(
    const std::vector<std::pair<std::string, ossia::value>>& reads)
{
  if(reads.size() > bulk_refresh_threshold)
  {
    // One reading of their tree rather than a request each
    std::string parent = reads.front().first;
    for(const auto& [a, v] : reads)
      parent = common_parent(parent, a);
    refresh_tree(parent);
    return;
  }
  // Not looked up in the tree: on this thread it may be changing. A 404 for
  // an address removed meanwhile is not an error (removed_recently).
  for(const auto& [a, v] : reads)
    queue_value_read(a, std::nullopt, false, true, false, v);
}

void load_oscquery_device(net::device_base& dev, std::string json)
{
  rapidjson::Document doc;
  doc.Parse(json.c_str());
  if(!doc.HasParseError())
    json_parser::parse_namespace(dev.get_root_node(), doc);
}
}
