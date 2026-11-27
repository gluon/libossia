// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// What the OSCQuery server answers over HTTP, against the OSCQuery proposal
// (github.com/Vidvox/OSCQueryProposal, README.md). Server: the one of the C API
// (ossia::oscquery::oscquery_server_protocol), zeroconf disabled, loopback.
// Each TEST_CASE checks what the proposal asks, and prints what it got.
#include "ReproCommon.hpp"

#include <ossia/detail/json.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/oscquery/detail/json_writer.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include "include_catch.hpp"

#include <limits>

using namespace repro;

namespace
{
bool strict_json(const std::string& text)
{
  // ossia/detail/config.hpp makes rapidjson accept NaN, comments and trailing
  // commas by default: parse as a strict JSON reader would.
  rapidjson::Document d;
  d.Parse<rapidjson::kParseNoFlags>(text.c_str());
  return !d.HasParseError();
}

void show(const char* test, const std::string& target, const http_reply& r)
{
  std::printf("%s: GET %s -> %d %s\n", test, target.c_str(), r.status, r.body.substr(0, 200).c_str());
}
}

// Proposal, line 72: 404 for a path that does not exist. Line 71: 400 for an
// unrecognized attribute; line 64: 204 for an attribute the server does not
// support. An attribute outside the proposal and outside what the server
// serves or declares in EXTENSIONS is unrecognized: 400, even beside a served
// one. A node attribute of the proposal (lines 79 to 81, 96 to 114) the server
// does not serve: 204. A served attribute the node does not have: {}. On both
// servers: the one of the C API, and the asio one of an ossia.device in Max.
TEST_CASE("HTTP: 404 for a missing path, 400 for an unknown attribute", "[http-status]")
{
  const bool use_asio = GENERATE(false, true);
  std::unique_ptr<api_server> api;
  std::unique_ptr<asio_server> asio;
  uint16_t ws{};
  if(use_asio)
  {
    asio = std::make_unique<asio_server>();
    add_float(asio->root(), "/f", 0.5f);
    asio->start();
    ws = asio->ws;
  }
  else
  {
    api = std::make_unique<api_server>();
    add_float(api->root(), "/f", 0.5f);
    ws = api->ws;
  }
  const std::string name = use_asio ? "asio server" : "C API server";
  auto get = [&](const std::string& target) {
    auto r = http_get(ws, target);
    show(("http-status: " + name).c_str(), target, r);
    return r;
  };

  CHECK(get("/nothing").status == 404);
  CHECK(get("/nothing?TYPE").status == 404);
  CHECK(get("/nothing?BOGUS").status == 404);

  for(const char* target : {"/f?BOGUS", "/f?BOGUS=1", "/?BOGUS", "/f?VALUE&BOGUS"})
  {
    INFO(name << " " << target);
    CHECK(get(target).status == 400);
  }

  // A node attribute of the proposal this server does not serve
  auto overloads = get("/f?OVERLOADS");
  CHECK(overloads.status == 204);
  CHECK(overloads.body.empty());

  // Served, absent from the node: a float without a unit
  auto unit = get("/f?UNIT");
  CHECK(unit.status == 200);
  CHECK(unit.body == "{}");

  CHECK(get("/f?VALUE").status == 200);
}

// Proposal, line 65: the fragment of the URL is not part of the path.
TEST_CASE("HTTP: a URL fragment is ignored", "[http-fragment]")
{
  api_server s;
  add_float(s.root(), "/f", 0.5f);
  auto plain = http_get(s.ws, "/f?VALUE");
  auto frag = http_get(s.ws, "/f#frag");
  auto frag_attr = http_get(s.ws, "/f?VALUE#frag");
  show("http-fragment", "/f?VALUE", plain);
  show("http-fragment", "/f#frag", frag);
  show("http-fragment", "/f?VALUE#frag", frag_attr);
  CHECK(plain.status == 200);
  CHECK(frag.status == 200);
  CHECK(frag_attr.status == 200);
}

