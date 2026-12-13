// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// PRISM Automation: the client frames of spec/ replayed against the engine of
// the plugin, by the runner of this repository (tests/Network/SpecFramesTest.cpp,
// whose replay_client takes any client adapter). Built apart, from a checkout
// of the plugin: see README.md beside this file.
//
// The client of these frames is prism::automation::Hub, the network side of
// the plugin, through the Engine its core calls. A "client set" is a write of
// the engine (Engine::write_bundle, as the core of the plugin hands its due
// values to it, CRITICAL taken from the leaf), of the kind the leaf's TYPE
// gives. The engine follows no value: Engine::listen gives false and
// Engine::read_value nothing, the plugin writes and does not follow. A frame
// with a "client listen" or a "client expect" is therefore not applicable, and
// said so. The rules of the core above the engine (rate cap, equal values,
// conversion) are those of its own suite.
//
//   pa_spec_frames "[pa]"   with OSSIA_SPEC_ROOT=<this repository>,
//                           PA_SPEC_RESULTS=<file>, PA_SPEC_ONLY=<text>,
//                           PA_SPEC_KNOWN=<json: frame -> reason, the gaps expected>
//   pa_spec_frames "[spec]" the frames of the runner against this repository,
//                           as ossia_SpecFramesTest replays them
//
// macOS and Linux.
#include "SpecFramesTest.cpp"

#include "prism/automation/engine.hpp"
#include "prism/automation/hub.hpp"
#include "prism/automation/machine.hpp"
#include "prism/automation/value.hpp"

#include <cmath>
#include <unistd.h>

namespace pa_spec
{
using namespace std::chrono_literals;
namespace pa = prism::automation;

struct hub_adapter
{
  std::set<std::string> provides{"client.udp"};  // the values leave over UDP, from the socket of the connection
  std::shared_ptr<pa::Hub> hub;
  pa::Endpoint endpoint;

  // As an instance of the plugin keeps the servers of its bindings wanted: the connecting thread asks for this
  // one again every 200 ms. It sends nothing on its own.
  struct asker final : pa::HubClient
  {
    pa::Endpoint endpoint;
    void emit(std::int64_t, pa::Engine&) override { }
    void resolve(pa::Engine& engine) override { (void)engine.tree(endpoint); }
  } wanting;

  void connect(uint16_t port)
  {
    endpoint = {"127.0.0.1", port};
    wanting.endpoint = endpoint;
    hub = pa::Hub::acquire("PRISM Automation spec");
    hub->attach(&wanting);
    const auto deadline = spec::steady::now() + 10s;
    while(!hub->engine().tree(endpoint))
    {
      if(spec::steady::now() > deadline)
      {
        std::string why;
        for(const auto& server : hub->servers())
          if(server.endpoint == endpoint)
            why = server.message;
        disconnect();
        throw std::runtime_error("the engine had no tree of the device after 10 s" + (why.empty() ? std::string() : ": " + why));
      }
      std::this_thread::sleep_for(10ms);
    }
  }
  void disconnect()
  {
    if(!hub)
      return;
    hub->detach(&wanting);
    hub.reset();  // the last holder: the hub stops, its connections closed and its threads joined
  }
  void listen(const std::string&) { throw std::runtime_error("the engine follows no value (Engine::listen)"); }
  void set(const std::string& address, const spec::values& v)
  {
    if(!hub)
      throw std::runtime_error("set before connect");
    const pa::LeafLookup lookup = hub->engine().leaf(endpoint, address);
    if(!lookup.leaf)
      throw std::runtime_error("no leaf at " + address + " in the tree the engine read");
    const auto kind = pa::kind_of(lookup.leaf->type);
    if(!kind)
      throw std::runtime_error("the plugin writes no leaf of TYPE " + lookup.leaf->type);
    pa::Value value;
    value.kind = *kind;
    if(*kind != pa::Kind::Impulse)
    {
      if(v.size() != 1 || (v[0].kind != 'n' && v[0].kind != 'b'))
        throw std::runtime_error("the plugin writes one number or boolean, not " + spec::show(v));
      switch(*kind)
      {
        case pa::Kind::Float:
        case pa::Kind::Double: value.number = v[0].number; break;
        case pa::Kind::Int:
        case pa::Kind::Long: value.integer = std::llround(v[0].number); break;
        case pa::Kind::Bool: value.boolean = v[0].number != 0; break;
        case pa::Kind::Impulse: break;
      }
    }
    const pa::Write write{address, value, lookup.leaf->critical};
    if(!hub->engine().write_bundle(endpoint, 0, std::span<const pa::Write>(&write, 1)))
      throw std::runtime_error("the engine did not write (write_bundle gave false)");
  }
  std::optional<spec::values> get(const std::string&) { return std::nullopt; }
};

// Why a frame is not replayed: it asks of the client what the engine does not do.
inline std::string not_applicable(const spec::json& frame)
{
  for(auto& step : frame["steps"].GetArray())
    if(step.HasMember("client"))
    {
      const std::string what = spec::str(step, "client");
      if(what == "listen")
        return "a client listen: the engine follows no value (Engine::listen gives false)";
      if(what == "expect")
        return "a client expect: the engine reads no value (Engine::read_value gives nothing)";
    }
  return {};
}
}  // namespace pa_spec

