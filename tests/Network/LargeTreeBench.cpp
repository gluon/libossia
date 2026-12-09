// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The client of ossia (oscquery_mirror_protocol, what ossia.client builds)
// against a large OSCQuery tree, without Live: a synthetic tree of the size
// of a Live set of 64 tracks of 8 devices, served by a test server that takes
// the time a host takes to read its values.
//
// Scenarios:
//   tree   the size of the tree: leaves, containers, bytes of GET /.
//   read   one mirror reads the whole tree, with no bound: how long it takes.
//   loop   the connection of ossia.client to that device, by name or by URL
//          (oscquery_connect_attempt, then a new attempt one second after a
//          failure, as oscquery_directory and ossia.client do), for a while.
//   burst  a mirror connected to the base tree; the server adds one track
//          at a time and sends PATH_CHANGED /tracks after each, as a host
//          building a Live set does.
//
// The server counts the TCP connections it holds, the readings under way,
// the WebSockets; client_connections counts the client's established
// connections to it, as lsof did (the keys of the results keep its name).
// Everything runs on the loopback: no mDNS, no other application.

#include "client_mirror.hpp"
#include "LargeTreeCommon.hpp"

#include <ossia/network/oscquery/detail/json_parser.hpp>
#include <ossia/network/local/local.hpp>
#include <ossia/network/common/node_visitor.hpp>

#include <mach/mach.h>

#include <fstream>
#include <map>
#include <sstream>

namespace
{
using namespace large_tree;

// The resident memory of this process, MB
double resident_mb()
{
  mach_task_basic_info info{};
  mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
  if(task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &count) != KERN_SUCCESS)
    return 0;
  return double(info.resident_size) / 1e6;
}

double percentile(std::vector<double> v, double p)
{
  if(v.empty())
    return 0;
  std::sort(v.begin(), v.end());
  const auto i = std::min(v.size() - 1, std::size_t(p * double(v.size() - 1) + 0.5));
  return v[i];
}

struct json_out
{
  std::ostringstream s;
  bool first = true;
  json_out() { s << "{"; }
  template <typename T>
  void kv(const char* k, const T& v)
  {
    s << (first ? "" : ",") << "\n  \"" << k << "\": " << v;
    first = false;
  }
  void ks(const char* k, const std::string& v)
  {
    std::string e;
    for(char c : v)
    {
      if(c == '"' || c == '\\')
        e += '\\';
      if(c == '\n')
      {
        e += "\\n";
        continue;
      }
      e += c;
    }
    s << (first ? "" : ",") << "\n  \"" << k << "\": \"" << e << "\"";
    first = false;
  }
  std::string str() { return s.str() + "\n}\n"; }
};

struct options
{
  std::string scenario;
  int port = 0;
  std::string then = "ignore";
  tree_shape shape;
  double host_ms_per_mb = 64;
  double seconds = 60;
  int interval_ms = 900;
  int retry_ms = ossia::max_binding::oscquery_directory::retry_ms;
  std::string json;
};

void write_json(const options& o, json_out& j)
{
  const auto text = j.str();
  std::fputs(text.c_str(), stdout);
  if(!o.json.empty())
  {
    std::ofstream f{o.json};
    f << text;
  }
}

void common(json_out& j, const options& o, const synthetic_tree& t)
{
  j.ks("scenario", o.scenario);
  j.kv("base_tracks", o.shape.base_tracks);
  j.kv("added_tracks", o.shape.tracks);
  j.kv("devices", o.shape.devices);
  j.kv("parameters", o.shape.parameters);
  j.kv("host_ms_per_mb", o.host_ms_per_mb);
  (void)t;
}