// Proposal, line 127: VALUE is JSON. A NaN must not make the tree unreadable.
TEST_CASE("JSON: a NaN value keeps the tree valid JSON", "[json-nan]")
{
  api_server s;
  add_float(s.root(), "/nan", std::numeric_limits<float>::quiet_NaN());
  auto value = http_get(s.ws, "/nan?VALUE");
  auto node = http_get(s.ws, "/nan");
  auto tree = http_get(s.ws, "/");
  show("json-nan", "/nan?VALUE", value);
  show("json-nan", "/nan", node);
  std::printf("json-nan: tree is strict JSON: %d\n", int(strict_json(tree.body)));
  CHECK(value.status == 200);
  CHECK(strict_json(value.body));
  CHECK(strict_json(tree.body));
}

// A parameter of type MAP (the C API makes one from CHAR_T) must not break
// the tree either.
TEST_CASE("JSON: a MAP parameter keeps the tree valid JSON", "[json-map]")
{
  api_server s;
  ossia::net::create_node(s.root(), "/map").create_parameter(ossia::val_type::MAP);
  auto value = http_get(s.ws, "/map?VALUE");
  auto node = http_get(s.ws, "/map");
  auto tree = http_get(s.ws, "/");
  show("json-map", "/map?VALUE", value);
  show("json-map", "/map", node);
  std::printf("json-map: tree is strict JSON: %d\n", int(strict_json(tree.body)));
  CHECK(strict_json(value.body));
  CHECK(strict_json(node.body));
  CHECK(strict_json(tree.body));
}

// The tree a server gives for a MAP parameter ("TYPE": "", "VALUE": null) is
// read by a client: the node is there, without a parameter since its type
// names no value, and the rest of the tree is read. Both ways a mirror reads
// a tree: at once, and polled, node by node.
TEST_CASE("JSON: a mirror reads the tree of a MAP parameter", "[json-map-mirror]")
{
  api_server s;
  ossia::net::create_node(s.root(), "/map").create_parameter(ossia::val_type::MAP);
  add_float(s.root(), "/map/below", 0.25f);
  add_float(s.root(), "/zz", 0.5f);
  const auto node = http_get(s.ws, "/map");
  show("json-map-mirror", "/map", node);
  REQUIRE(node.body.find("\"TYPE\":\"\"") != std::string::npos);

  const std::string url = "ws://127.0.0.1:" + std::to_string(s.ws);
  for(bool polled : {false, true})
  {
    INFO((polled ? "polled" : "not polled"));
    auto proto = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
        url, 0, "127.0.0.1");
    auto* mirror = proto.get();
    if(polled)
      mirror->set_polled(true);
    ossia::net::generic_device dev{std::move(proto), "mirror"};
    auto read = mirror->update_async(dev.get_root_node());
    bool done = false;
    for(int i = 0; i < 600 && !done; i++)
    {
      if(polled)
        mirror->run_commands();
      done = read.wait_for(5ms) == std::future_status::ready;
    }
    REQUIRE(done);
    auto* map = ossia::net::find_node(dev.get_root_node(), "/map");
    REQUIRE(map);
    CHECK(map->get_parameter() == nullptr);
    auto* below = ossia::net::find_node(dev.get_root_node(), "/map/below");
    REQUIRE(below);
    REQUIRE(below->get_parameter());
    CHECK(ossia::convert<float>(below->get_parameter()->value()) == 0.25f);
    auto* zz = ossia::net::find_node(dev.get_root_node(), "/zz");
    REQUIRE(zz);
    REQUIRE(zz->get_parameter());
    CHECK(ossia::convert<float>(zz->get_parameter()->value()) == 0.5f);
  }
}

