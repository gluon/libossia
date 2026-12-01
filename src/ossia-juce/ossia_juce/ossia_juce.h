// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

/*******************************************************************************
 The block below describes the module to JUCE's tools.

 BEGIN_JUCE_MODULE_DECLARATION

  ID:                 ossia_juce
  vendor:             ossia
  version:            0.1.0
  name:               ossia-juce
  description:        Publishes the parameters of a JUCE AudioProcessor over OSCQuery, with libossia
  website:            https://ossia.io
  license:            LGPLv3

  minimumCppStandard: 20
  dependencies:       juce_audio_processors_headless juce_events

 END_JUCE_MODULE_DECLARATION

*******************************************************************************/

#pragma once
#define OSSIA_JUCE_H_INCLUDED

#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <juce_events/juce_events.h>

#include <cstdint>
#include <memory>
#include <string>

namespace ossia::juce
{
//! How a server is named and reached
struct options
{
  //! The name of the server (NAME of HOST_INFO, the mDNS instance). Empty:
  //! the name of the processor, with " 2", " 3"... for the next instances of
  //! the same binary that run at the same time.
  std::string name;
  //! The OSC (UDP) port and the WebSocket and HTTP port. 0: chosen by the
  //! system, then announced over mDNS and in HOST_INFO.
  uint16_t osc_port = 0;
  uint16_t ws_port = 0;
  //! true: the server starts when the plugin is used, at its first
  //! prepareToPlay or when its editor opens, never while a host scans it.
  //! false: it starts at start() only.
  bool start_when_used = true;
};

/**
 * @brief Publishes the parameters of an AudioProcessor over OSCQuery
 *
 * One line, a member of the processor:
 *
 *     ossia::juce::parameter_server oscquery{*this};
 *
 * Each parameter of the processor (getParameters()) is a node whose path is
 * its parameter ID. A float, int or bool parameter is published in its own
 * unit, with its range; a choice as a string with VALS; any other parameter
 * normalised, from 0 to 1. A meter is read-only.
 *
 * Threads. The audio thread runs no code of this class. A thread per binary
 * reads the parameters every 2 ms and sends what changed, at most one value
 * per parameter every 10 ms, the last one always. A value a client writes is
 * applied on the message thread, as a gesture
 * (beginChangeGesture, setValueNotifyingHost, endChangeGesture): the host
 * sees it as if someone turned the knob, and can record it.
 *
 * Build it, start it, stop it and destroy it on the message thread. The
 * parameters of the processor are read when the server starts: add them
 * before.
 */
class parameter_server
{
public:
  explicit parameter_server(::juce::AudioProcessor& processor, options opts = {});
  ~parameter_server();
  parameter_server(const parameter_server&) = delete;
  parameter_server& operator=(const parameter_server&) = delete;

  //! Starts now, if not running. Throws when a port cannot be listened on.
  void start();
  //! Stops: no socket, no announcement. start() starts again.
  void stop();
  bool running() const noexcept;

  //! The options, for a server that runs from now on: a server that runs
  //! restarts with them, unless they are those it has. To keep a name or a
  //! port in the state of the plugin. On the message thread.
  void set_options(options opts);
  const options& get_options() const noexcept;

  //! While it runs: its name and the ports it listens on. Otherwise empty and 0.
  std::string name() const;
  uint16_t osc_port() const noexcept;
  uint16_t ws_port() const noexcept;

  struct impl;

private:
  std::unique_ptr<impl> m_impl;
};
}
