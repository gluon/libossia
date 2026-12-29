# ossia for Processing

Publish the parameters of a sketch over
[OSCQuery](https://github.com/Vidvox/OSCQueryProposal). Any OSCQuery client
finds the sketch on the network, shows its parameters with their types and
ranges, changes them, and follows them as they move.

By Julien Bayle, [PRISM](https://www.prism.cnrs.fr/), on top of the Java bindings
of [libossia](https://github.com/ossia/libossia).

![The example Faders: a moiré of two gratings, and below it a panel of faders, buttons and an XY pad. The fader in orange has just been moved from the network.](images/faders.png)

## Install

Processing 4, on macOS 15 or later (Apple Silicon and Intel), Windows x64, Linux
x64 and arm64.

1. Download `ossia.zip` from the
   [releases](https://github.com/gluon/ossia-processing/releases) and unzip it: you get a folder named `ossia`.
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

## Examples

- **Circle**: one number and one switch, the shortest sketch there is.
- **Shape**: each type of parameter.
- **Faders**: two gratings and the moiré between them, played with a panel of
  faders, buttons and an XY pad.

The panel is a tab, `Panel.pde`, to copy into your own sketch. One line makes a
control, creates its parameter and publishes it:

```java
Panel panel = new Panel(this, device.getRootNode());
Parameter spacing = panel.fader("/a/spacing", 4.0, 60.0, 14);   // smallest, largest, first value
Parameter drift   = panel.button("/a/drift", true);
Parameter centre  = panel.pad("/view/centre", 0.5, 0.5);        // x and y, from 0 to 1
```

White is the value; orange is a value that has just come from the network. Shift
sets finely, a double click gives the first value again, `h` hides the panel.

## On the network

- A web page of another site, open in a browser of this computer or of its
  network, is refused. Programs, and pages of this computer and of its local
  network, are answered. There is no password: every device of the network can
  change the parameters.
- What a client writes reaches the other clients, and never comes back to it.
- A client receives the values of the addresses it asked for, and only those.
- A parameter published as read-only cannot be written by a client.

## Tried

| | |
|---|---|
| macOS, Apple Silicon | Circle and Faders, in Processing |
| Linux x64 | the examples, in Processing 4.5.8 |
| Windows x64, Linux arm64 | the library loads, publishes a parameter and receives a value; not tried in Processing |
| macOS, Intel | built, not run |

## License

LGPL-3.0, as libossia: see [LICENSE](LICENSE). `SOURCE.txt` names the source of
the compiled library. JNA 5.17.0, carried in `library/jna.jar`, is under LGPL-2.1
or Apache-2.0. The examples are MIT: see
[LICENSE-examples.txt](LICENSE-examples.txt). Copyright of the examples and of the
packaging: 2026 CNRS. Author: Julien Bayle, [PRISM](https://www.prism.cnrs.fr/).