void server_stats(json_out& j, bench_server& srv, sampler& smp, const std::string& only = {})
{
  std::lock_guard lock{srv.stats_mutex};
  std::vector<double> secs;
  std::size_t max_bytes = 0;
  int sent = 0, cut = 0, n = 0;
  std::map<std::string, int> by_target;
  for(auto& r : srv.readings)
  {
    by_target[r.target]++;
    if(!only.empty() && r.target != only)
      continue;
    n++;
    secs.push_back(std::chrono::duration<double>(r.done - r.asked).count());
    max_bytes = std::max(max_bytes, r.bytes);
    (r.sent ? sent : cut)++;
  }
  std::string targets;
  for(auto& [t, c] : by_target)
    targets += (targets.empty() ? "" : ", ") + t + " " + std::to_string(c);
  j.ks("readings_by_target", targets);
  j.kv("readings", n);
  j.kv("readings_sent", sent);
  j.kv("readings_not_received", cut);
  j.kv("reading_seconds_p50", percentile(secs, 0.5));
  j.kv("reading_seconds_p95", percentile(secs, 0.95));
  j.kv("reading_seconds_max", percentile(secs, 1.0));
  j.kv("reading_mb_max", double(max_bytes) / 1e6);
  j.kv("readings_under_way_max", srv.readings_open_max.load());
  j.kv("server_tcp_connections_max", srv.tcp_open_max.load());
  j.kv("server_tcp_connections_total", srv.tcp_total.load());
  j.kv("server_http_connections_max", srv.http_open_max.load());
  j.kv("client_established_max_lsof", smp.lsof_max);
  j.kv("lsof_samples", smp.lsof_samples);
  j.kv("websockets_opened", int(srv.ws_records.size()));
}

// ---------------------------------------------------------------------------
int scenario_tree(const options& o)
{
  synthetic_tree tree{o.shape};
  std::string body;
  const auto t0 = clock_type::now();
  tree.json("/", body);
  json_out j;
  common(j, o, tree);
  j.kv("tracks", tree.present.load());
  j.kv("leaves", tree.leaves());
  j.kv("containers", tree.containers());
  j.kv("bytes", body.size());
  j.kv("mb", double(body.size()) / 1e6);
  j.kv("write_seconds", seconds_since(t0));
  write_json(o, j);
  return 0;
}

// One mirror, one reading of the whole tree, waited for without bound: what
// update() would need instead of its 3 s.
int scenario_read(const options& o)
{
  synthetic_tree tree{o.shape};
  bench_server srv{tree, o.host_ms_per_mb};
  sampler smp{srv};
  json_out j;
  common(j, o, tree);
  j.kv("leaves_served", tree.leaves());

  const double rss0 = resident_mb();
  const auto t0 = clock_type::now();
  auto proto = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
      srv.url(), bench_server::free_udp_port());
  auto* mirror = proto.get();
  auto dev = std::make_unique<ossia::net::generic_device>(std::move(proto), "large_tree");
  const double ws_s = seconds_since(t0);
  auto fut = mirror->update_async(dev->get_root_node());
  const bool ready = fut.wait_for(std::chrono::duration<double>(o.seconds)) == std::future_status::ready;
  const double read_s = seconds_since(t0);
  const bool within_3s = read_s - ws_s <= 3.0;
  const long got = count_leaves(dev->get_root_node());
  const double rss1 = resident_mb();
  const auto t1 = clock_type::now();
  dev.reset();
  const double destroy_s = seconds_since(t1);
  smp.stop();
  srv.stop();

  j.kv("websocket_seconds", ws_s);
  j.kv("tree_read", ready ? "true" : "false");
  j.kv("tree_read_seconds_after_websocket", read_s - ws_s);
  j.kv("within_update_bound_3s", within_3s ? "true" : "false");
  j.kv("leaves_in_mirror", got);
  j.kv("client_resident_mb_before", rss0);
  j.kv("client_resident_mb_with_tree", rss1);
  j.kv("mirror_destroy_seconds", destroy_s);
  server_stats(j, srv, smp);
  write_json(o, j);
  return 0;
}

