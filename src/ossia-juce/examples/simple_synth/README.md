# Simple Synth, with and without ossia-juce

A small polyphonic synth written with JUCE: 8 voices, a sawtooth (PolyBLEP) or sine oscillator, an ADSR envelope, a resonant low-pass filter (cutoff, resonance) and a gain. Its parameters live in an `AudioProcessorValueTreeState`.

The same sources build two plugins, VST3 and standalone, and AU on macOS:

| Target | |
|---|---|
| `SimpleSynth` | JUCE only |
| `SimpleSynthOSCQuery` | the same synth, its parameters published over OSCQuery, and a trigger `/note [pitch, velocity]` |

## The difference

Twelve lines of code: they open the [README of the module](../../README.md#start-here-one-synth-with-and-without-the-module), as a diff. To make that diff again from the sources (`unifdef` comes with the command line tools of Xcode on macOS, and as a package on Linux):

```bash
cd src/ossia-juce/examples/simple_synth
for f in SimpleSynthProcessor.h SimpleSynthProcessor.cpp; do diff -u <(unifdef -USIMPLE_SYNTH_OSCQUERY $f) <(unifdef -DSIMPLE_SYNTH_OSCQUERY=1 $f); done
```

## Build

From a clone of the fork, as [docs/integration.md](../../docs/integration.md#the-examples-of-the-module-from-a-clone-of-the-fork) builds the other examples; it says what it takes: read access to the GitLab of PRISM, CMake 3.22 or later, Ninja, git and a C++20 compiler, the shell to run these lines from on Windows, the packages JUCE asks for on Linux. JUCE 9.0.6 and Boost 1.90.0 are downloaded at the first configure.

```sh
git clone https://gitlab.prism.cnrs.fr/labo/outils/libossia.git
cd libossia
git checkout ossia-juce/v0.2.2
git submodule update --init --recursive
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOSSIA_JUCE=ON -DOSSIA_TESTING=ON -DOSSIA_STATIC=ON -DOSSIA_OVERRIDE_PROTOCOLS=OSCQUERY -DOSSIA_DNSSD=ON -DOSSIA_DATAFLOW=OFF -DOSSIA_EDITOR=OFF -DOSSIA_QT=OFF -DOSSIA_C=OFF -DOSSIA_SUBMODULE_AUTOUPDATE=OFF -DBoost_NO_SYSTEM_PATHS=ON -DBoost_NO_BOOST_CMAKE=ON
cmake --build build --target SimpleSynth_VST3 SimpleSynth_Standalone SimpleSynthOSCQuery_VST3 SimpleSynthOSCQuery_Standalone
```

On macOS, add the targets `SimpleSynth_AU` and `SimpleSynthOSCQuery_AU`. The plugins:

| | |
|---|---|
| `build/src/ossia-juce/examples/simple_synth/SimpleSynth_artefacts/Release/` | `VST3/Simple Synth.vst3`, `Standalone/`, `AU/Simple Synth.component` |
| `build/src/ossia-juce/examples/simple_synth/SimpleSynthOSCQuery_artefacts/Release/` | `VST3/Simple Synth OSCQuery.vst3`, `Standalone/`, `AU/Simple Synth OSCQuery.component` |

Copy a VST3 into the folder your DAW scans (on macOS, `~/Library/Audio/Plug-Ins/VST3`), or add this folder to the folders it scans.

## Play it from OSCQuery Inspector

1. Start `Simple Synth OSCQuery`: the standalone, or the plugin on a track of a DAW. Its server starts when the audio starts or when its window opens.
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
5. Move `/cutoff` and `/resonance` while a note sounds. The window of the plugin follows; a DAW sees each value written as a gesture, and can record it as automation (in REAPER, see [Known issues](../../README.md#known-issues)).

## Play it from a terminal

A client that only speaks OSC plays it too: `/note ff <pitch> <velocity>`, sent over UDP to the OSC port of the server.

With `Simple Synth OSCQuery` running and its sound on (the standalone, or the plugin on a track of a DAW whose transport plays), put its HTTP port in `HTTP`: OSCQuery Inspector shows it, and on macOS `dns-sd -L "Simple Synth OSCQuery" _oscjson._tcp` prints it (`can be reached at <host>:<port>`). The next line reads the OSC port in `HOST_INFO`; then the cutoff is read, and middle C sounds for two seconds:

```sh
HTTP=61002
OSC=$(curl -s "http://localhost:$HTTP/?HOST_INFO" | python3 -c 'import json,sys; print(json.load(sys.stdin)["OSC_PORT"])')
curl -s "http://localhost:$HTTP/cutoff?VALUE"
python3 - $OSC <<'EOF'
import socket, struct, sys, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
def note(pitch, velocity):
    s.sendto(b"/note\0\0\0,ff\0" + struct.pack(">ff", pitch, velocity), ("127.0.0.1", int(sys.argv[1])))
note(60, 0.8)
time.sleep(2)
note(60, 0)
EOF
```

The `curl` of `/cutoff` answers `{"VALUE":2000.0}`, the cutoff of a new instance. On Windows, run the same from Git Bash, with `py` for `python3` if needed.

## Drive it from PRISM Automation

[PRISM Automation](https://gitlab.prism.cnrs.fr/labo/outils/prism-automation-plugin) 0.3.0, on another track of the same DAW:

1. Open its editor: `Simple Synth OSCQuery` is among the servers announced, on the left.
2. Select it, then the leaf `cutoff`, check the scale (20 to 20000) and press `BIND`.
3. Play a note, from MIDI or with `/note`, and drag the bar of that slot, or draw an envelope of that slot in the DAW: the cutoff follows, and the filter opens and closes. The DAW sees each value as a gesture on the synth's `Cutoff`.

PRISM Automation binds one number or boolean per slot: `waveform`, a choice, is shown and cannot be bound; `/note`, two values, is played from a client that writes them, such as the Inspector or the terminal above.

## In a DAW

Put `Simple Synth OSCQuery` on an instrument track. MIDI from the track plays it as `/note` does; a second instance appears as `Simple Synth OSCQuery 2`. `Simple Synth` on another track is the same synth without a server: nothing of it appears in the Inspector. The CHANGELOG says which DAWs it has been tried in.

## Tests

`tests/Juce/JuceSynthTest.cpp` (`[synth]`) loads both VST3s as a host loads them, with no DAW, on macOS and Windows:
- `SimpleSynthOSCQuery`: silence, then `/note [60, 0.8]` written by a client, and sound from the next blocks; `[60, 0]`, and silence once the release is over; `/cutoff` written by a client reaches the plugin; its state carries the state of the module.
- `SimpleSynth`: a MIDI note sounds; same parameters as `SimpleSynthOSCQuery`; no state of the module.