// Proposal, line 132: a boolean VALUE is a JSON boolean.
TEST_CASE("JSON: a boolean is served as true or false", "[json-bool]")
{
  api_server s;
  auto& t = ossia::net::create_node(s.root(), "/t");
  t.create_parameter(ossia::val_type::BOOL)->set_value(true);
  auto& f = ossia::net::create_node(s.root(), "/f");
  f.create_parameter(ossia::val_type::BOOL)->set_value(false);
  auto rt = http_get(s.ws, "/t?VALUE");
  auto rf = http_get(s.ws, "/f?VALUE");
  show("json-bool", "/t?VALUE", rt);
  show("json-bool", "/f?VALUE", rf);
  rapidjson::Document dt, df;
  dt.Parse(rt.body.c_str());
  df.Parse(rf.body.c_str());
  REQUIRE(!dt.HasParseError());
  REQUIRE(!df.HasParseError());
  CHECK((dt.HasMember("VALUE") && dt["VALUE"].IsTrue()));
  CHECK((df.HasMember("VALUE") && df["VALUE"].IsFalse()));
}

// HOST_INFO declares ECHO; the device's echo is off by default. What it
// declares must be what a second client sees when the first one writes.
TEST_CASE("HOST_INFO: ECHO says what the server does", "[hostinfo-echo]")
{
  api_server s;
  add_float(s.root(), "/f", 0.5f);
  auto info = http_get(s.ws, "/?HOST_INFO");
  rapidjson::Document d;
  d.Parse(info.body.c_str());
  REQUIRE(!d.HasParseError());
  const bool declared = d.HasMember("EXTENSIONS") && d["EXTENSIONS"].HasMember("ECHO")
                        && d["EXTENSIONS"]["ECHO"].IsTrue();

  ws_client writer{s.ws}, other{s.ws};
  REQUIRE(writer.connected());
  REQUIRE(other.connected());
  writer.command("LISTEN", "/f");
  other.command("LISTEN", "/f");
  std::this_thread::sleep_for(300ms);
  other.take();
  writer.send_binary(osc_float("/f", 3.f));
  std::this_thread::sleep_for(500ms);
  const auto applied = http_get(s.ws, "/f?VALUE");
  const auto seen = ws_client::messages(other.take(), "/f").size();
  std::printf("hostinfo-echo: device echo %d, ECHO declared %d; the write is applied: %s; the other client got %zu value(s)\n",
              int(s.dev->has_echo()), int(declared), applied.body.c_str(), seen);
  REQUIRE(applied.body.find('3') != std::string::npos);
  CHECK(declared == (seen > 0));
}

// Proposal, line 84: an attribute not listed in EXTENSIONS is not supported.
TEST_CASE("HOST_INFO: EXTENDED_TYPE is declared when it is served", "[hostinfo-extended-type]")
{
  api_server s;
  auto& n = ossia::net::create_node(s.root(), "/file");
  n.create_parameter(ossia::val_type::STRING)->set_value(std::string("/tmp/x"));
  ossia::net::set_extended_type(n, std::string("filepath"));
  auto node = http_get(s.ws, "/file");
  auto info = http_get(s.ws, "/?HOST_INFO");
  show("hostinfo-extended-type", "/file", node);
  rapidjson::Document d;
  d.Parse(info.body.c_str());
  REQUIRE(!d.HasParseError());
  const bool served = node.body.find("\"EXTENDED_TYPE\"") != std::string::npos;
  const bool declared = d.HasMember("EXTENSIONS") && d["EXTENSIONS"].HasMember("EXTENDED_TYPE");
  std::printf("hostinfo-extended-type: served %d, declared %d\n", int(served), int(declared));
  REQUIRE(served);
  CHECK(declared);
}

// HOST_INFO asked over HTTP gives the address the server is reached on: a
// client that takes WS_IP for the address subscribes there (the OSCQuery
// Inspector, on an empty WS_IP, never did). On both servers.
TEST_CASE("HOST_INFO over HTTP: WS_IP is the address reached", "[hostinfo-ws-ip]")
{
  const bool use_asio = GENERATE(false, true);
  std::unique_ptr<api_server> api;
  std::unique_ptr<asio_server> asio;
  uint16_t ws{};
  if(use_asio)
  {
    asio = std::make_unique<asio_server>();
    asio->start();
    ws = asio->ws;
  }
  else
  {
    api = std::make_unique<api_server>();
    ws = api->ws;
  }
  auto info = http_get(ws, "/?HOST_INFO");
  show(use_asio ? "hostinfo-ws-ip asio" : "hostinfo-ws-ip api", "/?HOST_INFO", info);
  rapidjson::Document d;
  d.Parse(info.body.c_str());
  REQUIRE(!d.HasParseError());
  REQUIRE(d.HasMember("WS_IP"));
  REQUIRE(d["WS_IP"].IsString());
  CHECK(std::string(d["WS_IP"].GetString()) == "127.0.0.1");
}