// The connection of ossia.client by name (oscquery_directory) or by URL
// (client.cpp with @reconnect 1): an oscquery_connect_attempt, polled every
// 10 ms; a failure, then a new attempt retry_ms later; a success, then the
// mirror polled while its WebSocket is up.
int scenario_loop(const options& o)
{
  synthetic_tree tree{o.shape};
  bench_server srv{tree, o.host_ms_per_mb};
  sampler smp{srv};
  json_out j;
  common(j, o, tree);
  j.kv("leaves_served", tree.leaves());
  j.kv("retry_ms", o.retry_ms);

  struct attempt_record
  {
    double start, end;
    bool ok;
    std::string error;
    double connected_for{};
  };
  std::vector<attempt_record> attempts;
  const auto t0 = clock_type::now();
  double connected_total = 0, longest = 0;
  while(seconds_since(t0) < o.seconds)
  {
    attempt_record a{seconds_since(t0), 0, false, {}};
    auto attempt = std::make_unique<ossia::max_binding::oscquery_connect_attempt>(
        srv.url(), "large_tree", "bench_client");
    while(!attempt->done())
      std::this_thread::sleep_for(10ms);
    auto dev = attempt->take();
    a.end = seconds_since(t0);
    a.ok = bool(dev);
    if(!dev)
      a.error = attempt->error();
    attempt.reset();
    if(dev)
    {
      auto* mirror = ossia::max_binding::polled_oscquery_mirror(*dev);
      const auto c0 = clock_type::now();
      while(seconds_since(t0) < o.seconds && mirror->connected())
      {
        mirror->run_commands();
        std::this_thread::sleep_for(10ms);
      }
      a.connected_for = seconds_since(c0);
      connected_total += a.connected_for;
      longest = std::max(longest, a.connected_for);
      dev.reset();
    }
    attempts.push_back(a);
    std::printf("attempt %zu: %.2f s to %.2f s, %s%s%s\n", attempts.size(), a.start, a.end,
                a.ok ? "connected" : "failed", a.ok ? "" : ": ", a.error.c_str());
    std::fflush(stdout);
    if(seconds_since(t0) >= o.seconds)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(o.retry_ms));
  }
  smp.stop();
  srv.stop();

  int ok = 0;
  std::vector<double> durations, ws_lives, periods;
  for(std::size_t i = 0; i < attempts.size(); i++)
  {
    ok += attempts[i].ok;
    durations.push_back(attempts[i].end - attempts[i].start);
    if(i)
      periods.push_back(attempts[i].start - attempts[i - 1].start);
  }
  {
    std::lock_guard lock{srv.stats_mutex};
    for(auto& w : srv.ws_records)
      if(w.is_closed)
        ws_lives.push_back(std::chrono::duration<double>(w.closed - w.opened).count());
  }
  j.kv("attempts", int(attempts.size()));
  j.kv("attempts_connected", ok);
  j.ks("first_error", attempts.empty() ? std::string{} : attempts.front().error);
  j.kv("attempt_seconds_p50", percentile(durations, 0.5));
  j.kv("attempt_seconds_max", percentile(durations, 1.0));
  j.kv("period_seconds_p50", percentile(periods, 0.5));
  j.kv("websocket_life_seconds_p50", percentile(ws_lives, 0.5));
  j.kv("websocket_life_seconds_max", percentile(ws_lives, 1.0));
  j.kv("connected_seconds_total", connected_total);
  j.kv("connected_seconds_longest", longest);
  j.kv("run_seconds", seconds_since(t0));
  server_stats(j, srv, smp, "/");
  write_json(o, j);
  return 0;
}

