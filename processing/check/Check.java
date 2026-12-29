// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
// SPDX-License-Identifier: MIT
//
// Loads the library as a sketch does, publishes a parameter, reads it over HTTP and changes it over OSC.
import io.ossia.*;
import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.net.*;
import java.net.http.*;

public class Check {
  static byte[] padded(String s) throws Exception {
    byte[] b = s.getBytes("UTF-8");
    return java.util.Arrays.copyOf(b, b.length + 4 - b.length % 4);
  }

  public static void main(String[] args) throws Exception {
    System.out.println(System.getProperty("os.name") + " " + System.getProperty("os.arch") + ", Java " + System.getProperty("java.version"));
    Protocol server = new OscQueryServer(12340, 12341);
    Device device = new Device(server, "check");
    Parameter radius = device.getRootNode().create("/circle/radius", "float", 0f, 200f);
    radius.push(50f);
    Parameter level = device.getRootNode().create("/level", "float", 0f, 1f);
    level.setAccessMode(AccessMode.GET);
    level.setBoundingMode(BoundingMode.WRAP);

    String body = HttpClient.newHttpClient().send(
      HttpRequest.newBuilder(URI.create("http://127.0.0.1:12341/circle/radius")).build(),
      HttpResponse.BodyHandlers.ofString()).body();
    System.out.println(body);
    if (!body.matches("(?s).*\"VALUE\":\\[?50\\.?0*[],}].*")) throw new Exception("the value published is not read");

    String read = HttpClient.newHttpClient().send(
      HttpRequest.newBuilder(URI.create("http://127.0.0.1:12341/level")).build(),
      HttpResponse.BodyHandlers.ofString()).body();
    System.out.println(read);
    if (!read.contains("\"ACCESS\":1") || !read.contains("\"CLIPMODE\":\"wrap\"")) throw new Exception("the access or bounding mode is not the one set");

    ByteArrayOutputStream bytes = new ByteArrayOutputStream();
    DataOutputStream out = new DataOutputStream(bytes);
    out.write(padded("/circle/radius")); out.write(padded(",f")); out.writeFloat(120f);
    try (DatagramSocket socket = new DatagramSocket()) {
      socket.send(new DatagramPacket(bytes.toByteArray(), bytes.size(), InetAddress.getByName("127.0.0.1"), 12340));
    }
    for (int i = 0; i < 100 && radius.getFloat() != 120f; i++) Thread.sleep(20);
    System.out.println("after a write over OSC: " + radius.getFloat());
    if (radius.getFloat() != 120f) throw new Exception("the value written is not received");
    System.out.println("PASS");
    Runtime.getRuntime().halt(0);
  }
}
