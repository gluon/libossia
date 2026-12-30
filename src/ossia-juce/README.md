# ossia-juce

A JUCE module that publishes the parameters of an `AudioProcessor` over [OSCQuery](https://github.com/Vidvox/OSCQueryProposal), with libossia. A client (OSCQuery Inspector, Max, TouchDesigner, PRISM Automation) reads the tree, listens to values and writes them. A value a client writes reaches the plugin as if someone turned the knob: the host sees it, and can record it as automation (REAPER needs a setting: [Known issues](#known-issues)).

Version 0.2.4, server side only.

## Start here: one synth, with and without the module

[`examples/simple_synth`](examples/simple_synth) is one small synth built twice from the same sources: `SimpleSynth`, JUCE only, and `SimpleSynthOSCQuery`, the same synth with ossia-juce. Everything that differs between the two plugins is below. One compile definition, `SIMPLE_SYNTH_OSCQUERY`, keeps or drops the lines marked `ossia-juce`; this diff is what `unifdef` makes of the sources without the definition, then with it:

```diff
--- SimpleSynth/SimpleSynthProcessor.h
+++ SimpleSynthOSCQuery/SimpleSynthProcessor.h
@@ -4,6 +4,7 @@
 #pragma once
 #include <juce_audio_processors/juce_audio_processors.h>
 
+#include <ossia_juce/ossia_juce.h> // ossia-juce: the module
 
 #include "SimpleSynthVoice.h"
 
@@ -53,6 +54,10 @@
   juce::Synthesiser m_synth;
   juce::SmoothedValue<float> m_smoothed_gain;
 
+  // ossia-juce: the parameters published over OSCQuery, declared after them;
+  // and a trigger /note [pitch, velocity], drained by processBlock
+  ossia::juce::parameter_server m_oscquery{*this};
+  ossia::juce::trigger<2>& m_note = m_oscquery.add_trigger<2>("note");
 
   JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SimpleSynthProcessor)
 };
--- SimpleSynth/SimpleSynthProcessor.cpp
+++ SimpleSynthOSCQuery/SimpleSynthProcessor.cpp
@@ -82,6 +82,15 @@
   juce::ScopedNoDenormals no_denormals;
   buffer.clear();
 
+  // ossia-juce: each /note [pitch, velocity] written since the last block
+  // plays at its start; a velocity of 0 releases the note. No allocation.
+  m_note.drain([this](const std::array<float, 2>& note) {
+    const int pitch = juce::jlimit(0, 127, juce::roundToInt(note[0]));
+    if(note[1] > 0.f)
+      m_synth.noteOn(1, pitch, juce::jlimit(0.f, 1.f, note[1]));
+    else
+      m_synth.noteOff(1, pitch, 0.f, true);
+  });
 
   SimpleSynthVoice::settings s;
   s.waveform = juce::roundToInt(m_waveform.load());
@@ -104,6 +113,7 @@
 void SimpleSynthProcessor::getStateInformation(juce::MemoryBlock& data)
 {
   auto state = m_parameters.copyState();
+  m_oscquery.save_state(state); // ossia-juce: publish mode, instance ID, name, ports
   if(auto xml = state.createXml())
     copyXmlToBinary(*xml, data);
 }
@@ -114,6 +124,7 @@
   if(!xml || !xml->hasTagName(m_parameters.state.getType()))
     return;
   auto state = juce::ValueTree::fromXml(*xml);
+  m_oscquery.restore_state(state); // ossia-juce
   m_parameters.replaceState(state);
 }
 
```

In `examples/simple_synth/CMakeLists.txt`, the second plugin gets the definition and links the module:

```cmake
simple_synth(SimpleSynth "Simple Synth" SmSy 0)
simple_synth(SimpleSynthOSCQuery "Simple Synth OSCQuery" SmSq 1)

  # in simple_synth():
  target_compile_definitions(${target} PRIVATE SIMPLE_SYNTH_OSCQUERY=${oscquery})
  if(oscquery)
    target_link_libraries(${target} PRIVATE ossia_juce ossia)
  endif()
```

That is all: twelve lines of code.

- `parameter_server`, one member of the processor declared after its parameters, publishes each parameter as a node of an OSCQuery server, with its range, unit and choices: no line per parameter. A value a client writes reaches the synth as a move of its knob, so a DAW can record it ([Known issues](#known-issues) for REAPER).
- `/note` is the one node the synth adds: a trigger of two floats, `[pitch, velocity]`, that `processBlock` drains at the start of each block, without allocation.
- `save_state` and `restore_state` keep the settings of the server in the state of the plugin.
- The voice, `SimpleSynthVoice.h`, is the same for both plugins.

Then, in this order:

1. Build both plugins, then play `SimpleSynthOSCQuery` from OSCQuery Inspector, from a terminal with `/note`, from PRISM Automation and in a DAW: [examples/simple_synth/README.md](examples/simple_synth/README.md).
2. The same lines in a plugin of your own: [docs/integration.md](docs/integration.md) adds the module to your CMake project, [docs/plugin.md](docs/plugin.md) explains each line and what else a plugin can declare.
3. The rest, as needed: the table below.

## Documentation

| | |
|---|---|
| [examples/simple_synth/README.md](examples/simple_synth/README.md) | the synth above: build it, play it with `/note`, drive it from OSCQuery Inspector, a terminal, PRISM Automation and a DAW |
| [docs/integration.md](docs/integration.md) | add the module to a CMake project of your own, from the fork at a tag; build the examples of the module |
| [docs/plugin.md](docs/plugin.md) | a plugin: its parameters, nodes of its own and triggers, the publish setting, the instance ID, its state, name and ports |
| [docs/host.md](docs/host.md) | a host of the same program as its plugins: `graph_server`, mount and unmount, the hook of a hub and `set()` |
| [docs/threads.md](docs/threads.md) | what runs on which thread, and what the audio thread runs |
| [docs/check.md](docs/check.md) | check it works: from a terminal, OSCQuery Inspector, PRISM Automation, Max |
| [docs/api.md](docs/api.md) | the API, whole |
| [CHANGELOG.md](CHANGELOG.md) | what each version changes, and what has been tried |

## Platforms

| Platform | Formats | Compiler | Tried |
|---|---|---|---|
| macOS 15, arm64 | VST3, AU, standalone | Apple clang 17 (Xcode 26.3) | built; the tests without a host pass, under ThreadSanitizer too in 0.2.0 |
| Windows 11, x64 | VST3, standalone | MSVC 14.44 (Visual Studio 2022 Build Tools 17.14) | built; the tests without a host pass |
| Linux, x86_64 | VST3, standalone | GCC 14 (Ubuntu 24.04) | built; the tests without a host pass |

One DAW has run the module: REAPER 7.71 on macOS, with the VST3s of `examples/gain` and `examples/simple_synth`. The [CHANGELOG](CHANGELOG.md#tried) says what was tried, and what was not.

## Known issues

- **REAPER records the values a client writes only while the window of the plugin is open.** Seen in REAPER 7.71, its settings left at their defaults, a track in Latch: with the window closed, the parameter follows the client and nothing is recorded; and a parameter that already has an envelope goes back to it at once. The module announces each value as a gesture, window open or not; it is REAPER that ignores it. To record with the window closed, in REAPER: Preferences, Plug-ins, VST, set `Parameter automation notifications` to `Process all notifications` (its default is `Ignore when plug-in window is not open`); tried, all the values are recorded. Other DAWs have not been tried.
- **On Linux, no DAW has run the module.** The tests host the VST3 of the examples there, and pass. The packages a build takes are in [docs/integration.md](docs/integration.md).

## Known limits of 0.2.4

- A choice (`AudioParameterChoice`, published as a string with `VALS`) cannot be bound in PRISM Automation, which binds numbers and booleans only. A client that writes strings (OSCQuery Inspector, Max) controls it.
- On Windows, the mDNS announcement needs the Bonjour service; without it, give the server fixed ports.
- The parameters and the declared nodes are read when the processor is published (its server starts, or a host mounts it): one added later is published at the next start. Parameter groups are not levels of the tree.
- `mount()` on the tree of a host whose server runs on another thread: no client may read that tree meanwhile ([docs/host.md](docs/host.md#mount-and-unmount)). `graph_server` takes care of it.
- A host mounts only the processors of its own program. `graph_server` does not follow a graph by itself: the host calls `add` and `remove`.
- The instance ID of a duplicated track is told apart within one plugin binary only: the VST3 and the AU of one plugin do not see each other.
- Server side only: no client, no bindings between servers.
- With a hook, what a client sees of a plugin is what the host sends by `set()`: a change made in the plugin's own window reaches no client unless the host sends it.
- With a hook, the messages of an OSC bundle a client sends reach the hook one by one, as separate writes: the hook cannot accept or refuse them together. Planned, below.
- With a hook, the reason of a refusal goes to the JUCE log only: its writer sees its node take back its value, not why. Planned, below.
- A web page served from another site, or under a name of the Internet, that of this machine included, cannot be let in: the module has no option for it ([docs/plugin.md](docs/plugin.md#web-pages)).
- A client that reads a few tens of KiB per second or less can be cut while it still reads a large tree: the server gives an answer up once the system has taken nothing more of it for 30 s.
- Projucer is not supported: CMake only.

## Planned

Asked by prism-host, the first host with a hub, for a version after 0.2.4. Nothing changes for it in 0.2.4.

- A bundle received over OSC reaches the hook as one batch, all or nothing: accepted, all its values are taken; refused, none is, and each of its nodes takes back its value.
- The reason of a refusal goes to its writer only, as the message `/host/refused <error> <address>`, as the OSC of prism-host does. `examples/graph_host --hub` publishes a counter at that address today: it will move.

## This folder

| | |
|---|---|
| `ossia_juce/` | the module |
| `docs/` | the documentation |
| `examples/simple_synth/` | the synth of Start here: one polyphonic synth built twice from the same sources, JUCE only and with the module; `/note [pitch, velocity]` plays it |
| `examples/gain/` | a gain, VST3, AU and standalone, with its server, a trigger `/strike [x, y, v]` that plays a click, and a window that shows the publish setting and who publishes |
| `examples/graph_host/` | a host of the same program as its plugins: two gains in an `AudioProcessorGraph`, under `/bol` and `/verre` of one `graph_server`; `--hub` with a hub |
| `CMakeLists.txt` | the tests and the examples, with `-DOSSIA_JUCE=ON`; JUCE 9.0.6 is fetched, pinned by its commit, or taken from `-DFETCHCONTENT_SOURCE_DIR_JUCE=<folder>` |
| `../../tests/Juce/` | the tests without a host, the hosting of the examples' VST3 included (`ossia_JuceTest`), and the server frames of `spec/frames` replayed against the module (`ossia_JuceSpecFramesTest`, macOS and Linux) |

## License

The module is under the license of libossia: LGPLv3, or CeCILL-C (`LICENSE` and `LICENSE.cecill` at the root of the repository). It is linked statically into a plugin: with a closed-source plugin, the LGPL asks that a user can relink it with another version of the library. The plugin itself stays under the license its author chooses for it with JUCE, which has its own terms.
