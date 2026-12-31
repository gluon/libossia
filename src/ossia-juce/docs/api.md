# API reference, 0.2.5

Everything is in `namespace ossia::juce`, declared in `ossia_juce/ossia_juce.h` (with `ossia_juce/ossia_juce_queue.h`). With `juce_generate_juce_header`, `#include <JuceHeader.h>` brings it; otherwise `#include <ossia_juce/ossia_juce.h>`. The threads of each call are in [threads.md](threads.md).

## Enumerations

```cpp
enum class publish { automatic, yes, no };
```

Whether the plugin's own server publishes it ([plugin.md](plugin.md), The publish setting).

| | |
|---|---|
| `automatic` | the plugin publishes, unless a host of the same program mounted it (default) |
| `yes` | the plugin publishes, mounted or not |
| `no` | the plugin's own server never runs; a host may mount it |

```cpp
enum class access { read, write, read_write };
```

What clients may do with a node: `ACCESS` 1, 2, 3.

```cpp
enum class publisher { none, plugin, host, plugin_and_host };
```

Who publishes an instance now; `/ossia-juce/publisher` gives it as `none`, `plugin`, `host`, `plugin+host`.

## options

```cpp
struct options
{
  std::string name;
  uint16_t osc_port = 0;
  uint16_t ws_port = 0;
  bool start_when_used = true;
  publish publish_mode = publish::automatic;
  int send_interval_ms = 10;
  int write_queue = 4096;
};
```

| Member | |
|---|---|
| `name` | the name of the server: `NAME` in `HOST_INFO`, the mDNS instance. Empty: the name of the processor, with `" 2"`, `" 3"`... for the next instances of the same binary that run at the same time |
| `osc_port` | the OSC (UDP) port. 0: chosen by the system, announced over mDNS and in `HOST_INFO` |
| `ws_port` | the WebSocket and HTTP port. 0: as above |
| `start_when_used` | true: the server starts when the plugin is used, at its first `prepareToPlay` or when its editor opens, never while a host scans it. false: at `start()` only |
| `publish_mode` | the publish setting. Ignored by `graph_server` |
| `send_interval_ms` | at most one value of a parameter or node goes to the clients per this many milliseconds: the first of a burst at once, the last one always. A value a client writes does not restart it: the next value of the host waits for its end. 0: each change leaves when the send thread reads it, every 2 ms. Ignored by `graph_server`: the processors it mounts keep their own. `set_options` applies it at once, without restarting the server |
| `write_queue` | `graph_server` only: how many writes of clients may wait for the hooks. A write beyond is dropped and counted (`dropped_writes()`) |

## value and node_info

```cpp
using value = std::variant<
    std::monostate, float, int, bool, std::string, std::vector<float>, std::vector<std::string>>;
```

The value of a node the plugin or the host declares: what a callback or a hook receives, what `set()` takes. The alternative of the initial value is the type of the node: `float` (`f`), `int` (`i`), `bool` (`T`/`F`), `std::string` (`s`), `std::vector<float>` (`ff`, `fff`, `ffff` for 2 to 4 floats, a list otherwise), `std::vector<std::string>` (a list of `s`). `std::monostate` is an impulse, as a hook receives it; never an initial value.

```cpp
struct node_info
{
  std::optional<float> min, max;
  std::vector<std::string> values;
  std::string description;
};
```

What a declared node publishes besides its type and value: `RANGE` of a float or an int (`min`, `max`), `VALS` of a string (`values`), `DESCRIPTION`.

## write

```cpp
struct write
{
  std::string_view address;
  const value& v;
  const value& written;
  std::string_view client;
  std::chrono::steady_clock::time_point arrived;
};
```

A write of a client, as a hook gets it. It lives as long as that call: copy what you keep.

| Member | |
|---|---|
| `address` | the full address: `/bol/gain` |
| `v` | what the node takes if the hook accepts: converted to its type, clipped to its `RANGE`; an impulse as `std::monostate` |
| `written` | what the client wrote, neither converted nor clipped: 20.f for a gain that stops at 6, an int or a string for a float. Several arguments are floats if all are numbers, strings otherwise; no argument is `std::monostate`. JSON does not tell 1 from 1.0: a number written to a float is a float. For a trigger, the same as `v` |
| `client` | who wrote it: `address:port` of its WebSocket connection, `IP` and `PORT` of `?PEERS`. Two clients never have the same at once. Empty for a sender over UDP that is no client of the server, or a client that has left |
| `arrived` | when the server received it, before it waited for the message thread |

