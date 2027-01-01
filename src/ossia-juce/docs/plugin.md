# A plugin with ossia-juce

## Publish its parameters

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

- A meter (category `inputMeter`, `outputMeter`, ...) is read-only (`ACCESS` 1); the others are read and written (`ACCESS` 3).
- The name of a parameter is its `DESCRIPTION`.
- An ID that holds a character an OSC address cannot (` #*,?[]{}`) has it replaced by `_`; a `/` makes a level of the tree.
- Parameter groups are not levels of the tree.

A value a client writes reaches the parameter on the message thread as a gesture: `beginChangeGesture()`, `setValueNotifyingHost()`, `endChangeGesture()`. The host sees it as if someone turned the knob, and can record it as automation (in REAPER, see [Known issues](../README.md#known-issues)). Of several values written to a parameter between two passes of the message loop, the last one.

A value written by a client goes to the other clients that listen, not back to its writer. If the parameter takes another value (an int rounded, a value snapped to its interval, out of its range), that one goes to every client, the writer included.

A value the plugin or the host gives a parameter goes to every client that listens: at most one value per parameter every 10 ms (`options::send_interval_ms`), the first of a burst at once, the last one always. A value a client writes does not restart that interval: the next value of the plugin or the host waits for its end, and a value of theirs still waiting when the client writes never leaves.

## Nodes that are not parameters

Next to its parameters, the plugin declares nodes of its own, before it is published (in its constructor, or as members after `oscquery`):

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

### Value nodes

- Published as a parameter, its type from the initial value: `float` (`f`), `int` (`i`), `bool` (`T` or `F`), `std::string` (`s`), a `std::vector<float>` (`ff`, `fff`, `ffff` for 2 to 4 floats, a list otherwise), or a `std::vector<std::string>` (a list of `s`). A list has the `TYPE` of the value it holds: the number of strings may change.
- `node_info` gives its `RANGE` (`min`, `max`), its `VALS` (`values`, for a string) and its `DESCRIPTION`.
- A value a client writes reaches the callback on the message thread; of several values written between two passes of the message loop, the last one. A read-only node never calls it.
- `set()` changes the value clients see, from any thread but the audio thread; `get()` reads the value, the last one `set()` gave or a client wrote.

### Triggers

- An impulse (`trigger<0>`, `TYPE` `I`) or 1 to 4 floats (`trigger<1>` to `trigger<4>`).
- Each message a client writes is one trigger, never merged with another, in the order they arrived.
- It goes through a queue of fixed size, given at declaration (64 by default, at least 2): after the declaration nothing allocates or waits, and `drain()` is safe on the audio thread.
- A full queue refuses the trigger and counts it: `dropped()`, and the node `/ossia-juce/dropped`. A plugin that processes no audio (transport stopped, bypassed) does not drain its queue: it fills, then counts its losses.
- Clients may listen to it: each trigger a client writes goes to the other clients that listen, in order, never merged, as the plugin receives it. Nothing is left to read. The node says so (`LISTEN_CALLS` true); `add_trigger<3>("solid/strike", 64, false)` declares one that no client listens to.

## The nodes of the module

| Node | |
|---|---|
| `/ossia-juce/instance` | `s`, read-only: the instance ID |
| `/ossia-juce/publisher` | `s`, read-only: who publishes the instance, `plugin`, `host`, `plugin+host` or `none` |
| `/ossia-juce/dropped` | `i`, read-only: the triggers refused by a full queue since construction |

An address of the plugin under `ossia-juce/` is moved to `_ossia-juce/`.

## The instance ID

32 hexadecimal digits, drawn when the processor is built, published as `/ossia-juce/instance`, kept in the state (`save_state`). A session reopened finds the same ID, so a client tells one instance from another from one session to the next, whatever the name or the port of its server.

A track duplicated in a DAW copies the state, and so the ID: when the original runs in the same plugin binary, the copy draws an ID of its own. The VST3 and the AU of one plugin are two binaries and do not see each other: a copy made from one format to the other may keep the same ID.

## The publish setting

`options::publish_mode` says whether the plugin's own server publishes it:

| | The plugin's server | A host of the same program that mounts it |
|---|---|---|
| `automatic` (default) | starts when the plugin is used, unless a host mounted it; a mount stops it | publishes it |
| `yes` | starts when the plugin is used, mounted or not | publishes it too |
| `no` | never starts, `start()` included | publishes it |

In a DAW, which loads the plugin from a VST3 or AU file, nothing mounts it: `automatic` and `yes` publish, `no` does not. A host of the same program (it builds the `AudioProcessor` itself, as prism-host does) mounts it: [host.md](host.md).

`set_options()` changes it while the plugin runs; `who_publishes()` and `/ossia-juce/publisher` say who publishes now.

## The state

The plugin keeps the state of the module (the publish mode, the instance ID, the name and the ports) with two lines:

```cpp
void getStateInformation(juce::MemoryBlock& data) override
{
  auto state = parameters.copyState();
  oscquery.save_state(state);           // a child "ossia-juce"
  copyXmlToBinary(*state.createXml(), data);
}
void setStateInformation(const void* data, int size) override
{
  if(auto xml = getXmlFromBinary(data, size))
  {
    auto state = juce::ValueTree::fromXml(*xml);
    oscquery.restore_state(state);      // nothing when state has no "ossia-juce" child
    parameters.replaceState(state);
  }
}
```

## When it starts

Nothing happens when the processor is built: no socket, no thread, nothing announced while a host scans the plugin. The server starts at the first `prepareToPlay`, or when the editor opens. An application, or a plugin that wants it otherwise, sets `start_when_used` to false and calls `start()`. `stop()` stops it: no socket, no announcement.

The parameters and the declared nodes are read when the processor is published (its server starts, or a host mounts it): one added later is published at the next start.

## Name and ports

```cpp
ossia::juce::parameter_server oscquery{*this, {.name = "My Gain", .ws_port = 5678}};
```

- `name`: the `NAME` of the server and its mDNS instance. By default, the name of the processor, then `" 2"`, `" 3"`... for the other instances of the same binary running at the same time. A client finds a server by its name: to keep it from one session to the next, keep it in the state and give it back with `set_options()`, as `examples/gain` does.
- `osc_port` (UDP) and `ws_port` (WebSocket and HTTP): 0 by default, chosen by the system, and announced over mDNS and in `HOST_INFO`. A fixed port is for a client that does not use mDNS, or a machine without it (Windows without the Bonjour service).
- `start()` throws when a fixed port cannot be listened on, a `std::exception` whose `what()` a host can show. The message names the port: `port 5678 (WebSocket and HTTP) is in use by another server or program`. A server that starts by itself (`start_when_used`) writes it to the JUCE log, and does not run; it does not try again.

`name()`, `osc_port()` and `ws_port()` say what a running server uses.

## Web pages

A browser lets the page of any site open a WebSocket to `127.0.0.1`. The server of a plugin, and that of a host (`graph_server`), look at where a page comes from:

| What asks | Over HTTP | Over the WebSocket |
|---|---|---|
| a program that is not a browser: OSCQuery Inspector, Max, TouchDesigner, PRISM Automation, `curl` | answered | opens |
| a page served from this machine or its local network, `http://localhost:8000` | answered | opens |
| a page of an application, `app://`, or `file://` in the `jweb` of Max on macOS | answered | opens |
| a page whose origin is `null`: opened from a file in a browser, but also a frame any site can make | answered | 403 |
| a page of another site, or served under a name of the Internet, that of this machine included | 403 | 403 |

Over HTTP, a request whose `Host` is a name of the Internet is refused too, whatever asks, except the name of this machine for a program. Use the address, the short name or the name in `.local`. The rule is that of libossia, `web_origin.hpp`; the module has no option to change it.

## The examples

- `examples/gain`: a gain, with `/strike [x, y, v]`, a trigger that plays a click, and a window that shows the publish mode, who publishes, the server, the instance ID and the strikes dropped.
- `examples/simple_synth`: a polyphonic synth built twice from the same sources, JUCE only and with the module; its README shows the difference, twelve lines. `/note [pitch, velocity]` plays it.
