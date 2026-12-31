# A host with ossia-juce

A host of the same program as its plugins builds each `AudioProcessor` itself (as prism-host does) instead of loading it from a VST3 or AU file. Such a host publishes all its plugins with one OSCQuery server, `graph_server`, each under a name. A plugin loaded from a file has its own copy of the module, publishes itself, and cannot be mounted.

## graph_server

```cpp
ossia::juce::graph_server server{{.name = "prism-host"}};

auto node = graph.addNode(std::make_unique<SolidProcessor>());
server.add(*node->getProcessor(), "bol");      // /bol/..., before the graph prepares it
server.start();
...
server.remove(*node->getProcessor());           // or destroy the processor: it leaves the tree
```

- `add(processor, name)` mounts the processor under `/<name>`: `/bol/gain`, `/bol/ossia-juce/instance`... A name taken gets `_2`, `_3`. `add` returns the path, or an empty string for a processor that carries no `parameter_server` (a processor without the module) or that another host mounted. A processor mounted already keeps its path.
- Mount it before its first `prepareToPlay`, or in the same pass of the message thread as its creation: a plugin in `publish::automatic` then never starts its own server. Mounted later, its server stops.
- `remove(processor)` unmounts it. A processor destroyed without `remove` (the graph destroyed its node) leaves the tree by itself, through the destructor of its `parameter_server`. A `graph_server` destroyed unmounts all it mounted.
- The tree changes on the network thread of the server, which also answers clients: a client never reads a node while it is removed.
- `graph_server` does not follow a graph by itself: the host calls `add` and `remove`.
- `start()` throws when a fixed port cannot be listened on, and says which ([plugin.md](plugin.md), Name and ports). `name()`, `osc_port()` and `ws_port()` say what it uses.

What the publish setting of each plugin does once mounted ([plugin.md](plugin.md)):

| Publish | The plugin's own server | The host |
|---|---|---|
| `automatic` | stops, or does not start; starts again when used, after `remove` | publishes it |
| `yes` | runs too | publishes it |
| `no` | never runs | publishes it |

`examples/graph_host` does it with two instances of the example's gain, under `/bol` and `/verre` of one server.

## Without a hook

A processor added without a hook is published as by its own server:

- a value a client writes to a parameter is applied on the message thread as a gesture; of a burst, the last value;
- a value node gets it in its callback; a trigger goes into its queue, for the audio thread;
- the module reads the parameters and sends what changed, every 10 ms at most per parameter;
- a value written goes to the other clients, not back to its writer.

## With a hook: a host whose hub judges every message

A hub that validates every write before it reaches a plugin (prism-host) gives `add` a hook. The hook is optional: without it, nothing above changes, and a plugin in a DAW never sees one.

| Use | A value a client writes | Tests |
|---|---|---|
| A plugin alone in a DAW | applied by the plugin, as a gesture; of a burst, the last value | `[write]`, `[burst]`, `[r1]`, `[r2]` |
| A host without a hub: `add(processor, name)` | applied by the plugin, as from its own server | `[graph]`, `[graph-burst]` |
| A host with a hub: `add(processor, name, hook)` | given to the hub, which applies it by its own means | `[hook]`, `[hook-r1]`, `[hook-refuse]`, `[hook-readback]`, `[hook-queue]`, `[hook-churn]`, `[hook-written]`, `[hook-calls]`, `[hook-strings]` |

```cpp
auto hook = [&](const ossia::juce::write& w) -> std::optional<std::string> {
  // w.address, w.v, w.written, w.client, w.arrived
  return hub.handle(w.address, w.written);    // nullopt: accepted; a string: refused, and why
};
server.add(*node->getProcessor(), "bol", hook);
server.add_value("/host/audio", std::string{"start"}, ossia::juce::access::read_write, hook);
server.set("/bol/gain", -6.f);                // the host writes the tree; every client gets it
server.emit("/bol/solid/strike", std::vector<float>{x, y, v}); // a trigger that came by another way
```

With a hook, what changes:

