// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
// SPDX-License-Identifier: MIT
//
// The radius of a circle, controlled over the network with OSCQuery.
// Run it, then open http://127.0.0.1:5678 in a browser to see what it publishes, and change
// /circle/radius with any OSCQuery client.

import io.ossia.*;

Protocol server;
Device device;
Parameter radius, filled;

void setup() {
  size(600, 600);
  pixelDensity(displayDensity());
  server = new OscQueryServer(1234, 5678);   // OSC port, HTTP and WebSocket port
  device = new Device(server, "processing");
  Node root = device.getRootNode();
  radius = root.create("/circle/radius", "float", 0.0, 280.0);
  filled = root.create("/circle/filled", "bool");
  radius.push(120.0);
  filled.push(true);
}

void draw() {
  background(0);
  stroke(255);
  strokeWeight(3);
  if (filled.getBoolean()) fill(255); else noFill();
  float r = radius.getFloat();               // the value of now, whoever set it
  circle(width / 2, height / 2, 2 * r);
}

void mouseDragged() {
  radius.push(dist(mouseX, mouseY, width / 2, height / 2));   // the clients see it move
}
