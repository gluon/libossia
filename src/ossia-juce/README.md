# ossia-juce

A JUCE module that publishes the parameters of an `AudioProcessor` over [OSCQuery](https://github.com/Vidvox/OSCQueryProposal), with libossia. A client (OSCQuery Inspector, Max, TouchDesigner, PRISM Automation) reads the tree, listens to values and writes them. A value a client writes reaches the plugin as if someone turned the knob: the host sees it, and can record it as automation.

Version 0.1.0, server side only. macOS and Windows: VST3 and standalone, and AU on macOS.

## Use

One line, a member of the processor, declared after what owns the parameters (an `AudioProcessorValueTreeState`):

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

### Nodes of the plugin

Next to its parameters, the plugin declares nodes of its own, before it is published (in its constructor):

```cpp
// A value: a type (from the initial value), an access, a callback
ossia::juce::value_node& hardness = oscquery.add_value(
    "solid/hardness", 0.5f, ossia::juce::access::read_write,
    [this](const ossia::juce::value& v) { /* message thread */ },
    {.min = 0.f, .max = 1.f, .description = "Hardness"});

// A trigger: [x, y, v], delivered to the audio thread
ossia::juce::trigger<3>& strike = oscquery.add_trigger<3>("solid/strike", 64);

void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
{
  strike.drain([this](const std::array<float, 3>& s) { /* x, y, v */ });
  ...
}
```

- A value node is published as a parameter: `float` (`f`), `int` (`i`), `bool`, `std::string` (`s`), or a `std::vector<float>` (`ff`, `fff`, `ffff` for 2 to 4 floats, a list otherwise). `node_info` gives its `RANGE` and `DESCRIPTION`. A value a client writes reaches the callback on the message thread; of several values written between two passes of the message loop, the last one. `set()` changes the value clients see, from any thread but the audio thread.
- A trigger is an impulse (`trigger<0>`, `TYPE` `I`) or 1 to 4 floats. Each message a client writes is one trigger, never merged with another, in the order they arrived. It goes through a queue of fixed size (64 by default, at least 2): after the declaration nothing allocates or waits, and `drain()` is safe on the audio thread. A full queue refuses the trigger and counts it: `dropped()`, and the node `/ossia-juce/dropped`. A plugin that processes no audio (transport stopped, bypassed) does not drain its queue: it fills, then counts its losses.

### The nodes of the module

| Node | |
|---|---|
| `/ossia-juce/instance` | `s`, read-only: the ID of the instance, 32 hexadecimal digits drawn at construction, kept in the state |
| `/ossia-juce/publisher` | `s`, read-only: `plugin`, `host`, `plugin+host` or `none` |
| `/ossia-juce/dropped` | `i`, read-only: the triggers refused by a full queue since construction |

An address of the plugin under `ossia-juce/` is moved to `_ossia-juce/`.

### Publish, and the state

`options::publish_mode` says whether the plugin's own server publishes it:

| | The plugin's server | A host of the same program that mounts it |
|---|---|---|
| `automatic` (default) | starts when the plugin is used, unless a host mounted it; a mount stops it | publishes it |
| `yes` | starts when the plugin is used, mounted or not | publishes it too |
| `no` | never starts, `start()` included | publishes it |

The plugin keeps the state of the module (the publish mode, the instance ID, the name and the ports) with two lines:

```cpp
void getStateInformation(juce::MemoryBlock& data) override
{
  auto state = parameters.copyState();
  oscquery.save_state(state);           // a child "ossia-juce"
  ...
}
void setStateInformation(const void* data, int size) override
{
  ...
  oscquery.restore_state(state);
  parameters.replaceState(state);
}
```

A session reopened finds the same instance ID. A track duplicated in a DAW copies the state: the copy keeps an ID of its own, when the original runs in the same plugin binary.

### The host side

A host of the same program as its plugins (it builds each `AudioProcessor` itself, as prism-host does, and does not load it from a VST3 or AU file) publishes them with one server:

```cpp
ossia::juce::graph_server server{{.name = "prism-host"}};

auto node = graph.addNode(std::make_unique<SolidProcessor>());
server.add(*node->getProcessor(), "bol");      // /bol/..., before the graph prepares it
server.start();
...
server.remove(*node->getProcessor());           // or destroy the processor: it leaves the tree
```

- Each processor is mounted under its name; a name taken gets `_2`, `_3`. `add` returns the path, or an empty string for a processor that carries no `parameter_server`.
- Mounted before its first `prepareToPlay` (or in the same pass of the message thread as its creation), a plugin in `automatic` never starts its own server.
- The tree changes on the network thread of the server, which also answers clients.
- Without a hook, a value written by a client goes to the plugin as from its own server: a parameter as a gesture (of a burst, the last value), a value node to its callback, a trigger into its queue.
- A host that has a libossia device of its own calls the brick below, `mount(processor, node)` and `unmount(processor)`. They change the host's tree on the calling thread.

`examples/graph_host` does it with two instances of the example's gain.

### A host with a hub: the hook

The hook is optional. Without it, `graph_server` behaves as above, and a plugin in a DAW never sees one. Each of the three uses keeps its tests:

| Use | A value a client writes | Tests |
|---|---|---|
| A plugin alone in a DAW | applied by the plugin, as a gesture; of a burst, the last value | `[write]`, `[burst]`, `[r1]`, `[r2]` |
| A host without a hub: `add(processor, name)` | applied by the plugin, as from its own server | `[graph]`, `[graph-burst]` |
| A host with a hub: `add(processor, name, hook)` | given to the hub, which applies it by its own means | `[hook]`, `[hook-r1]`, `[hook-refuse]`, `[hook-readback]`, `[hook-queue]`, `[hook-churn]` |

```cpp
auto hook = [&](std::string_view address, const ossia::juce::value& v) -> std::optional<std::string> {
  return hub.handle(address, v);              // nullopt: accepted; a string: refused, and why
};
server.add(*node->getProcessor(), "bol", hook);
server.add_value("/host/audio", std::string{"start"}, ossia::juce::access::read_write, hook);
server.set("/bol/gain", -6.f);                // the host writes the tree; every client gets it
```

- Every value a client writes to a node with a hook goes to the hook instead of the plugin, triggers included: one call per message, never merged, in the order the server received them across all nodes, on the message thread.
- Accepted: the node keeps the value, and the other clients that listen get it, not its writer (R1). Refused: no other client sees it, and the node takes back the value it had, which goes to every client that listens, its writer included. The reason goes to the JUCE log, at most once a second per address. A hook that throws refuses.
- The module no longer reads the parameters and nodes of a plugin mounted with a hook: the host writes them with `set(address, value)`, which sends to every client that listens. The nodes of the module (`/ossia-juce/...`) are still read. `set()` runs on any thread but the audio thread, with no 10 ms cap: the host decides how often.
- The plugin's own server does not run while a host with a hook publishes it, whatever its publish mode.
- `add_value(path, initial, access, hook, info)` adds a node of the host, with or without a hook.
- The writes wait in a queue of `options::write_queue` values (4096 by default). Beyond it, a write is dropped, counted by `dropped_writes()`, and its node goes back to its value. Stopping the server drops the writes that wait.

`examples/graph_host --hub` refuses a gain above 0 dB, applies the rest to the processors, sends their meters by `set()` and counts its refusals under `/host/refused`.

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

- The audio thread runs no code of the module, but `trigger::drain`, which takes from a queue and allocates nothing.
- One thread per plugin binary reads the parameters of every instance every 2 ms, and sends what changed: at most one value per parameter every 10 ms, the first of a burst at once, the last one always. The parameters of JUCE keep their value in a `std::atomic<float>`: reading them from that thread is safe. A parameter class of your own is read through its `getValue()`, which must then be safe to call from another thread.
- The network thread of libossia, one per binary, receives what clients write, and pushes the triggers into their queues.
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
- The parameters and the declared nodes are read when the processor is published (its server starts, or a host mounts it): one added later is published at the next start. Parameter groups are not levels of the tree.
- A host mounts only the processors of its own program. `graph_server` does not follow a graph by itself: the host calls `add` and `remove`.
- Server side only: no client, no bindings between servers.
- With a hook, what a client sees of a plugin is what the host sends by `set()`: a change made in the plugin's own window reaches no client unless the host sends it.
- With a hook, the messages of an OSC bundle a client sends reach the hook one by one, as separate writes: the hook cannot accept or refuse them together. Planned for 0.1.1.
- With a hook, the reason of a refusal goes to the JUCE log only: its writer sees its node take back its value, not why. Planned for 0.1.1.

## Planned for 0.1.1

Asked by prism-host, the first host with a hub (D-0143 of PRISM). Nothing changes for it in 0.1.0.

- A bundle received over OSC reaches the hook as one batch, all or nothing: accepted, all its values are taken; refused, none is, and each of its nodes takes back its value.
- The reason of a refusal goes to its writer only, as the message `/host/refused <error> <address>`, as the OSC of prism-host does.

## This folder

| | |
|---|---|
| `ossia_juce/` | the module |
| `examples/gain/` | a gain, VST3, AU and standalone, with its server, a trigger `/strike [x, y, v]` that plays a click, and a window that shows the publish mode and who publishes |
| `examples/simple_synth/` | a small polyphonic synth built twice from the same sources, JUCE only and with the module: the difference fits in twelve lines, shown in its README; `/note [pitch, velocity]` plays it |
| `examples/graph_host/` | a host of the same program as its plugins: two gains in an `AudioProcessorGraph`, under `/bol` and `/verre` of one `graph_server`; `--hub` with a hub |
| `CMakeLists.txt` | the tests and the example, with `-DOSSIA_JUCE=ON`; JUCE 9.0.6 is fetched, pinned by its commit, or taken from `-DFETCHCONTENT_SOURCE_DIR_JUCE=<folder>` |
| `../../tests/Juce/` | the tests without a DAW, the hosting of the example's VST3 included (`ossia_JuceTest`), and the server frames of `spec/frames` replayed against the module (`ossia_JuceSpecFramesTest`, macOS and Linux) |

## License

The module is under the license of libossia: LGPLv3, or CeCILL-C. It is linked statically into a plugin: with a closed-source plugin, the LGPL asks that a user can relink it with another version of the library. JUCE has its own license.
