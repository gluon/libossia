// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
// SPDX-License-Identifier: MIT
//
// What a second server gets when the port is taken, and what a sketch sees of it.
import io.ossia.*;
import java.net.*;
import java.net.http.*;
public class Port {
  static String get(String q) { try { HttpResponse<String> r = HttpClient.newHttpClient().send(HttpRequest.newBuilder(URI.create("http://127.0.0.1:12351" + q)).build(), HttpResponse.BodyHandlers.ofString()); return r.statusCode() + " " + r.body(); } catch (Exception e) { return e.toString(); } }
  public static void main(String[] a) throws Exception {
    System.out.println(System.getProperty("os.name") + " " + System.getProperty("os.arch"));
    Device one = new Device(new OscQueryServer(12350, 12351), "one"); one.getRootNode().create("/one", "float", 0f, 1f).push(0.5f);
    System.out.println("first alone: /one " + get("/one").substring(0, 3));
    String said; boolean alone = false;
    try {
      Device two = new Device(new OscQueryServer(12352, 12351), "two"); Parameter p = two.getRootNode().create("/two", "float", 0f, 1f); p.push(0.25f);
      alone = p.getFloat() != 0.25f; said = alone ? "refused, it publishes nothing" : "accepted, though the port is taken";
    } catch (Throwable t) { alone = true; said = "error: " + t; }
    System.out.println("second on the same port: " + said);
    int f = 0, s = 0; for (int i = 0; i < 40; i++) { if (get("/one").startsWith("200")) f++; if (get("/two").startsWith("200")) s++; }
    System.out.println("of 40 requests each, answered: by the first " + f + ", by the second " + s);
    System.out.println(alone && f == 40 && s == 0 ? "PASS one server on the port" : "FAIL two servers share the port");
    Runtime.getRuntime().halt(alone && f == 40 && s == 0 ? 0 : 1);
  }
}