TEST_CASE("PRISM Automation: the client frames of spec/, against the engine of the plugin", "[pa]")
{
  namespace fs = std::filesystem;
  const char* env_root = std::getenv("OSSIA_SPEC_ROOT");
  const char* env_only = std::getenv("PA_SPEC_ONLY");
  const char* env_results = std::getenv("PA_SPEC_RESULTS");
  const char* env_known = std::getenv("PA_SPEC_KNOWN");
  REQUIRE(env_root);
  const fs::path root = env_root;
  const std::string only = env_only ? env_only : "";
  std::printf("runner: %s/tests/Network/SpecFramesTest.cpp, SHA-256 %s\n", env_root, PA_SPEC_RUNNER_SHA256);

  // The machine settings of this test, not those of the user: a file that does not exist, every interface.
  char folder[] = "/tmp/pa-spec-XXXXXX";
  REQUIRE(::mkdtemp(folder) != nullptr);
  prism::automation::set_machine_settings_path(std::string(folder) + "/settings.json");

  std::vector<fs::path> files;
  for(auto& e : fs::directory_iterator(root / "spec" / "frames" / "client"))
    if(e.path().extension() == ".json")
      files.push_back(e.path());
  std::sort(files.begin(), files.end());
  REQUIRE(!files.empty());

  rapidjson::Document known;
  known.SetObject();
  if(env_known)
    REQUIRE(spec::load(env_known, known));
  std::ofstream results;
  if(env_results)
    results.open(env_results, std::ios::app);

  int replayed = 0;
  for(auto& file : files)
  {
    rapidjson::Document frame;
    REQUIRE(spec::load(file, frame));
    const std::string id = spec::str(frame, "id"), key = "client/" + id, kind = spec::str(frame, "kind", "rule");
    if(!only.empty() && key.find(only) == std::string::npos)
      continue;
    spec::outcome o;
    if(kind == "manual")
      o = {"manual", -1, {}};
    else if(const std::string why = pa_spec::not_applicable(frame); !why.empty())
      o = {"not applicable", -1, why};
    else
    {
      o = spec::isolated(
          [&](const std::function<void(spec::outcome)>& report) {
            pa_spec::hub_adapter a;
            spec::replay_client(frame, a, report);
          },
          60);
      replayed++;
    }
    const std::string detail = (o.step >= 0 ? "step " + std::to_string(o.step + 1) + ": " : "") + o.detail;
    std::printf("spec: %-8s %-52s %-16s %s\n", "pa-hub", key.c_str(), o.status.c_str(), detail.c_str());
    std::fflush(stdout);
    if(results)
      results << "pa-hub" << '\t' << key << '\t' << kind << '\t' << o.status << '\t' << detail << '\n';
    if(o.status == "manual" || o.status == "not applicable")
      continue;
    INFO(key << ": " << o.status << " " << detail);
    if(known.HasMember(key.c_str()))
      CHECK(o.status == "fail");  // a known gap that closed: take it out of the list
    else
      CHECK(o.status == "pass");
  }
  REQUIRE(replayed > 0);
}
