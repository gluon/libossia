# ossia for Processing

Publish the parameters of a sketch over
[OSCQuery](https://github.com/Vidvox/OSCQueryProposal). Any OSCQuery client
finds the sketch on the network, shows its parameters with their types and
ranges, changes them, and follows them as they move.

By Julien Bayle ([Structure Void](https://structure-void.com)), on top of the
Java bindings of [libossia](https://github.com/ossia/libossia). LGPL-3.0, as
libossia; the examples are MIT.

## Install

Processing 4, on macOS (Apple Silicon and Intel), Windows x64, Linux x64 and
arm64.

1. Unzip the library: you get a folder named `ossia`.
2. Move it into the `libraries` folder of your sketchbook (its place is in
   Processing's preferences), and restart Processing.
3. Open **File > Examples > Contributed Libraries > ossia > Circle** and run it.
4. Open `http://localhost:5678` in a browser: the sketch's parameters are there.

## In a sketch

```java
import io.ossia.*;

Protocol server;
Device device;
Parameter radius;

void setup() {
  size(400, 400);
  server = new OscQueryServer(1234, 5678);          // OSC port, HTTP and WebSocket port
  device = new Device(server, "my sketch");         // the name clients see
  radius = device.getRootNode().create("/circle/radius", "float", 0.0, 200.0);
  radius.push(50.0);
}

void draw() {
  background(20);
  circle(200, 200, 2 * radius.getFloat());          // the value of now, whoever set it
}
```

- Keep `server` and `device` outside `setup()`: they serve as long as they exist.
- Read values in `draw()`. They come from the network at any time, and
  `getFloat()` gives the last one.
- `push()` changes the value and sends it to the clients.

| Create | Read | Write |
|---|---|---|
| `create("/a", "float", 0.0, 1.0)` | `getFloat()` | `push(0.5)` |
| `create("/a", "int", 1, 10)` | `getInt()` | `push(3)` |
| `create("/a", "bool")` | `getBoolean()` | `push(true)` |
| `create("/a", "string")` | `getString()` | `push("text")` |
| `create("/a", "string", new String[] { "x", "y" })` | `getString()` | `push("x")` |
| `create("/a", "vec2f")`, `vec3f`, `vec4f` | `getVec2()` to `getVec4()` | `push(0.1, 0.2)` to four numbers |
| `create("/a", "rgb")`, then `setUnit("color.rgb")` | `getVec3()` | `push(1.0, 0.4, 0.0)` |

`setAccessMode(AccessMode.GET)` publishes a parameter as read-only.
`setBoundingMode(BoundingMode.CLIP)` publishes that values are held within the
range. The example **Shape** shows each type.

## Limits

- The server answers any program of the network, and any web page open on a
  computer that reaches it. Use it on a network you trust.
- A parameter published as read-only can still be written by a client.
- When a client changes a value, the other clients are not told.
- A client receives the values pushed by the sketch even if it did not ask for them.