// Proposal, line 84: an attribute not listed in EXTENSIONS is not supported.
// Every attribute of a node that has them all is declared, on both servers.
TEST_CASE("HOST_INFO: every attribute served is declared", "[hostinfo-every-attribute]")
{
  const bool use_asio = GENERATE(false, true);
  std::unique_ptr<api_server> api;
  std::unique_ptr<asio_server> asio;
  ossia::net::node_base* root{};
  if(use_asio)
  {
    asio = std::make_unique<asio_server>();
    root = &asio->root();
  }
  else
  {
    api = std::make_unique<api_server>();
    root = &api->root();
  }
  auto& n = ossia::net::create_node(*root, "/all");
  auto* p = n.create_parameter(ossia::val_type::FLOAT);
  p->set_value(0.5f);
  p->set_domain(ossia::make_domain(0.f, 1.f));
  p->set_bounding(ossia::bounding_mode::CLIP);
  p->set_repetition_filter(ossia::repetition_filter::ON);
  p->set_unit(ossia::parse_pretty_unit("gain.linear"));
  ossia::net::set_default_value(n, 0.25f);
  ossia::net::set_tags(n, std::vector<std::string>{"a"});
  ossia::net::set_refresh_rate(n, 10);
  ossia::net::set_priority(n, 2.f);
  ossia::net::set_value_step_size(n, 0.1);
  ossia::net::set_instance_bounds(n, ossia::net::instance_bounds{0, 4});
  ossia::net::set_critical(n, true);
  ossia::net::set_hidden(n, true);
  ossia::net::set_disabled(n, true);
  ossia::net::set_description(n, std::string("all of them"));
  ossia::net::set_app_name(n, std::string("app"));
  ossia::net::set_app_creator(n, std::string("someone"));
  ossia::net::set_app_version(n, std::string("1"));
  if(asio)
    asio->start();
  const uint16_t ws = asio ? asio->ws : api->ws;

  auto node = http_get(ws, "/all");
  auto info = http_get(ws, "/?HOST_INFO");
  show("hostinfo-every-attribute", "/all", node);
  rapidjson::Document dn, di;
  dn.Parse(node.body.c_str());
  di.Parse(info.body.c_str());
  REQUIRE(!dn.HasParseError());
  REQUIRE(!di.HasParseError());
  REQUIRE(di.HasMember("EXTENSIONS"));
  const auto& ext = di["EXTENSIONS"];
  std::vector<std::string> missing;
  int served = 0;
  for(auto it = dn.MemberBegin(); it != dn.MemberEnd(); ++it)
  {
    const std::string key{it->name.GetString()};
    // Always there, not optional (proposal, lines 79 to 81)
    if(key == "FULL_PATH" || key == "CONTENTS")
      continue;
    served++;
    if(!ext.HasMember(key.c_str()) || !ext[key.c_str()].IsTrue())
      missing.push_back(key);
  }
  std::string list;
  for(auto& m : missing)
    list += m + " ";
  std::printf("hostinfo-every-attribute: %s server, %d attributes served, not declared: %s\n",
              use_asio ? "asio" : "C API", served, list.c_str());
  CHECK(served >= 20);
  CHECK(missing.empty());
}

