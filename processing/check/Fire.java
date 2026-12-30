// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
// SPDX-License-Identifier: MIT
//
// A parameter taken away and made again while a client writes to it: how long the program holds.
import io.ossia.*;
import java.io.*;
import java.net.*;
public class Fire {
  static byte[] padded(String s) throws Exception { byte[] b = s.getBytes("UTF-8"); return java.util.Arrays.copyOf(b, b.length + 4 - b.length % 4); }
  public static void main(String[] a) throws Exception {
    boolean fire = a[0].equals("fire");
    Device d = new Device(new OscQueryServer(12340, 12341), "fire"); Node n = d.getRootNode().createNode("/late"); n.createParameter(Type.FLOAT_T);
    if (fire) for (int k = 0; k < 2; k++) { Thread t = new Thread(() -> { try {
      ByteArrayOutputStream b = new ByteArrayOutputStream(); DataOutputStream o = new DataOutputStream(b); o.write(padded("/late")); o.write(padded(",f")); o.writeFloat(1f);
      DatagramSocket s = new DatagramSocket(); DatagramPacket p = new DatagramPacket(b.toByteArray(), b.size(), InetAddress.getByName("127.0.0.1"), 12340); while (true) s.send(p); } catch (Exception e) { throw new RuntimeException(e); } }); t.setDaemon(true); t.start(); }
    long end = System.currentTimeMillis() + 20000, i = 0; while (System.currentTimeMillis() < end) { n.removeParameter(); n.createParameter(Type.FLOAT_T); i++; }
    System.out.println("HELD 20 s, " + i + " times"); Runtime.getRuntime().halt(0);
  }
}
