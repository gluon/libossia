// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
// SPDX-License-Identifier: MIT
//
// The types a sketch can publish over OSCQuery: a number, a whole number, a choice, a colour,
// a switch, a text, and a value published as read-only.

import io.ossia.*;

Protocol server;
Device device;
Parameter size, sides, style, colour, spinning, label, mouse;
float angle;

void setup() {
  size(600, 600);
  pixelDensity(displayDensity());
  textFont(createFont("Monospaced", 14));
  server = new OscQueryServer(1234, 5678);   // OSC port, HTTP and WebSocket port
  device = new Device(server, "shape");
  Node root = device.getRootNode();
  size     = root.create("/shape/size", "float", 10.0, 280.0);
  sides    = root.create("/shape/sides", "int", 3, 12);
  style    = root.create("/shape/style", "string", new String[] { "full", "outline" });
  colour   = root.create("/shape/colour", "rgb");
  colour.setUnit("color.rgb");
  spinning = root.create("/shape/spinning", "bool");
  label    = root.create("/label", "string");
  mouse    = root.create("/mouse", "vec2f", new Vec2F(0, 0), new Vec2F(width, height));
  mouse.setAccessMode(AccessMode.GET);       // published as read-only

  size.push(200.0);
  sides.push(5);
  style.push("full");
  colour.push(1.0, 0.35, 0.0);               // red, green, blue, from 0 to 1
  spinning.push(true);
  label.push("hello");
}

void draw() {
  background(0);
  Vec3F c = colour.getVec3();
  int ink = color(255 * c.x, 255 * c.y, 255 * c.z);
  stroke(ink);
  strokeWeight(3);
  if (style.getString().equals("full")) fill(ink); else noFill();
  if (spinning.getBoolean()) angle += 0.01;
  int n = max(3, sides.getInt());
  beginShape();
  for (int i = 0; i < n; i++) {
    float a = angle + TWO_PI * i / n;
    vertex(width / 2 + size.getFloat() * cos(a), height / 2 + size.getFloat() * sin(a));
  }
  endShape(CLOSE);
  fill(255);
  text(label.getString(), 24, height - 24);
}

void mouseMoved() {
  mouse.push(mouseX, mouseY);
}
