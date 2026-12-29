// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
// SPDX-License-Identifier: MIT
//
// Two gratings and the moiré between them, played from the panel or from the network with OSCQuery.
// The tab Panel makes the faders, the buttons and the pad. Run it, then connect any OSCQuery client:
// it finds the sketch by its name, "faders", or at http://127.0.0.1:5678.

import io.ossia.*;

Protocol server;
Device device;
Panel panel;
Grating a, b;
Parameter centre, invert;

void setup() {
  size(1100, 760);
  pixelDensity(displayDensity());
  server = new OscQueryServer(1234, 5678);   // OSC port, HTTP and WebSocket port
  device = new Device(server, "faders");
  panel = new Panel(this, device.getRootNode());
  a = new Grating("/a", 14, 40, false);
  b = new Grating("/b", 17, -3, true);
  centre = panel.pad("/view/centre", 0.5, 0.5);
  invert = panel.button("/view/invert", false);
}

void draw() {
  a.update();
  b.update();
  Vec2F c = centre.getVec2();
  boolean inverted = invert.getBoolean();
  float cx = c.x * pixelWidth, cy = (1 - c.y) * panel.top() * pixelDensity;
  int lines = int(panel.top() * pixelDensity);

  loadPixels();
  java.util.stream.IntStream.range(0, lines).parallel().forEach(y -> {
    for (int x = 0; x < pixelWidth; x++) {
      float u = a.ink(x - cx, y - cy), v = b.ink(x - cx, y - cy);
      float grey = u + v - 2 * u * v;         // white where one of the two is there, black where both are
      pixels[y * pixelWidth + x] = 0xff000000 | int(255 * (inverted ? 1 - grey : grey)) * 0x010101;
    }
  });
  updatePixels();
  panel.draw();
}

class Grating {
  final Parameter spacing, weight, angle, rings, drift;
  float step, bar, dx, dy, shift;
  boolean round;

  Grating(String at, float firstSpacing, float firstAngle, boolean firstRings) {
    spacing = panel.fader(at + "/spacing", 4.0, 60.0, firstSpacing);
    weight = panel.fader(at + "/weight", 0.0, 1.0, 0.5);
    angle = panel.fader(at + "/angle", -90.0, 90.0, firstAngle);
    rings = panel.button(at + "/rings", firstRings);
    drift = panel.button(at + "/drift", true);
  }

  // The values of now, read once for each image
  void update() {
    step = max(1, spacing.getFloat()) * pixelDensity;
    bar = constrain(weight.getFloat(), 0, 1);
    dx = cos(radians(angle.getFloat()));
    dy = sin(radians(angle.getFloat()));
    round = rings.getBoolean();
    if (drift.getBoolean()) shift = (shift + 0.004) % 1;
  }

  // How much of this pixel is in a bar, from 0 to 1
  float ink(float x, float y) {
    float along = (round ? sqrt(x * x + y * y) : x * dx + y * dy) / step - shift;
    float middle = abs(along - floor(along) - 0.5);
    return constrain((bar / 2 - middle) * step + 0.5, 0, 1);
  }
}
