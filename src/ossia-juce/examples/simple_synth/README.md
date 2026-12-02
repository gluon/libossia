# Simple Synth, with and without ossia-juce

A small polyphonic synth written with JUCE: 8 voices, a sawtooth (PolyBLEP) or sine oscillator, an ADSR envelope, a resonant low-pass filter (cutoff, resonance) and a gain. Its parameters live in an `AudioProcessorValueTreeState`.

The same sources build two plugins, VST3 and standalone, and AU on macOS:

| Target | |
|---|---|
| `SimpleSynth` | JUCE only |
| `SimpleSynthOSCQuery` | the same synth, its parameters published over OSCQuery, and a trigger `/note [pitch, velocity]` |

## The difference

Everything that differs between the two plugins is below. One compile definition, `SIMPLE_SYNTH_OSCQUERY`, set by `CMakeLists.txt`, guards the lines marked `ossia-juce` in the sources. This diff is what `unifdef` makes of the sources without the definition, then with it:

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

And in `CMakeLists.txt`, the second target gets the definition and links the module:

```cmake
simple_synth(SimpleSynth "Simple Synth" SmSy 0)
simple_synth(SimpleSynthOSCQuery "Simple Synth OSCQuery" SmSq 1)

  # in simple_synth():
  target_compile_definitions(${target} PRIVATE SIMPLE_SYNTH_OSCQUERY=${oscquery})
  if(oscquery)
    target_link_libraries(${target} PRIVATE ossia_juce ossia)
  endif()
```

That is all: twelve lines of code. The parameters need no line of their own: the module reads them from the processor, with their ranges, units and choices. The voice (`SimpleSynthVoice.h`) is the same for both.

To see the difference again from the sources:

```bash
cd src/ossia-juce/examples/simple_synth
diff -u <(unifdef -USIMPLE_SYNTH_OSCQUERY SimpleSynthProcessor.cpp) <(unifdef -DSIMPLE_SYNTH_OSCQUERY=1 SimpleSynthProcessor.cpp)
```

## Build

From the root of this repository, with CMake 3.22 or later, Ninja and a C++20 compiler. JUCE 9.0.6 is fetched; libossia is built static, with OSCQuery only. Give Boost with `-DBOOST_ROOT` if CMake does not find it.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOSSIA_STATIC=1 -DOSSIA_DATAFLOW=0 -DOSSIA_EDITOR=0 -DOSSIA_QT=0 -DOSSIA_C=0 -DOSSIA_OVERRIDE_PROTOCOLS=OSCQUERY -DOSSIA_DNSSD=1 -DOSSIA_JUCE=1
cmake --build build --target SimpleSynth_VST3 SimpleSynth_Standalone SimpleSynthOSCQuery_VST3 SimpleSynthOSCQuery_Standalone
```

On macOS, add the targets `SimpleSynth_AU` and `SimpleSynthOSCQuery_AU`. The plugins land in `build/src/ossia-juce/examples/simple_synth/SimpleSynth_artefacts/Release/` and `SimpleSynthOSCQuery_artefacts/Release/`.

A plugin of your own, outside this repository, adds the module with `juce_add_module` and links it with `ossia`: see the [README of the module](../../README.md#build).

## Play it from OSCQuery Inspector

1. Start `Simple Synth OSCQuery`: the standalone, or the plugin in a DAW. Its server starts when the audio starts or when its window opens.
2. In OSCQuery Inspector, or any OSCQuery client, the server `Simple Synth OSCQuery` appears. It is announced over mDNS; on Windows, mDNS needs the Bonjour service.
3. Its tree:

   | Node | |
   |---|---|
   | `/waveform` | `s`: `saw` or `sine` |
   | `/attack`, `/decay`, `/release` | `f`, in seconds |
   | `/sustain` | `f`, 0 to 1 |
   | `/cutoff` | `f`, in Hz, 20 to 20000 |
   | `/resonance` | `f`, the Q of the filter, 0.5 to 10 |
   | `/gain` | `f`, in dB, -60 to 6 |
   | `/note` | `ff`, write-only: `[pitch, velocity]` |
   | `/ossia-juce/instance`, `/ossia-juce/publisher`, `/ossia-juce/dropped` | the nodes of the module |

4. Write `/note` with `[60, 0.8]`: middle C sounds, from the next audio block. `[60, 0]` releases it. The pitch is a MIDI note number, rounded; the velocity goes from 0 to 1. Up to 8 notes sound at once.
5. Move `/cutoff` and `/resonance` while a note sounds. The window of the plugin follows; a DAW sees each value written as a gesture, and can record it as automation.

A client that only speaks OSC plays it too: `/note ff 60 0.8` to the UDP port the server announces (`OSC_PORT` in `HOST_INFO`).

Both plugins also play from MIDI: a keyboard, or a track of the DAW.

## Tests

`tests/Juce/JuceSynthTest.cpp` (`[synth]`) loads both VST3s as a host loads them, with no DAW, on macOS and Windows:
- `SimpleSynthOSCQuery`: silence, then `/note [60, 0.8]` written by a client, and sound from the next blocks; `[60, 0]`, and silence once the release is over; `/cutoff` written by a client reaches the plugin; its state carries the state of the module.
- `SimpleSynth`: a MIDI note sounds; same parameters as `SimpleSynthOSCQuery`; no state of the module.