## write_hook

```cpp
class write_hook;   // built from one of these two:
std::optional<std::string>(const write& w)
std::optional<std::string>(std::string_view address, const value& v)
```

What a host with a hub answers to a write of a client (`graph_server`): `std::nullopt` accepts it, a string refuses it and says why. Any function of one of the two forms converts to it; the second one, that of the versions before 0.3.0, gets `write::address` and `write::v`. An empty `std::function` is no hook. A hook that throws refuses. Called on the message thread.

## parameter_server

```cpp
class parameter_server
{
public:
  explicit parameter_server(juce::AudioProcessor& processor, options opts = {});
  ~parameter_server();
```

Publishes the parameters of `processor` over OSCQuery. A member of the processor, declared after what owns the parameters. Built and destroyed on the message thread. Not copyable. Builds nothing on the network: the server starts as `options` says.

```cpp
  value_node& add_value(std::string path, value initial, access a = access::read_write,
                        std::function<void(const value&)> on_write = {}, node_info info = {});
```

A node with a value, at `path`, next to the parameters. `on_write` receives, on the message thread, what clients write; a read node never calls it. Throws for a `std::monostate` initial value. Call it before the processor is published. The reference lives as long as the `parameter_server`.

```cpp
  template <int N>
  trigger<N>& add_trigger(std::string path, int capacity = 64, bool listened = true);
```

