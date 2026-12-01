# ossia-juce

A JUCE module that publishes the parameters of an `AudioProcessor` over [OSCQuery](https://github.com/Vidvox/OSCQueryProposal), with libossia. A client (OSCQuery Inspector, Max, TouchDesigner, PRISM Automation) reads the tree, listens to values and writes them. A value a client writes reaches the plugin as if someone turned the knob: the host sees it, and can record it as automation.

Version 0.1.0, server side only. macOS and Windows: VST3 and standalone, and AU on macOS.

## Use

One line, a member of the processor:

```cpp
ossia::juce::parameter_server oscquery{*this};
```

Each parameter of the processor (`getParameters()`, those of an `AudioProcessorValueTreeState` included) is a node whose path is its parameter ID:

| Parameter | OSCQuery |
|---|---|
| `AudioParameterFloat` | `f`, in its unit, `RANGE` from its range; `UNIT` for the labels `dB`, `Hz`, `ms` |
| `AudioParameterInt` | `i`, with its range |
| `AudioParameterBool` | `T` or `F` |
| `AudioParameterChoice` | `s`, the name of the choice, `VALS` the names |
| any other parameter | `f`, normalised from 0 to 1 |

A meter (category `inputMeter`, `outputMeter`, ...) is read-only (`ACCESS` 1); the others are read and written (`ACCESS` 3). The name of a parameter is its `DESCRIPTION`. An ID that holds a character an OSC address cannot (` #*,?[]{}`) has it replaced by `_`; a `/` makes a level of the tree.

### When it starts

Nothing happens when the processor is built: no socket, no thread, nothing announced while a host scans the plugin. The server starts at the first `prepareToPlay`, or when the editor opens. An application, or a plugin that wants it otherwise, sets `start_when_used` to false and calls `start()`.

### Name and ports

```cpp
ossia::juce::parameter_server oscquery{*this, {.name = "My Gain", .ws_port = 5678}};
```

- `name`: the `NAME` of the server and its mDNS instance. By default, the name of the processor, then `" 2"`, `" 3"`... for the other instances of the same binary running at the same time. A client finds a server by its name: to keep it from one session to the next, keep it in the state of the plugin and give it back with `set_options()`, as `examples/gain` does.
- `osc_port`, `ws_port`: 0 by default, chosen by the system and announced over mDNS and in `HOST_INFO`. A fixed port is for a client that does not use mDNS.

`name()`, `osc_port()` and `ws_port()` say what a running server uses.

### Threads

- The audio thread runs no code of the module.
- One thread per plugin binary reads the parameters of every instance every 2 ms, and sends what changed: at most one value per parameter every 10 ms, the first of a burst at once, the last one always. The parameters of JUCE keep their value in a `std::atomic<float>`: reading them from that thread is safe. A parameter class of your own is read through its `getValue()`, which must then be safe to call from another thread.
- The network thread of libossia, one per binary, receives what clients write.
- The message thread applies each value a client writes as a gesture: `beginChangeGesture()`, `setValueNotifyingHost()`, `endChangeGesture()`. Of several values written to a parameter between two passes of the message loop, the last one.

A value written by a client goes to the other clients that listen, not back to its writer. If the parameter takes another value (an int rounded, a value snapped to its interval, out of its range), that one goes to every client, the writer included.

Build the processor, start, stop and destroy the server on the message thread.

## Build

The module needs libossia built as a static library with OSCQuery, and C++20 for the translation unit of the module. With CMake and this repository as a submodule:

```cmake
include(third_party/libossia/tools/prism/Libossia.cmake)   # or add_subdirectory of libossia, your way
juce_add_module(third_party/libossia/src/ossia-juce/ossia_juce)
target_link_libraries(MyPlugin PRIVATE ossia_juce ossia)
```

On Windows:

- The module calls `WSAStartup` itself, once per plugin binary, and `WSACleanup` when its last server is gone: libossia leaves it to the application, and a standalone or a host that has not called it would get no socket.
- libossia exports `NOMINMAX`, `WIN32_LEAN_AND_MEAN` and `_CRT_SECURE_NO_WARNINGS` to whatever links it, the module included.
- Inside the libossia tree (its own tests and example, `OSSIA_JUCE=ON`), libossia compiles with `-DNOGDI`, which takes `wingdi.h` away from JUCE: `src/ossia-juce` and `tests/Juce` remove that flag for their targets. A product that adds libossia as a subdirectory does not inherit it.

Two plugins that each carry libossia and Boost may end up in one host process. On macOS, export the entry points of each plugin binary and nothing else, as `examples/gain/CMakeLists.txt` does; otherwise the dynamic loader merges weak symbols of the two copies.

Projucer: not supported in 0.1.0. A Projucer project would need libossia built beforehand, in the `libs` folder of the module.

## Known limits of 0.1.0

- A choice is not controllable from PRISM Automation 0.1.0, which does not bind string enumerations. A client that writes strings controls it.
- On Windows, the mDNS announcement needs the Bonjour service; without it, give a fixed port.
- The parameters are read when the server starts: a parameter added later is published at the next start. Parameter groups are not levels of the tree.
- Server side only: no client, no bindings between servers.

## This folder

| | |
|---|---|
| `ossia_juce/` | the module |
| `examples/gain/` | a gain, VST3, AU and standalone, with its server |
| `CMakeLists.txt` | the tests and the example, with `-DOSSIA_JUCE=ON`; JUCE 9.0.6 is fetched, pinned by its commit, or taken from `-DFETCHCONTENT_SOURCE_DIR_JUCE=<folder>` |
| `../../tests/Juce/` | the tests without a DAW, the hosting of the example's VST3 included (`ossia_JuceTest`), and the server frames of `spec/frames` replayed against the module (`ossia_JuceSpecFramesTest`, macOS and Linux) |

## License

The module is under the license of libossia: LGPLv3, or CeCILL-C. It is linked statically into a plugin: with a closed-source plugin, the LGPL asks that a user can relink it with another version of the library. JUCE has its own license.