// A parameter with a unit gets one EXTENDED_TYPE key, not two.
TEST_CASE("JSON: one EXTENDED_TYPE key for a parameter with a unit", "[extended-type-twice]")
{
  api_server s;
  const char* units[] = {"color.rgba", "color.hsv", "position.cart3D"};
  const ossia::val_type types[] = {ossia::val_type::VEC4F, ossia::val_type::VEC3F, ossia::val_type::VEC3F};
  int worst = 0;
  for(int i = 0; i < 3; i++)
  {
    const std::string path = "/u" + std::to_string(i);
    auto* p = ossia::net::create_node(s.root(), path).create_parameter(types[i]);
    p->set_unit(ossia::parse_pretty_unit(units[i]));
    auto node = http_get(s.ws, path);
    int keys = 0;
    for(auto pos = node.body.find("\"EXTENDED_TYPE\""); pos != std::string::npos;
        pos = node.body.find("\"EXTENDED_TYPE\"", pos + 1))
      keys++;
    std::printf("extended-type-twice: %s: %d EXTENDED_TYPE key(s) in %s\n", units[i], keys, node.body.c_str());
    worst = std::max(worst, keys);
  }
  CHECK(worst == 1);
}

// An attribute of a container is answered from the container alone: it does
// not cost the writing of everything the container holds. Measured against
// the writing of the tree, on the same tree, each the best of five.
TEST_CASE("HTTP: an attribute of a container does not write what it holds", "[attribute-container]")
{
  ossia::net::generic_device dev{"big"};
  auto& root = dev.get_root_node();
  ossia::net::set_description(root, "the root");
  for(int i = 0; i < 20000; i++)
    add_float(root, "/group" + std::to_string(i / 200) + "/leaf" + std::to_string(i), float(i));
  using clock = std::chrono::steady_clock;
  auto best = [](auto&& f) {
    auto t = clock::duration::max();
    for(int i = 0; i < 5; i++)
    {
      const auto t0 = clock::now();
      f();
      t = std::min(t, clock::now() - t0);
    }
    return std::chrono::duration<double, std::milli>(t).count();
  };
  std::string attribute, with_contents;
  std::size_t tree_size = 0;
  const std::vector<std::string> description{"DESCRIPTION"}, contents{"CONTENTS"};
  const double t_tree = best([&] {
    tree_size = ossia::oscquery::json_writer::query_namespace(root).GetSize();
  });
  const double t_attribute = best([&] {
    auto buf = ossia::oscquery::json_writer::query_attributes(root, description);
    attribute.assign(buf.GetString(), buf.GetSize());
  });
  best([&] {
    auto buf = ossia::oscquery::json_writer::query_attributes(root, contents);
    with_contents.assign(buf.GetString(), buf.GetSize());
  });
  std::printf("attribute-container: tree of %zu bytes written in %.3f ms; ?DESCRIPTION of the root in %.3f ms: %s\n",
              tree_size, t_tree, t_attribute, attribute.c_str());
  CHECK(attribute == R"({"DESCRIPTION":"the root"})");
  CHECK(with_contents.size() > tree_size / 2); // ?CONTENTS still gives what it holds
  CHECK(t_attribute * 20 < t_tree);
}