- Every value a client writes to the processor goes to the hook instead of the plugin, triggers included: one call per message, never merged, in the order the server received them across all nodes of the server, on the message thread. The hook gets the full address (`/bol/gain`), the value the node would take, the one the client wrote ([below](#the-value-a-hook-gets)), who the client is and when its write arrived.
- Accepted (the hook returns `std::nullopt`): the node keeps the value, and the other clients that listen get it, not its writer.
- Refused (the hook returns the reason): no other client sees the value, and the node takes back the value it had, which goes to every client that listens, its writer included. The reason goes to the JUCE log, at most once a second per address. A hook that throws refuses.
- The module no longer reads the parameters and nodes of the plugin: the host writes them with `set(address, value)`, which sends to every client that listens. The nodes of the module (`/ossia-juce/...`) are still read. `set()` runs on any thread but the audio thread, the hook included, with no 10 ms cap: the host decides how often. Called by a hook on the node it judges, the value of `set()` stands, whatever the verdict.
- The plugin's own server does not run while the host publishes it, whatever its publish mode.
- A change made in the plugin's own window reaches no client unless the host sends it by `set()`.
- The writes wait for the hook in a queue of `options::write_queue` values (4096 by default). Beyond it, a write is dropped, counted by `dropped_writes()`, and its node goes back to its value. Stopping the server drops the writes that wait.

### The value a hook gets

Two values, `write::v` and `write::written`. `v` is what the node takes: clipped to its `RANGE`, converted to its type. `written` is what the client wrote: a client writes +20 dB to a gain that stops at +6, `v` is 6 and `written` is 20; it writes the text `loud`, `v` is the value the node has and `written` is `loud`. A hub that refuses what is out of range looks at `written`:

```cpp
if(auto* db = std::get_if<float>(&w.written); !db || *db > 6.f)
  return "value out of range [-60, 6]";
```

Many OSC clients send 1 as an int: a hub that wants a float accepts an int in `written` too, or looks at `v`. Accepted, the node takes `v`: a value out of range that the hub lets through is clipped, for every client.

A hook of two arguments, `(address, v)`, gets `v` only, as before 0.3.0.

### Triggers

Clients listen to a trigger as they do to a value (`LISTEN_CALLS`, rule R20 of `spec/`), unless `add_trigger` said no.

- A trigger a client writes waits for the hook: nothing is sent before. Accepted, it goes to the other clients that listen, never to its writer; refused, to nobody. Its place among the values of a bundle is lost: it leaves when it is accepted.
- The hook has 5 s from its arrival. Past that, the server has refused it: the hook is not called, and `dropped_writes()` counts it. At most 4096 triggers wait.
- `emit(address, v)` sends a trigger of the host to every client that listens. It is for what reached the host by another way, its own WebSocket or OSC server: a trigger of a client of this server is sent on by the module, and `emit()` would send it twice.
- Nothing is left to read: a client that comes later sees no trigger.

### What does not change

The tree, the types and ranges of the nodes, the nodes of the module, the announcement, the threads of the server.

## Nodes of the host

```cpp
server.add_value("/host/refused", 0, ossia::juce::access::read);                     // no hook
server.add_value("/host/audio", std::string{"start"}, ossia::juce::access::read_write, hook);
```

`add_value(path, initial, access, hook, info)` adds a node of the host itself. What clients write to it goes to its hook, if any, as above; the host changes it by `set()`. Under the name of a processor (`/bol/stats/x`), it leaves with the processor. It throws for a `std::monostate` initial value, or a path that has a node already.

## mount and unmount

`graph_server` is built on two functions, for a host that has a libossia device of its own:

```cpp
bool mount(juce::AudioProcessor& processor, ossia::net::node_base& under);
void unmount(juce::AudioProcessor& processor);
```

`mount` builds the parameters and nodes of the processor under `under`, pushes their values into them, and sends to the plugin what the host's server receives, as without a hook. It returns false for a processor without a `parameter_server`, or mounted already. Call both on the message thread. They change the host's tree on the calling thread, while the server of the host usually reads it from another:

- `unmount`, or the destruction of a mounted processor: nothing to do. Clients may write to its nodes and read them meanwhile. It returns once no message is being applied to the processor: a callback the host itself added to one of those nodes must not wait for the message thread.
- `mount`: a client that reads a node while its attributes are being set can crash the host. A host whose server runs on another thread keeps the two apart, as `graph_server` does by changing its tree on its network thread.

## examples/graph_host

```sh
OssiaJuceGraphHost [--no-audio] [--seconds N] [--hub]
```

Two instances of the example's gain in an `AudioProcessorGraph`, under `/bol` and `/verre` of one `graph_server`, on the default audio output. It prints the name and the ports of its server, and stops after `N` seconds, or at Ctrl-C.

- Without `--hub`, a write reaches its processor as in a DAW.
- With `--hub`, every write goes to a hub on the message thread: it refuses a gain above 0 dB, applies the rest to the processors, sends their meters by `set()`, and counts its refusals under `/host/refused`.
- `--no-audio` opens no audio device.
