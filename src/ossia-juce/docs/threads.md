# Threads

## The audio thread

The audio thread runs no code of the module, but `trigger::drain()`, which the plugin calls in `processBlock`. `drain()` takes from a queue of fixed size: no allocation, no lock, no system call. Nothing else of the module is called from the audio thread, and nothing of the module waits for it.

What the audio thread must not call: `value_node::set()`, `graph_server::set()`, `graph_server::emit()`, `start()`, `stop()`, `set_options()`, and anything of `parameter_server` or `graph_server` but `drain()`.

The parameters themselves are read from another thread (below). JUCE's parameter classes keep their value in a `std::atomic<float>`, so this is safe. A parameter class of your own is read through its `getValue()`, which must then be safe to call from another thread.

## The other threads

| Thread | How many | What it does |
|---|---|---|
| message thread | JUCE's | builds, starts, stops and destroys the servers; applies each value a client writes to a parameter, as a gesture; calls the callbacks of value nodes; calls the hooks of `graph_server`; `mount`, `unmount`, `add`, `remove` |
| network thread | one per binary, libossia's | receives what clients write and answers their requests; pushes triggers into their queues; changes the tree of a `graph_server` |
| send thread | one per binary | every 2 ms, reads the parameters of every instance and sends what changed: at most one value per parameter every 10 ms (`options::send_interval_ms`), the first of a burst at once, the last one always; sends what `value_node::set()` gave |

The network and send threads are shared by every server of the binary: ten instances of a plugin in a DAW make ten servers, one network thread and one send thread. They start with the first server, and stop with the last one.

## Who calls what, from where

| Call | Thread |
|---|---|
| `parameter_server` constructor and destructor, `start`, `stop`, `set_options`, `save_state`, `restore_state` | message thread |
| `add_value`, `add_trigger` | message thread, before the processor is published |
| `value_node::set`, `value_node::get` | any thread but the audio thread |
| `trigger::drain` | the audio thread, one consumer |
| `graph_server` constructor and destructor, `start`, `stop`, `add`, `remove`, `add_value` | message thread |
| `graph_server::set`, `graph_server::emit` | any thread but the audio thread, a hook included |
| `mount`, `unmount` | message thread |
| a value node's callback, a hook | called on the message thread |

## Order and merging

- A parameter: of several values written by clients between two passes of the message loop, the last one, applied as one gesture.
- A value node: the same, the last one reaches the callback.
- A trigger: never merged; each message is one trigger, in the order they arrived.
- A hook: never merged; one call per message, in the order the server received them, across all nodes of the server.
- What leaves for the clients that listen to a trigger: never merged, in the order accepted, those of `emit()` in their place.

## Locks

The module takes no lock the audio thread could wait for. A hook runs on the message thread; it may call `graph_server::set()` and `emit()`. A WebSocket send is posted to the network thread, never waited for. `unmount`, `remove` and the destruction of a mounted processor wait for the end of a message being applied to one of its nodes.
