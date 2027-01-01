// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
// SPDX-License-Identifier: MIT
//
// Two clients: what one writes in one bundle reaches the other in one bundle, and a value written as JSON keeps to its range.
import io.ossia.*;
import java.io.*;
import java.net.URI;
import java.net.http.*;
import java.nio.ByteBuffer;
import java.util.*;
import java.util.concurrent.*;

public class Pair {
  static byte[] padded(String s) throws Exception { byte[] b = s.getBytes("UTF-8"); return Arrays.copyOf(b, b.length + 4 - b.length % 4); }

  static byte[] bundle(Object... pairs) throws Exception {
    ByteArrayOutputStream bytes = new ByteArrayOutputStream();
    DataOutputStream out = new DataOutputStream(bytes);
    out.write(padded("#bundle")); out.writeLong(1);
    for (int i = 0; i < pairs.length; i += 2) {
      ByteArrayOutputStream one = new ByteArrayOutputStream();
      DataOutputStream m = new DataOutputStream(one);
      m.write(padded((String) pairs[i])); m.write(padded(",f")); m.writeFloat((Float) pairs[i + 1]);
      out.writeInt(one.size()); out.write(one.toByteArray());
    }
    return bytes.toByteArray();
  }

  static class Client implements WebSocket.Listener {
    final BlockingQueue<byte[]> frames = new LinkedBlockingQueue<>();
    final ByteArrayOutputStream part = new ByteArrayOutputStream();
    final WebSocket socket = HttpClient.newHttpClient().newWebSocketBuilder().buildAsync(URI.create("ws://127.0.0.1:12341"), this).join();
    public CompletionStage<?> onBinary(WebSocket w, ByteBuffer data, boolean last) {
      byte[] b = new byte[data.remaining()]; data.get(b); part.writeBytes(b);
      if (last) { frames.add(part.toByteArray()); part.reset(); }
      w.request(1); return null;
    }
    List<byte[]> heard() throws Exception {      // until nothing comes for half a second
      List<byte[]> all = new ArrayList<>();
      for (byte[] f; (f = frames.poll(500, TimeUnit.MILLISECONDS)) != null; ) all.add(f);
      return all;
    }
  }

  static void check(String what, boolean good) { System.out.println((good ? "PASS  " : "FAIL  ") + what); if (!good) Runtime.getRuntime().halt(1); }

  public static void main(String[] args) throws Exception {
    Device device = new Device(new OscQueryServer(12340, 12341), "pair");
    Parameter[] p = new Parameter[3];
    String[] names = {"/a", "/b", "/c"};
    for (int i = 0; i < 3; i++) { p[i] = device.getRootNode().create(names[i], "float", 0f, 1f); p[i].setBoundingMode(BoundingMode.CLIP); }
    Client writer = new Client(), other = new Client();
    for (Client c : new Client[] {writer, other})
      for (String n : names) c.socket.sendText("{\"COMMAND\":\"LISTEN\",\"DATA\":\"" + n + "\"}", true).join();
    writer.heard(); other.heard();

    byte[] sent = bundle("/a", 0.25f, "/b", 0.5f, "/c", 0.75f);
    writer.socket.sendBinary(ByteBuffer.wrap(sent), true).join();
    List<byte[]> got = other.heard();
    check("the sketch gets the three values", p[0].getFloat() == 0.25f && p[1].getFloat() == 0.5f && p[2].getFloat() == 0.75f);
    System.out.println("      the other client got " + got.size() + " message(s)");
    check("the other client gets them in one bundle, in order", got.size() == 1 && Arrays.equals(got.get(0), sent));
    check("the writer gets nothing back", writer.heard().isEmpty());

    writer.socket.sendText("{\"/a\": 5}", true).join();
    for (int i = 0; i < 50 && p[0].getFloat() == 0.25f; i++) Thread.sleep(20);
    System.out.println("      5 written as JSON, range 0 to 1: " + p[0].getFloat());
    check("a value written as JSON keeps to its range", p[0].getFloat() == 1f);
    Runtime.getRuntime().halt(0);
  }
}
