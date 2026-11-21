// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// An OSCQuery client (oscquery_mirror_protocol) on the command line, to check
// it against a server that is not ossia's: it connects, follows one parameter
// and writes to another, and says what it saw, one line of JSON at a time.
// Whoever runs it asks the server what it sees of this client meanwhile
// (?PEERS).
//
//   ossia_MirrorProbe <ws://host:port> <local UDP port> <listen address or ->
//                     <address to follow> <address to write> <writes>
//
// It prints READY once both parameters are followed, then waits for a line on
// its standard input; it then writes <writes> floats (1, 2, ...) 20 ms apart,
// prints DONE, and waits for another line before it leaves.
#include <ossia/network/common/network_logger.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

using namespace std::chrono_literals;

int main(int argc, char** argv)
{
  if(argc < 7)
  {
    std::fprintf(stderr, "usage: %s <ws://host:port> <local UDP port> <listen address or -> "
                         "<address to follow> <address to write> <writes>\n", argv[0]);
    return 2;
  }
  const std::string url = argv[1], listen = std::string(argv[3]) == "-" ? "" : argv[3];
  const int port = std::atoi(argv[2]), writes = std::atoi(argv[6]);

  // Every OSC message that comes in, one line each
  std::ostringstream in;
  ossia::net::network_logger logger;
  logger.inbound_logger = std::make_shared<spdlog::logger>(
      "probe_in", std::make_shared<spdlog::sinks::ostream_sink_mt>(in, true));
  logger.inbound_logger->flush_on(spdlog::level::info);
  auto inbound = [&] {
    const std::string s = in.str();
    int n = 0;
    for(auto at = s.find("[input]"); at != std::string::npos; at = s.find("[input]", at + 1))
      n++;
    return n;
  };

  try
  {
    auto proto = std::make_unique<ossia::oscquery::oscquery_mirror_protocol>(
        url, uint16_t(port), listen);
    auto* mirror = proto.get();
    mirror->set_logger(logger);
    ossia::net::generic_device dev{std::move(proto), "mirror_probe"};
    if(!mirror->update(dev.get_root_node()))
    {
      std::printf("FAILED {\"why\":\"the tree was not read\"}\n");
      return 1;
    }
    for(int t = 0; t < 3000 && !mirror->get_host_info().osc_port; t += 10)
      std::this_thread::sleep_for(10ms);
    auto* followed = ossia::net::find_node(dev.get_root_node(), argv[4]);
    auto* written = ossia::net::find_node(dev.get_root_node(), argv[5]);
    if(!followed || !followed->get_parameter() || !written || !written->get_parameter())
    {
      std::printf("FAILED {\"why\":\"a parameter is missing\"}\n");
      return 1;
    }
    std::atomic<int> followed_values{0};
    followed->get_parameter()->add_callback([&](const ossia::value&) { followed_values++; });
    written->get_parameter()->add_callback([](const ossia::value&) {});
    std::this_thread::sleep_for(1500ms);
    std::printf("READY {\"local_port\":%d,\"name\":\"%s\"}\n", mirror->get_local_osc_port(),
                mirror->get_host_info().name.c_str());
    std::fflush(stdout);

    std::string line;
    std::getline(std::cin, line);
    const int followed_before = followed_values, inbound_before = inbound();
    for(int i = 1; i <= writes; i++)
    {
      written->get_parameter()->push_value(float(i));
      std::this_thread::sleep_for(20ms);
    }
    std::this_thread::sleep_for(1000ms);
    std::printf("DONE {\"followed_values\":%d,\"inbound_during_writes\":%d}\n", followed_before,
                inbound() - inbound_before);
    std::fflush(stdout);
    std::getline(std::cin, line);
  }
  catch(const std::exception& e)
  {
    std::printf("FAILED {\"why\":\"%s\"}\n", e.what());
    return 1;
  }
  return 0;
}
