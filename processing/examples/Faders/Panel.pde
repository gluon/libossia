// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
// SPDX-License-Identifier: MIT
//
// Faders, buttons and XY pads in a strip at the bottom of the window. Each one creates its parameter,
// publishes it over OSCQuery, and follows it when a client changes it. Copy this tab into your sketch.
//
//   panel = new Panel(this, device.getRootNode());
//   radius = panel.fader("/circle/radius", 0, 200, 50);     // smallest, largest, first value
//   ... and panel.draw() at the end of draw()
//
// White is the value. Orange is a value that has just come from the network, or from the sketch.
//   drag           set                  shift + drag    set finely
//   double click   first value again    h               hide or show

public class Panel {
  static final int TALL = 236, TOP = 40, CONTROL = 144;
  final int BLACK = color(0), DIM = color(60), GREY = color(70), LIGHT = color(150), WHITE = color(255), ORANGE = color(255, 90, 0);
  final PApplet sketch;
  final Node root;
  final PFont font = createFont("Monospaced", 11);
  final ArrayList<Control> controls = new ArrayList<Control>();
  Control held, last;
  float grabbedX, grabbedY, fromX, fromY;
  int clicked = -1000;
  boolean visible = true;

  Panel(PApplet sketch, Node root) {
    this.sketch = sketch;
    this.root = root;
    sketch.registerMethod("mouseEvent", this);
    sketch.registerMethod("keyEvent", this);
  }

  Parameter fader(String address, float min, float max, float first) {
    Parameter p = root.create(address, "float", min, max);
    p.push(first);
    return add(new Fader(p, address, min, max, first, false));
  }

  Parameter fader(String address, int min, int max, int first) {
    Parameter p = root.create(address, "int", min, max);
    p.push(first);
    return add(new Fader(p, address, min, max, first, true));
  }

  Parameter button(String address, boolean first) {
    Parameter p = root.create(address, "bool");
    p.push(first);
    return add(new Button(p, address, first));
  }

  // Two values from 0 to 1, from the bottom left
  Parameter pad(String address, float x, float y) {
    Parameter p = root.create(address, "vec2f", new Vec2F(0, 0), new Vec2F(1, 1));
    p.push(x, y);
    return add(new Pad(p, address, x, y));
  }

  float top() {
    return visible ? height - TALL : height;
  }

  void draw() {
    for (Control c : controls) c.follow();
    if (!visible) return;
    layout();
    pushStyle();
    textFont(font);
    textAlign(LEFT, BASELINE);
    fill(BLACK);
    noStroke();
    rect(0, top(), width, TALL);
    fill(GREY);
    rect(0, top(), width, 1);
    String group = null;
    for (Control c : controls) {
      if (!c.group.equals(group)) write(c.group.toUpperCase(), c.x, top() + 26, LIGHT);
      group = c.group;
      c.draw(c == held || held == null && c.has(mouseX, mouseY));
    }
    popStyle();
  }

  // Processing calls these two
  public void mouseEvent(processing.event.MouseEvent e) {
    if (e.getAction() == processing.event.MouseEvent.RELEASE) held = null;
    if (e.getAction() == processing.event.MouseEvent.PRESS && visible) {
      for (Control c : controls) {
        if (!c.has(e.getX(), e.getY())) continue;
        boolean twice = c == last && millis() - clicked < 300;
        clicked = millis();
        last = c;
        if (twice) { c.reset(); return; }
        held = c;
        if (!e.isShiftDown()) c.set(c.inX(e.getX()), c.inY(e.getY()), true);
        grab(e.getX(), e.getY());
      }
    }
    if (e.getAction() == processing.event.MouseEvent.DRAG && held != null) {
      if (e.isShiftDown()) {
        held.set(fromX + (e.getX() - grabbedX) / held.w * .1, fromY - (e.getY() - grabbedY) / held.h * .1, false);
      } else {
        held.set(held.inX(e.getX()), held.inY(e.getY()), false);
        grab(e.getX(), e.getY());
      }
    }
  }

  public void keyEvent(processing.event.KeyEvent e) {
    if (e.getAction() == processing.event.KeyEvent.PRESS && e.getKey() == 'h') visible = !visible;
  }

  private void grab(float x, float y) {
    grabbedX = x;
    grabbedY = y;
    fromX = held.atX();
    fromY = held.atY();
  }

  private Parameter add(Control c) {
    controls.add(c);
    return c.parameter;
  }

  // From left to right, a wider space between two groups, the buttons in columns of three
  private void layout() {
    float x = 24, y = top() + TOP;
    int row = 0;
    Control before = null;
    for (Control c : controls) {
      boolean column = c instanceof Button && before instanceof Button && c.group.equals(before.group) && row < 2;
      if (before != null && !column) x += before.w + (c.group.equals(before.group) ? 14 : 36);
      row = column ? row + 1 : 0;
      c.x = x;
      c.y = y + row * (c.h + 8);
      before = c;
    }
  }

  private void box(float x, float y, float w, float h, int ink) {
    fill(ink);
    noStroke();
    rect(x, y, w, 1);
    rect(x, y + h - 1, w, 1);
    rect(x, y, 1, h);
    rect(x + w - 1, y, 1, h);
  }