// A mirror connected to the base tree; the server adds one track every
// interval_ms and sends PATH_CHANGED /tracks after each.
int scenario_burst(const options& o)
{
  synthetic_tree tree{o.shape};
  tree.present = o.shape.base_tracks;
  bench_server srv{tree, o.host_ms_per_mb};
  sampler smp{srv};
  json_out j;
  common(j, o, tree);
  j.kv("interval_ms", o.interval_ms);

  auto proto = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
      srv.url(), bench_server::free_udp_port());
  auto* mirror = proto.get();
  auto dev = std::make_shared<ossia::net::generic_device>(std::move(proto), "large_tree");
  // Read before anything polls it, as oscquery_connect_attempt does
  const bool updated = mirror->update(dev->get_root_node());
  ossia::max_binding::polled_oscquery_mirror(*dev);
  j.kv("base_tree_read_within_3s", updated ? "true" : "false");
  j.kv("base_leaves_in_mirror", count_leaves(dev->get_root_node()));
  if(!updated)
  {
    write_json(o, j);
    return 1;
  }
  std::atomic_bool polling{true};
  std::thread poller([&] {
    while(polling)
    {
      mirror->run_commands();
      std::this_thread::sleep_for(10ms);
    }
  });
  std::this_thread::sleep_for(500ms); // the WebSocket is up

  const auto b0 = clock_type::now();
  int sent = 0;
  for(int i = 0; i < o.shape.tracks; i++)
  {
    tree.present++;
    srv.path_changed("/tracks");
    sent++;
    std::this_thread::sleep_for(std::chrono::milliseconds(o.interval_ms));
  }
  const double build_s = seconds_since(b0);
  // Until no reading is under way and none came for 2 s, two minutes at most
  const auto w0 = clock_type::now();
  std::size_t last = std::size_t(-1);
  auto quiet_since = clock_type::now();
  for(;;)
  {
    std::this_thread::sleep_for(200ms);
    std::size_t n;
    {
      std::lock_guard lock{srv.stats_mutex};
      n = srv.readings.size();
    }
    if(n != last || srv.readings_open != 0)
    {
      last = n;
      quiet_since = clock_type::now();
    }
    if(seconds_since(quiet_since) >= 2 || seconds_since(w0) > 120)
      break;
  }
  std::this_thread::sleep_for(1s); // the last tree applied by the poller
  const double drain_s = seconds_since(w0);
  polling = false;
  poller.join();
  long tracks_in_mirror = 0;
  if(auto n = ossia::net::find_node(dev->get_root_node(), "/tracks"))
    tracks_in_mirror = long(n->children().size());
  const long leaves = count_leaves(dev->get_root_node());
  const bool connected = mirror->connected();
  smp.stop();
  dev.reset();
  srv.stop();

  j.kv("path_changed_sent", sent);
  j.kv("build_seconds", build_s);
  j.kv("drain_seconds", drain_s);
  j.kv("tracks_served", tree.present.load());
  j.kv("tracks_in_mirror", tracks_in_mirror);
  j.kv("leaves_served", tree.leaves());
  j.kv("leaves_in_mirror", leaves);
  j.kv("websocket_still_up", connected ? "true" : "false");
  server_stats(j, srv, smp, "/tracks");
  write_json(o, j);
  return 0;
}

void usage()
{
  std::puts(
      "ossia_LargeTreeBench tree|read|loop|burst|apply|serve|follow [options]\n"
      "  --tracks N           tracks added by the build (64)\n"
      "  --base-tracks N      tracks of the base set (4)\n"
      "  --devices N          devices per track (8)\n"
      "  --parameters N       parameters per device (48)\n"
      "  --host-ms-per-mb X   the host's time per MB answered, 0 for none (64)\n"
      "  --seconds S          loop: how long; read: the longest wait (60)\n"
      "  --interval-ms N      burst: between two tracks (900)\n"
      "  --retry-ms N         loop: between a failure and the next attempt (1000)\n"
      "  --json FILE          also write the result there\n"
      "  --port N             serve: the port (a free one)\n"
      "  --then close|ignore|ignore-close\n"
      "                       follow: what the client does once it follows everything");
}
}

// What applying a reading costs the thread that applies it, without the
// network: the tree of the options, read into a device as a mirror does.
int scenario_apply(const options& o)
{
  synthetic_tree tree{o.shape};
  tree.present = tree.shape.base_tracks + tree.shape.tracks;
  std::string all, tracks, more;
  tree.json("/", all);
  tree.json("/tracks", tracks);
  ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), "apply"};
  auto& root = dev.get_root_node();
  using ossia::oscquery::json_parser;
  auto ms = [](clock_type::time_point t0) {
    return std::chrono::duration<double, std::milli>(clock_type::now() - t0).count();
  };
  std::map<std::string, double> out;
  auto t0 = clock_type::now();
  auto doc = json_parser::parse(all);
  out["parse_json_full_tree_ms"] = ms(t0);
  t0 = clock_type::now();
  json_parser::parse_namespace(root, *doc);
  out["namespace_into_empty_ms"] = ms(t0);
  const long leaves = count_leaves(root);
  t0 = clock_type::now();
  json_parser::parse_namespace(root, *doc);
  out["namespace_again_clear_and_build_ms"] = ms(t0);
  auto tdoc = json_parser::parse(tracks);
  t0 = clock_type::now();
  json_parser::parse_path_added(root, "/tracks", *tdoc);
  out["tracks_reading_nothing_new_ms"] = ms(t0);
  tree.present++;
  tree.json("/tracks", more);
  auto mdoc = json_parser::parse(more);
  t0 = clock_type::now();
  json_parser::parse_path_added(root, "/tracks", *mdoc);
  out["tracks_reading_one_track_new_ms"] = ms(t0);
  auto* t = ossia::net::find_node(root, "/tracks");
  t0 = clock_type::now();
  ossia::net::node_base* last = nullptr;
  if(t)
    for(auto& c : t->children())
      last = c.get();
  if(last)
    t->remove_child(*last);
  out["one_track_removed_ms"] = ms(t0);
  t0 = clock_type::now();
  root.clear_children();
  out["whole_tree_removed_ms"] = ms(t0);

  std::ostringstream js;
  js << "{\n  \"scenario\": \"apply\",\n  \"leaves\": " << leaves << ",\n  \"bytes\": " << all.size();
  for(auto& [k, v] : out)
  {
    std::printf("%s: %.1f\n", k.c_str(), v);
    js << ",\n  \"" << k << "\": " << v;
  }
  js << "\n}\n";
  std::printf("leaves %ld, %.1f MB\n", leaves, all.size() / 1e6);
  if(!o.json.empty())
    std::ofstream(o.json) << js.str();
  return 0;
}