A node whose writes are triggers for the audio thread: `N` = 0 for an impulse, 1 to 4 floats. `capacity`: the size of its queue, at least 2. `listened`: whether clients may listen to it (`LISTEN_CALLS`), see [plugin.md](plugin.md#triggers). Call it before the processor is published. The reference lives as long as the `parameter_server`.

```cpp
  void start();
  void stop();
  bool running() const noexcept;
```

`start()` starts the plugin's own server now, if it does not run and if the publish setting lets it (never with `publish::no`, nor with `publish::automatic` while a host has mounted the plugin). Throws when a port cannot be listened on: the message names the port: `port 5678 (WebSocket and HTTP) is in use by another server or program`. `stop()` stops it: no socket, no announcement; `start()` starts it again.

```cpp
  void set_options(options opts);
  const options& get_options() const noexcept;
```

The options, for a server that runs from now on: a server that runs restarts with them, unless they are those it has. To give back a name or ports kept in the state. On the message thread.

```cpp
  void save_state(juce::ValueTree& state) const;
  void restore_state(const juce::ValueTree& state);
```

The state of the module, in a child `ossia-juce` of `state`: the publish setting, the instance ID, the name and the ports. Call them in `getStateInformation` and `setStateInformation`. `restore_state` does nothing when `state` has no such child. A state copied into another live instance of the same binary (a duplicated track) keeps the instance ID of that instance.

```cpp
  std::string instance_id() const;
  publisher who_publishes() const noexcept;
```

The instance ID, 32 hexadecimal digits, drawn at construction and kept by `save_state`. Who publishes the instance now.

```cpp
  std::string name() const;
  uint16_t osc_port() const noexcept;
  uint16_t ws_port() const noexcept;
};
```

While the plugin's own server runs: its name and the ports it listens on. Otherwise empty and 0.

## value_node

```cpp
class value_node
{
public:
  void set(value v);
  value get() const;
};
```

A node the plugin declares with `add_value`, published as a parameter. Not copyable; only `add_value` makes one.

- `set(v)`: the value clients see, sent by the send thread under the same cap as the parameters. Any thread but the audio thread. Not sent while a host with a hook publishes the plugin: the host alone writes its tree.
- `get()`: the last value `set()` gave or a client wrote.

## trigger

```cpp
template <int N>
class trigger
{
public:
  using payload = std::array<float, N>;
  template <typename F> void drain(F&& f) noexcept;
  std::size_t capacity() const noexcept;
  std::uint64_t dropped() const noexcept;
  bool push(const float* v, int n) noexcept;
};
```

A node whose writes are triggers, made by `add_trigger<N>`. `N` = 0 for an impulse (`TYPE` `I`), 1 to 4 floats.

- `drain(f)`: on the audio thread, one consumer: calls `f(const payload&)` for each trigger, in the order they arrived. No allocation, no lock.
- `capacity()`: the size of the queue.
- `dropped()`: the triggers refused because the queue was full, since construction. `/ossia-juce/dropped` publishes the sum over the triggers of the plugin.
- `push(v, n)`: a trigger from the plugin or its host itself, as if a client wrote it: `n` floats (missing ones are 0). Any thread, several producers at once. false when the queue was full: the trigger is counted in `dropped()`.

## mount and unmount

```cpp
bool mount(juce::AudioProcessor& processor, ossia::net::node_base& under);
void unmount(juce::AudioProcessor& processor);
```

For a host of the same program as the plugin that has a libossia device: builds the parameters and nodes of `processor` under `under`, pushes their values into them, and sends to the plugin what the host's server receives. Call `mount` before the first `prepareToPlay` of the processor: with `publish::automatic`, the plugin's own server then never starts (a server already running stops). false: the processor has no `parameter_server`, or is mounted already. Both change the host's tree on the calling thread, the message thread. Clients may write to `processor` and read it while it is unmounted or destroyed, not read it while it is mounted ([host.md](host.md)). `unmount` returns once no message of a client is being applied to `processor`.

## graph_server

```cpp
class graph_server
{
public:
  explicit graph_server(options opts = {});
  ~graph_server();
```

One OSCQuery server for the processors of a host. `opts`: `name`, `osc_port`, `ws_port`, `write_queue`; `publish_mode` is ignored. It starts at `start()`. Built and destroyed on the message thread; destroyed, it unmounts all it mounted. Not copyable.

```cpp
  void start();
  void stop();
  bool running() const noexcept;
```

`start()` throws when a port cannot be listened on. Stopping drops the writes that wait for the hooks.

```cpp
  std::string add(juce::AudioProcessor& processor, std::string name, write_hook hook = {});
  void remove(juce::AudioProcessor& processor);
```

`add` mounts `processor` under `/<name>`; a name taken gets `_2`, `_3`. Returns the path, or an empty string when the processor carries no `parameter_server` (a plugin loaded from a VST3 or AU file, a processor without the module) or is mounted by another host. A processor mounted already keeps its path and its hook. With a hook, what clients write to it goes to the hook ([host.md](host.md)). `remove` unmounts it; a processor destroyed without `remove` leaves the tree by itself. On the message thread; the tree changes on the network thread of the server.

```cpp
  void add_value(std::string path, value initial, access a = access::read_write,
                 write_hook hook = {}, node_info info = {});
```

A node of the host itself, at `path` (`/host/audio`): what clients write goes to `hook`, if any. Under the name of a processor (`/bol/stats/x`), it leaves with it. Throws for a `std::monostate` initial value, or a path that has a node already.

```cpp
  bool set(std::string_view address, value v);
```

What the host pushes, to every client that listens: a node of the host, or of a processor mounted with a hook. false for any other address. Any thread but the audio thread, a hook included; not capped. Called by a hook on the node it judges, its value stands, whatever the verdict.

```cpp
  bool emit(std::string_view address, value v = {});
```

A trigger of the host, to every client that listens to it, at the address of a trigger of a processor mounted with a hook. `v`: as many floats as the trigger has (`std::vector<float>{x, y, v}`, a `float` for one), nothing for an impulse. Never merged. The processor does not get it. false for any other address, another number of floats, or a trigger declared with `listened` false. Same threads as `set()`.

```cpp
  std::uint64_t dropped_writes() const noexcept;
```

The writes dropped because `write_queue` writes were waiting for the hooks, and the triggers dropped because they waited 5 s.

```cpp
  std::string name() const;
  uint16_t osc_port() const noexcept;
  uint16_t ws_port() const noexcept;
};
```

While it runs: its name and the ports it listens on.

## bounded_mpsc_queue

`ossia_juce_queue.h` holds the queue of the triggers, `bounded_mpsc_queue<T>`: several producers, one consumer, a capacity fixed at construction, `try_push` and `try_pop` without allocation or lock. It is used by `trigger` and is not meant to be used on its own.