  // A point whatever the language of the system, as the clients show it
  private String number(float v, int digits) {
    return String.format(java.util.Locale.ROOT, "%." + digits + "f", v);
  }

  private void write(String s, float x, float y, int ink) {
    fill(ink);
    text(s, x, y);
  }

  abstract class Control {
    final Parameter parameter;
    final String group, name;
    float x, y, w = 58, h = CONTROL;
    int changed = -10000;

    Control(Parameter p, String address) {
      parameter = p;
      String[] parts = split(address, '/');
      name = parts[parts.length - 1];
      group = parts.length > 2 ? parts[parts.length - 2] : "";
    }

    boolean has(float px, float py) { return px >= x && px < x + w && py >= y && py < y + h; }
    float inX(float px) { return (px - x) / w; }
    float inY(float py) { return 1 - (py - y) / h; }
    float atX() { return 0; }
    float atY() { return 0; }
    abstract boolean moved();                                // the value is not the one this panel set
    abstract void set(float ax, float ay, boolean pressed);  // 0 to 1, from the bottom left
    abstract void reset();
    abstract void draw(boolean hover);

    void follow() { if (moved()) changed = millis(); }
    boolean recent() { return millis() - changed < 500; }
    int ink() { return lerpColor(ORANGE, WHITE, constrain((millis() - changed - 250) / 330.0, 0, 1)); }
  }

  class Fader extends Control {
    final float min, max, first;
    final boolean whole;
    float shown;

    Fader(Parameter p, String address, float min, float max, float first, boolean whole) {
      super(p, address);
      this.min = min;
      this.max = max;
      this.first = first;
      this.whole = whole;
      shown = first;
    }

    float value() { return whole ? parameter.getInt() : parameter.getFloat(); }
    void put(float v) {
      if (whole) parameter.push(round(v)); else parameter.push(v);
      shown = value();
    }
    boolean moved() {
      float v = value();
      if (v == shown) return false;
      shown = v;
      return true;
    }
    float at(float v) { return constrain((v - min) / (max - min), 0, 1); }
    float atY() { return at(value()); }
    void set(float ax, float ay, boolean pressed) { put(lerp(min, max, constrain(ay, 0, 1))); }
    void reset() { put(first); }
    void draw(boolean hover) {
      float zero = at(0), now = at(shown), low = min(zero, now), high = max(zero, now);
      noStroke();
      fill(DIM);
      rect(x, y + h - high * h, w, (high - low) * h);      // from zero when the range goes through it
      fill(ink());
      rect(x, round(y + (1 - now) * (h - 4)), w, 4);
      box(x, y, w, h, hover ? LIGHT : GREY);
      write(whole ? str(int(shown)) : number(shown, max - min > 20 ? 1 : 2), x, y + h + 20, ink());
      write(name, x, y + h + 36, LIGHT);
    }
    private float min(float a, float b) { return a < b ? a : b; }
    private float max(float a, float b) { return a > b ? a : b; }
  }

  class Button extends Control {
    boolean shown;

    Button(Parameter p, String address, boolean first) {
      super(p, address);
      shown = first;
      w = 104;
      h = (CONTROL - 16) / 3;
    }

    boolean moved() {
      boolean v = parameter.getBoolean();
      if (v == shown) return false;
      shown = v;
      return true;
    }
    void set(float ax, float ay, boolean pressed) { if (pressed) reset(); }
    void reset() {                                         // the second click of two is a click
      parameter.push(!shown);
      shown = !shown;
    }
    void draw(boolean hover) {
      noStroke();
      if (shown) { fill(ink()); rect(x, y, w, h); }
      else box(x, y, w, h, hover ? LIGHT : recent() ? ORANGE : GREY);
      write(name, x + 12, y + h / 2 + 4, shown ? BLACK : WHITE);
    }
  }

  class Pad extends Control {
    final float firstX, firstY;
    float shownX, shownY;

    Pad(Parameter p, String address, float x, float y) {
      super(p, address);
      firstX = shownX = x;
      firstY = shownY = y;
      w = 140;
    }

    void put(float ax, float ay) {
      parameter.push(shownX = ax, shownY = ay);
    }
    boolean moved() {
      Vec2F v = parameter.getVec2();
      if (v.x == shownX && v.y == shownY) return false;
      shownX = v.x;
      shownY = v.y;
      return true;
    }
    float atX() { return shownX; }
    float atY() { return shownY; }
    void set(float ax, float ay, boolean pressed) { put(constrain(ax, 0, 1), constrain(ay, 0, 1)); }
    void reset() { put(firstX, firstY); }
    void draw(boolean hover) {
      float px = round(x + constrain(shownX, 0, 1) * w), py = round(y + (1 - constrain(shownY, 0, 1)) * h);
      noStroke();
      fill(DIM);
      rect(px, y, 1, h);
      rect(x, py, w, 1);
      fill(ink());
      rect(constrain(px - 5, x, x + w - 10), constrain(py - 5, y, y + h - 10), 10, 10);
      box(x, y, w, h, hover ? LIGHT : GREY);
      write(number(shownX, 2) + " " + number(shownY, 2), x, y + h + 20, ink());
      write(name, x, y + h + 36, LIGHT);
    }
  }
}