// Proposal, lines 102 and 338-346: /path?ATTRIBUTE answers what the tree says
// for that attribute; an attribute the node does not have has no value.
TEST_CASE("HTTP: an attribute query agrees with the tree", "[attribute-queries]")
{
  api_server s;
  auto* f = add_float(s.root(), "/f", 0.5f);
  f->set_domain(ossia::make_domain(0.f, 10.f));
  ossia::net::create_node(s.root(), "/i").create_parameter(ossia::val_type::INT)->set_value(3);
  ossia::net::create_node(s.root(), "/v3").create_parameter(ossia::val_type::VEC3F)->set_unit(
      ossia::parse_pretty_unit("position.cart3D"));
  add_float(s.root(), "/ctn/sub", 4.f);

  const std::pair<const char*, const char*> queries[] = {
      {"/ctn", "TYPE"},  {"/ctn", "VALUE"},          {"/f", "UNIT"},           {"/f", "EXTENDED_TYPE"},
      {"/i", "RANGE"},   {"/v3", "UNIT"},            {"/v3", "EXTENDED_TYPE"}, {"/f", "RANGE"},
      {"/f", "VALUE"}};
  int disagree = 0;
  for(auto [path, attr] : queries)
  {
    auto node = http_get(s.ws, path);
    auto q = http_get(s.ws, std::string(path) + "?" + attr);
    rapidjson::Document tree, answer;
    tree.Parse(node.body.c_str());
    REQUIRE(!tree.HasParseError());
    bool agrees;
    if(tree.HasMember(attr))
    {
      answer.Parse(q.body.c_str());
      agrees = q.status == 200 && !answer.HasParseError() && answer.IsObject() && answer.HasMember(attr)
               && answer[attr] == tree[attr];
    }
    else
    {
      // No value: 204, or an object without the attribute ({}).
      answer.Parse(q.body.c_str());
      agrees = q.status == 204
               || (q.status == 200 && !answer.HasParseError() && answer.IsObject() && !answer.HasMember(attr));
    }
    std::printf("attribute-queries: %s?%s -> %d %s ; in the tree: %s%s\n", path, attr, q.status, q.body.c_str(),
                tree.HasMember(attr) ? "yes" : "no", agrees ? "" : "  <- disagrees");
    if(!agrees)
      disagree++;
  }
  std::printf("attribute-queries: %d of 9 disagree\n", disagree);
  CHECK(disagree == 0);
}

// D-0059 of PRISM: ?PRISM_CONNECTIONS and PRISM_NAME, the names of the
// transition, are gone from 2.1.0+prism.20; ?PEERS and CLIENT_NAME stay. A
// query for PRISM_CONNECTIONS is an unknown attribute, 400 (proposal, line
// 71); a client that names itself with PRISM_NAME keeps no name. On both
// servers.
TEST_CASE("PEERS and CLIENT_NAME without the PRISM_* names", "[prism-names]")
{
  const bool use_asio = GENERATE(false, true);
  std::unique_ptr<api_server> api;
  std::unique_ptr<asio_server> asio;
  uint16_t ws{};
  if(use_asio)
  {
    asio = std::make_unique<asio_server>();
    asio->start();
    ws = asio->ws;
  }
  else
  {
    api = std::make_unique<api_server>();
    ws = api->ws;
  }
  const char* which = use_asio ? "prism-names asio" : "prism-names api";

  auto info = http_get(ws, "/?HOST_INFO");
  show(which, "/?HOST_INFO", info);
  rapidjson::Document d;
  d.Parse(info.body.c_str());
  REQUIRE(!d.HasParseError());
  REQUIRE(d.HasMember("EXTENSIONS"));
  const auto& ext = d["EXTENSIONS"];
  CHECK((ext.HasMember("PEERS") && ext["PEERS"].IsTrue()));
  CHECK((ext.HasMember("CLIENT_NAME") && ext["CLIENT_NAME"].IsTrue()));
  CHECK(!ext.HasMember("PRISM_CONNECTIONS"));

  ws_client named_new{ws};
  ws_client named_old{ws};
  REQUIRE(named_new.connected());
  REQUIRE(named_old.connected());
  named_new.command("CLIENT_NAME", "prism_names_new");
  named_old.command("PRISM_NAME", "prism_names_old");

  http_reply peers;
  for(int i = 0; i < 40; i++)
  {
    peers = http_get(ws, "/?PEERS");
    if(peers.body.find("prism_names_new") != std::string::npos)
      break;
    std::this_thread::sleep_for(50ms);
  }
  show(which, "/?PEERS", peers);
  CHECK(peers.status == 200);
  CHECK(peers.body.find("\"CLIENTS\"") != std::string::npos);
  CHECK(peers.body.find("prism_names_new") != std::string::npos);
  CHECK(peers.body.find("prism_names_old") == std::string::npos);

  auto old = http_get(ws, "/?PRISM_CONNECTIONS");
  show(which, "/?PRISM_CONNECTIONS", old);
  CHECK(old.status == 400);
  CHECK(old.body.find("CLIENTS") == std::string::npos);
}