// The whole tree served on --port, as Live serves its set, for a host that
// connects to it (an ossia.client of Max): until killed, or --seconds when
// above 0.
int scenario_serve(const options& o)
{
  synthetic_tree tree{o.shape};
  tree.present = o.shape.base_tracks + o.shape.tracks;
  bench_server srv{tree, o.host_ms_per_mb, uint16_t(o.port)};
  std::printf("serving %ld leaves on %s\n", tree.leaves(), srv.url().c_str());
  std::fflush(stdout);
  const auto t0 = clock_type::now();
  while(o.seconds <= 0 || seconds_since(t0) < o.seconds)
    std::this_thread::sleep_for(200ms);
  srv.stop();
  return 0;
}

// A client that follows every parameter of the whole tree, as one that
// listens to everything, then (--then):
//   close         is destroyed at once, its LISTEN still waiting to leave;
//   ignore        once its LISTEN are sent, stops following everything
//                 (IGNORE) and is destroyed once they are sent too;
//   ignore-close  once its LISTEN are sent, stops following everything and
//                 is destroyed at once.
// The text frames the server receives are counted by kind and by 100 ms: a
// burst is many frames in few windows. The server answers no request on the
// WebSocket (as prism-oscquery's).
int scenario_follow(const options& o)
{
  synthetic_tree tree{o.shape};
  tree.present = o.shape.base_tracks + o.shape.tracks;
  bench_server srv{tree, o.host_ms_per_mb};
  sampler smp{srv};
  json_out j;
  common(j, o, tree);
  j.ks("then", o.then);
  struct frames
  {
    std::mutex m;
    std::map<std::string, std::vector<double>> at;
  } fr;
  const auto t0 = clock_type::now();
  srv.on_text = [&](bench_server::ws_session&, const std::string& text) {
    const char* kind = text.find("\"LISTEN\"") != std::string::npos   ? "listen"
                       : text.find("\"IGNORE\"") != std::string::npos ? "ignore"
                       : text.find("?VALUE") != std::string::npos     ? "read"
                                                                      : "other";
    std::lock_guard lock{fr.m};
    fr.at[kind].push_back(seconds_since(t0));
  };
  auto count = [&](const char* k) {
    std::lock_guard lock{fr.m};
    return fr.at[k].size();
  };
  auto describe = [&](const char* k) {
    std::lock_guard lock{fr.m};
    auto& v = fr.at[k];
    std::map<long, int> windows;
    for(double t : v)
      windows[long(t * 10)]++;
    int most = 0;
    for(auto& [w, n] : windows)
      most = std::max(most, n);
    j.kv((std::string(k) + "_frames").c_str(), v.size());
    j.kv((std::string(k) + "_first_s").c_str(), v.empty() ? 0. : v.front());
    j.kv((std::string(k) + "_span_s").c_str(), v.empty() ? 0. : v.back() - v.front());
    j.kv((std::string(k) + "_windows_of_100ms").c_str(), windows.size());
    j.kv((std::string(k) + "_most_in_100ms").c_str(), most);
  };
  auto wait_count = [&](const char* k, std::size_t n, double max_s) {
    const auto w0 = clock_type::now();
    while(count(k) < n && seconds_since(w0) < max_s)
      std::this_thread::sleep_for(20ms);
    return seconds_since(w0);
  };

  auto proto = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
      srv.url(), bench_server::free_udp_port());
  auto* mirror = proto.get();
  auto dev = std::make_unique<ossia::net::generic_device>(std::move(proto), "large_tree");
  auto fut = mirror->update_async(dev->get_root_node());
  if(fut.wait_for(std::chrono::duration<double>(o.seconds)) != std::future_status::ready)
  {
    std::puts("no tree");
    return 1;
  }
  std::vector<ossia::net::parameter_base*> params;
  ossia::net::visit_parameters(
      dev->get_root_node(),
      [&](ossia::net::node_base&, ossia::net::parameter_base& p) { params.push_back(&p); });
  j.kv("parameters_followed", params.size());
  const double rss0 = resident_mb();
  const int trees_before = srv.count_if([](const reading& r) { return r.tree(); });

  // Follows everything
  std::vector<ossia::net::parameter_base::callback_index> cbs;
  cbs.reserve(params.size());
  auto f0 = clock_type::now();
  for(auto* p : params)
    cbs.push_back(p->add_callback([](const ossia::value&) { }));
  j.kv("follow_calls_s", seconds_since(f0));
  j.kv("client_resident_mb_followed", resident_mb() - rss0);
  if(o.then == "close")
  {
    j.kv("listen_received_before_close", count("listen"));
    const auto c0 = clock_type::now();
    dev.reset();
    j.kv("close_s", seconds_since(c0));
    std::this_thread::sleep_for(1s);
    describe("listen");
    describe("read");
  }
  else
  {
    wait_count("listen", params.size(), 120);
    j.kv("all_listen_received_s", seconds_since(f0));
    std::this_thread::sleep_for(2s);
    j.kv("tree_readings_after_follow", srv.count_if([](const reading& r) { return r.tree(); }) - trees_before);
    describe("listen");
    describe("read");
    const auto i0 = clock_type::now();
    for(std::size_t i = 0; i < params.size(); i++)
      params[i]->remove_callback(cbs[i]);
    j.kv("ignore_calls_s", seconds_since(i0));
    if(o.then == "ignore-close")
    {
      j.kv("ignore_received_before_close", count("ignore"));
      const auto c0 = clock_type::now();
      dev.reset();
      j.kv("close_s", seconds_since(c0));
      std::this_thread::sleep_for(1s);
    }
    else
    {
      wait_count("ignore", params.size(), 120);
      j.kv("all_ignore_received_s", seconds_since(i0));
      const auto c0 = clock_type::now();
      dev.reset();
      j.kv("close_s", seconds_since(c0));
    }
    describe("ignore");
  }
  smp.stop();
  srv.stop();
  write_json(o, j);
  return 0;
}

int main(int argc, char** argv)
{
  if(argc < 2)
  {
    usage();
    return 2;
  }
  options o;
  o.scenario = argv[1];
  for(int i = 2; i + 1 < argc; i += 2)
  {
    const std::string k = argv[i];
    const char* v = argv[i + 1];
    if(k == "--tracks")
      o.shape.tracks = std::atoi(v);
    else if(k == "--base-tracks")
      o.shape.base_tracks = std::atoi(v);
    else if(k == "--devices")
      o.shape.devices = std::atoi(v);
    else if(k == "--parameters")
      o.shape.parameters = std::atoi(v);
    else if(k == "--host-ms-per-mb")
      o.host_ms_per_mb = std::atof(v);
    else if(k == "--seconds")
      o.seconds = std::atof(v);
    else if(k == "--interval-ms")
      o.interval_ms = std::atoi(v);
    else if(k == "--retry-ms")
      o.retry_ms = std::atoi(v);
    else if(k == "--json")
      o.json = v;
    else if(k == "--port")
      o.port = std::atoi(v);
    else if(k == "--then")
      o.then = v;
    else
    {
      usage();
      return 2;
    }
  }
  if(o.scenario == "tree")
    return scenario_tree(o);
  if(o.scenario == "read")
    return scenario_read(o);
  if(o.scenario == "loop")
    return scenario_loop(o);
  if(o.scenario == "burst")
    return scenario_burst(o);
  if(o.scenario == "apply")
    return scenario_apply(o);
  if(o.scenario == "serve")
    return scenario_serve(o);
  if(o.scenario == "follow")
    return scenario_follow(o);
  usage();
  return 2;
}
