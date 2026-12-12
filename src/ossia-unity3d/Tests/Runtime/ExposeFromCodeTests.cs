using System;
using System.Collections;
using System.Collections.Generic;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;

namespace Ossia.Tests
{
  // No attribute, and no ossia component on its object
  public class CodeRobot : MonoBehaviour
  {
    public float speed = 1;
    public Vector3 size = Vector3.one;
    public string label;
    public GameObject target;
    public float Height { get; set; }
    public float Weight { get { return 80; } }
    public int Steps { get; private set; }
  }

  // No class of Unity's
  public class CodePlain
  {
    public float level = 0.5f;
  }

  public class CodeMarked : MonoBehaviour
  {
    [Ossia.Expose ("/stage/fan/speed", Min = 0, Max = 10)]
    public float speed = 1;
    [Ossia.Expose ("gain")]
    public float gain = 2;
  }

  public class CodeGain : MonoBehaviour
  {
    [Ossia.Expose ("gain")]
    public float gain = 2;
  }

  public class CodeMarkedOnly : MonoBehaviour
  {
    [Ossia.Expose ("/stage/fan/only")]
    public float only = 1;
  }

  // Controller.Expose: a script exposes the members of other objects, or
  // functions, at full addresses; an attribute whose name starts with / does
  // it too. Read by a client in the tree of the device, and driven over OSC.
  public class ExposeFromCodeTests
  {
    static int tests;
    int oscPort, wsPort;
    Controller controller;
    readonly List<UnityEngine.Object> objects = new List<UnityEngine.Object> ();

    IEnumerator Setup ()
    {
      for (GameObject old; (old = GameObject.Find ("OssiaController")) != null; )
        UnityEngine.Object.DestroyImmediate (old);
      var go = new GameObject ("OssiaController");
      go.SetActive (false);
      controller = go.AddComponent<Controller> ();
      oscPort = 38234 + tests;
      wsPort = 38678 + tests;
      tests++;
      controller.oscPort = oscPort;
      controller.wsPort = wsPort;
      controller.resolveAnnouncedName = false;
      go.SetActive (true);
      objects.Add (go);
      yield return null;
    }

    // The Controller, the first of the list, is destroyed last
    [UnityTearDown]
    public IEnumerator Destroy ()
    {
      for (int i = objects.Count - 1; i >= 0; i--)
        if (objects [i] != null)
          UnityEngine.Object.DestroyImmediate (objects [i]);
      objects.Clear ();
      LogAssert.ignoreFailingMessages = false;
      yield return null;
    }

    T Add<T> (string name) where T : Component
    {
      var go = new GameObject (name);
      objects.Add (go);
      return go.AddComponent<T> ();
    }

    T AddExposed<T> (string name) where T : Component
    {
      var c = Add<T> (name);
      c.gameObject.AddComponent<ExposeAttributes> ();
      return c;
    }

    // A CodeGain exposed by ExposeComponents, at the node given
    CodeGain AddComponents (string node)
    {
      var gain = Add<CodeGain> ("Some lamp");
      var exposed = gain.gameObject.AddComponent<ExposeComponents> ();
      exposed.NodeName = node;
      exposed.components = new List<Component> { gain };
      return gain;
    }

    static IEnumerator Until (Func<bool> done, float seconds = 3)
    {
      float end = Time.realtimeSinceStartup + seconds;
      while (!done () && Time.realtimeSinceStartup < end)
        yield return null;
    }

    static IEnumerator Frames (int n)
    {
      for (int i = 0; i < n; i++)
        yield return null;
    }

    // The answer to a GET, with its status line and its headers
    static string Http (int port, string path)
    {
      using (var c = new TcpClient ()) {
        c.Connect (IPAddress.Loopback, port);
        c.ReceiveTimeout = 5000;
        var s = c.GetStream ();
        var req = Encoding.ASCII.GetBytes ("GET " + path.Replace (" ", "%20") + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        s.Write (req, 0, req.Length);
        var sb = new StringBuilder ();
        var buf = new byte[65536];
        int n;
        while ((n = s.Read (buf, 0, buf.Length)) > 0)
          sb.Append (Encoding.UTF8.GetString (buf, 0, n));
        return sb.ToString ();
      }
    }

    string Get (string path)
    {
      var all = Http (wsPort, path);
      Assert.IsTrue (all.StartsWith ("HTTP/1.1 200"), path + ": " + all.Split ('\n') [0]);
      return all.Substring (all.IndexOf ("\r\n\r\n") + 4);
    }

    // The addresses of the whole tree
    string[] Addresses ()
    {
      var l = new List<string> ();
      foreach (Match m in Regex.Matches (Get ("/"), "\"FULL_PATH\":\"([^\"]*)\""))
        l.Add (m.Groups [1].Value);
      l.Sort (StringComparer.Ordinal);
      return l.ToArray ();
    }

    static byte[] Osc (string address, float v)
    {
      var b = new List<byte> ();
      void Pad (byte[] s) { b.AddRange (s); b.AddRange (new byte[4 - s.Length % 4]); }
      Pad (Encoding.ASCII.GetBytes (address));
      Pad (Encoding.ASCII.GetBytes (",f"));
      var f = BitConverter.GetBytes (v);
      Array.Reverse (f);
      b.AddRange (f);
      return b.ToArray ();
    }

    void Send (string address, float v)
    {
      var msg = Osc (address, v);
      using (var u = new UdpClient ())
        u.Send (msg, msg.Length, new IPEndPoint (IPAddress.Loopback, oscPort));
    }

    static void ExpectRefusal (string pattern)
    {
      LogAssert.Expect (LogType.Error, new Regex ("^OSSIA: .*is not exposed: .*" + pattern));
    }

    // The example of the README: one script, for objects that know nothing of
    // ossia
    CodeRobot robot;
    Light key;

    void ExposeTheStage ()
    {
      robot = Add<CodeRobot> ("Some robot");
      key = Add<Light> ("Some light");
      key.intensity = 2;

      var ossia = Ossia.Controller.main;
      Assert.IsTrue (ossia.Expose ("/robot/speed", robot, nameof (CodeRobot.speed), min: 0, max: 10));
      Assert.IsTrue (ossia.Expose ("/light/level", key, nameof (Light.intensity), min: 0, max: 8));
      Assert.IsTrue (ossia.Expose ("/show/time", () => Time.time));
    }

    [UnityTest]
    public IEnumerator ExactlyWhatTheScriptExposes ()
    {
      yield return Setup ();
      ExposeTheStage ();
      yield return null;

      CollectionAssert.AreEqual (
        new[] { "/", "/light", "/light/level", "/robot", "/robot/speed", "/show", "/show/time" }, Addresses ());
      var speed = Get ("/robot/speed");
      StringAssert.Contains ("\"VALUE\":1.0", speed);
      StringAssert.Contains ("\"MIN\":0", speed);
      StringAssert.Contains ("\"MAX\":10", speed);
      StringAssert.Contains ("\"ACCESS\":3", speed);
      StringAssert.Contains ("\"VALUE\":2.0", Get ("/light/level"));
      // Read only
      StringAssert.Contains ("\"ACCESS\":1", Get ("/show/time"));
    }

    [UnityTest]
    public IEnumerator AClientDrivesThemAndFollowsThem ()
    {
      yield return Setup ();
      ExposeTheStage ();
      yield return null;

      // What a client sends
      Send ("/robot/speed", 4);
      Send ("/light/level", 5);
      Send ("/show/time", -1);
      yield return Until (() => robot.speed == 4 && key.intensity == 5);
      Assert.AreEqual (4f, robot.speed);
      Assert.AreEqual (5f, key.intensity);

      // What Unity changes
      yield return Frames (3);
      robot.speed = 6;
      key.intensity = 7;
      yield return Frames (2);
      StringAssert.Contains ("\"VALUE\":6.0", Get ("/robot/speed"));
      StringAssert.Contains ("\"VALUE\":7.0", Get ("/light/level"));
      StringAssert.DoesNotContain ("\"VALUE\":-1", Get ("/show/time"));
      Assert.AreEqual (6f, robot.speed, "its own value does not come back");
    }

    public class Followed : MonoBehaviour
    {
      public float speed, level;
    }

    // The client of the package, in the same scene
    [UnityTest]
    public IEnumerator AConnectedClientReceivesTheChanges ()
    {
      yield return Setup ();
      ExposeTheStage ();
      yield return null;

      var followed = Add<Followed> ("Followed");
      var clientObject = new GameObject ("OssiaClient");
      objects.Add (clientObject);
      clientObject.SetActive (false);
      var client = clientObject.AddComponent<Client> ();
      client.server = "ws://127.0.0.1:" + wsPort;
      clientObject.SetActive (true);
      Remote Follow (string address, string member)
      {
        var r = followed.gameObject.AddComponent<Remote> ();
        r.client = client;
        r.address = address;
        r.target = followed;
        r.member = member;
        return r;
      }
      var speed = Follow ("/robot/speed", "speed");
      var level = Follow ("/light/level", "level");
      yield return Until (() => speed.Bound && level.Bound, 10);
      Assert.IsTrue (speed.Bound && level.Bound, client.LastError);
      // A value the server changes before it applied the LISTEN of a client
      // is not sent to that client
      yield return Until (() => {
        var peers = Http (wsPort, "/?PEERS");
        return peers.Contains ("\"/robot/speed\"") && peers.Contains ("\"/light/level\"");
      });

      robot.speed = 8;
      key.intensity = 3;
      yield return Until (() => followed.speed == 8 && followed.level == 3);
      Assert.AreEqual (8f, followed.speed);
      Assert.AreEqual (3f, followed.level);

      followed.speed = 9;
      followed.level = 4;
      yield return Until (() => robot.speed == 9 && key.intensity == 4);
      Assert.AreEqual (9f, robot.speed);
      Assert.AreEqual (4f, key.intensity);
    }

    [UnityTest]
    public IEnumerator TwoFunctions ()
    {
      yield return Setup ();
      robot = Add<CodeRobot> ("Some robot");
      Assert.IsTrue (controller.Expose ("/robot/y",
        () => robot.transform.position.y,
        y => {
          var p = robot.transform.position;
          p.y = y;
          robot.transform.position = p;
        }, max: 3));
      yield return null;
      StringAssert.Contains ("\"MAX\":3", Get ("/robot/y"));
      Send ("/robot/y", 2);
      yield return Until (() => robot.transform.position.y == 2);
      Assert.AreEqual (2f, robot.transform.position.y);
      yield return Frames (3);
      robot.transform.position = Vector3.up;
      yield return Frames (2);
      StringAssert.Contains ("\"VALUE\":1.0", Get ("/robot/y"));
    }

    [UnityTest]
    public IEnumerator PropertiesAndPlainObjects ()
    {
      yield return Setup ();
      robot = Add<CodeRobot> ("Some robot");
      var plain = new CodePlain ();
      Assert.IsTrue (controller.Expose ("/robot/height", robot, nameof (CodeRobot.Height)));
      Assert.IsTrue (controller.Expose ("/robot/weight", robot, nameof (CodeRobot.Weight)));
      Assert.IsTrue (controller.Expose ("/robot/steps", robot, nameof (CodeRobot.Steps)));
      Assert.IsTrue (controller.Expose ("/robot/label", robot, nameof (CodeRobot.label)));
      Assert.IsTrue (controller.Expose ("/plain/level", plain, nameof (CodePlain.level)));
      yield return Frames (2);
      // No public way to set it: read only
      StringAssert.Contains ("\"ACCESS\":3", Get ("/robot/height"));
      StringAssert.Contains ("\"ACCESS\":1", Get ("/robot/weight"));
      StringAssert.Contains ("\"ACCESS\":1", Get ("/robot/steps"));
      Send ("/robot/height", 2);
      Send ("/robot/steps", 2);
      Send ("/plain/level", 0.25f);
      yield return Until (() => robot.Height == 2 && plain.level == 0.25f);
      Assert.AreEqual (2f, robot.Height);
      Assert.AreEqual (0.25f, plain.level);
      Assert.AreEqual (0, robot.Steps);
      robot.label = "here";
      yield return Frames (2);
      StringAssert.Contains ("\"here\"", Get ("/robot/label"));
    }

    [UnityTest]
    public IEnumerator AFullAddressInTheAttribute ()
    {
      yield return Setup ();
      var marked = AddExposed<CodeMarked> ("Fan");
      var only = AddExposed<CodeMarkedOnly> ("Only");
      var received = new List<string> ();
      marked.GetComponent<ExposeAttributes> ().Received += (name, value) => received.Add (name + "=" + value);
      yield return Frames (2);

      var addresses = Addresses ();
      CollectionAssert.Contains (addresses, "/stage/fan/speed");
      CollectionAssert.Contains (addresses, "/stage/fan/only");
      CollectionAssert.Contains (addresses, "/Fan/Ossia.Tests.CodeMarked/gain");
      CollectionAssert.Contains (addresses, "/Fan/transform/position");
      CollectionAssert.Contains (addresses, "/Only/transform/position");
      // Nothing is under its script
      CollectionAssert.DoesNotContain (addresses, "/Only/Ossia.Tests.CodeMarkedOnly");
      StringAssert.Contains ("\"MAX\":10", Get ("/stage/fan/speed"));

      Send ("/stage/fan/speed", 5);
      yield return Until (() => marked.speed == 5);
      Assert.AreEqual (5f, marked.speed);
      CollectionAssert.AreEqual (new[] { "/stage/fan/speed=5" }, received);
      yield return Frames (3);
      marked.speed = 6;
      only.only = 7;
      yield return Frames (3);
      StringAssert.Contains ("\"VALUE\":6.0", Get ("/stage/fan/speed"));
      StringAssert.Contains ("\"VALUE\":7.0", Get ("/stage/fan/only"));
    }

    [UnityTest]
    public IEnumerator TheFirstKeepsTheAddress ()
    {
      yield return Setup ();
      var first = Add<CodeRobot> ("First");
      var second = Add<CodeRobot> ("Second");
      Assert.IsTrue (controller.Expose ("/robot/speed", first, nameof (CodeRobot.speed)));
      ExpectRefusal ("already the address of CodeRobot.speed of \"First\" .asked for CodeRobot.speed of \"Second\"");
      Assert.IsFalse (controller.Expose ("/robot/speed", second, nameof (CodeRobot.speed)));
      // The address of an exposed object, then one of an exposed object
      // that a script has taken
      var fan = AddExposed<CodeMarked> ("Fan");
      yield return Frames (2);
      ExpectRefusal ("already the address of CodeMarked.gain of \"Fan\"");
      Assert.IsFalse (controller.Expose ("/Fan/Ossia.Tests.CodeMarked/gain", second, nameof (CodeRobot.speed)));
      Assert.IsTrue (controller.Expose ("/Late/Ossia.Tests.CodeMarked/gain", second, nameof (CodeRobot.speed)));
      ExpectRefusal ("already the address of CodeMarked.speed of \"Fan\"");
      ExpectRefusal ("already the address of CodeRobot.speed of \"Second\"");
      AddExposed<CodeMarked> ("Late");
      yield return Frames (2);

      Send ("/robot/speed", 3);
      yield return Until (() => first.speed == 3);
      Assert.AreEqual (3f, first.speed);
      Assert.AreEqual (1f, second.speed);
      foreach (var a in Addresses ())
        StringAssert.DoesNotContain (".1", a);
      Assert.AreEqual (2f, fan.gain);
    }

    // With /Robot/speed exposed by a script, the object Robot is at /Robot,
    // whichever comes first
    [UnityTest]
    public IEnumerator AnObjectKeepsItsNameUnderAFullAddress ()
    {
      yield return Setup ();
      var other = Add<CodeRobot> ("Other");
      Assert.IsTrue (controller.Expose ("/Robot/speed", other, nameof (CodeRobot.speed)));
      Assert.IsTrue (controller.Expose ("/Robot/transform/more", other, nameof (CodeRobot.Height)));
      var marked = AddExposed<CodeMarked> ("Robot");
      yield return Frames (2);
      var expected = new[] {
        "/Robot/Ossia.Tests.CodeMarked/gain", "/Robot/speed", "/Robot/transform/more", "/Robot/transform/position",
        "/stage/fan/speed" };
      CollectionAssert.IsSubsetOf (expected, Addresses ());
      CollectionAssert.DoesNotContain (Addresses (), "/Robot.1");

      // It goes, what the script exposed stays, and it comes back there
      UnityEngine.Object.DestroyImmediate (marked.gameObject);
      yield return Frames (2);
      CollectionAssert.AreEqual (
        new[] { "/", "/Robot", "/Robot/speed", "/Robot/transform", "/Robot/transform/more" }, Addresses ());
      AddExposed<CodeMarked> ("Robot");
      yield return Frames (2);
      CollectionAssert.IsSubsetOf (expected, Addresses ());
      CollectionAssert.DoesNotContain (Addresses (), "/Robot.1");
      // As before, the second of two exposed objects of the same name
      AddExposed<CodeMarkedOnly> ("Robot");
      yield return Frames (2);
      CollectionAssert.Contains (Addresses (), "/Robot.1/transform/position");
    }

    [UnityTest]
    public IEnumerator TheAddressOfADestroyedObjectGoesAway ()
    {
      yield return Setup ();
      var marked = AddExposed<CodeMarked> ("Fan");
      ExposeTheStage ();
      yield return Frames (2);
      CollectionAssert.Contains (Addresses (), "/Fan/transform/position");

      UnityEngine.Object.Destroy (robot.gameObject);
      UnityEngine.Object.Destroy (marked.gameObject);
      yield return Frames (2);
      CollectionAssert.AreEqual (new[] { "/", "/light", "/light/level", "/show", "/show/time" }, Addresses ());
      // A value that comes for it, and the script that uses it no more.
      // Frames give the server no time: without a window, three of them may
      // pass before it reads its socket. It reads its packets in the order
      // they came: once the value of the light is applied, the one before
      // was read, while the address was free.
      Send ("/robot/speed", 2);
      Send ("/light/level", 3);
      yield return Until (() => key.intensity == 3);
      Assert.AreEqual (3f, key.intensity);

      // The same addresses for the objects that replace them
      robot = Add<CodeRobot> ("Some robot");
      robot.speed = 5;
      Assert.IsTrue (controller.Expose ("/robot/speed", robot, nameof (CodeRobot.speed)));
      marked = AddExposed<CodeMarked> ("Fan");
      yield return Frames (2);
      var addresses = Addresses ();
      CollectionAssert.IsSubsetOf (
        new[] { "/robot/speed", "/stage/fan/speed", "/Fan/Ossia.Tests.CodeMarked/gain", "/Fan/transform/position" }, addresses);
      CollectionAssert.DoesNotContain (addresses, "/Fan.1");
      StringAssert.Contains ("\"VALUE\":5.0", Get ("/robot/speed"));
      Send ("/robot/speed", 6);
      Send ("/stage/fan/speed", 7);
      yield return Until (() => robot.speed == 6 && marked.speed == 7);
      Assert.AreEqual (6f, robot.speed);
      Assert.AreEqual (7f, marked.speed);
    }

    // Destroyed and replaced in the same frame: DestroyImmediate leaves the
    // address free, Destroy does at the end of the frame, Unexpose at once
    [UnityTest]
    public IEnumerator AnAddressTakenAgainInTheSameFrame ()
    {
      yield return Setup ();
      var a = Add<CodeRobot> ("A");
      Assert.IsTrue (controller.Expose ("/robot/speed", a, nameof (CodeRobot.speed)));
      yield return null;

      UnityEngine.Object.DestroyImmediate (a.gameObject);
      var b = Add<CodeRobot> ("B");
      Assert.IsTrue (controller.Expose ("/robot/speed", b, nameof (CodeRobot.speed)));
      yield return null;

      UnityEngine.Object.Destroy (b.gameObject);
      var c = Add<CodeRobot> ("C");
      ExpectRefusal ("already the address of CodeRobot.speed of \"B\"");
      Assert.IsFalse (controller.Expose ("/robot/speed", c, nameof (CodeRobot.speed)));
      Assert.IsTrue (controller.Unexpose ("/robot/speed"));
      Assert.IsTrue (controller.Expose ("/robot/speed", c, nameof (CodeRobot.speed)));
      yield return Frames (2);
      Send ("/robot/speed", 3);
      yield return Until (() => c.speed == 3);
      Assert.AreEqual (3f, c.speed);

      Assert.IsTrue (controller.Unexpose ("/robot/speed"));
      Assert.IsFalse (controller.Unexpose ("/robot/speed"));
      CollectionAssert.AreEqual (new[] { "/" }, Addresses ());
    }

    // An exposed object destroyed and replaced in the same frame
    [UnityTest]
    public IEnumerator AnExposedObjectReplacedInTheSameFrame ()
    {
      yield return Setup ();
      var fan = AddExposed<CodeMarked> ("Fan");
      yield return Frames (2);
      UnityEngine.Object.Destroy (fan.gameObject);
      fan = AddExposed<CodeMarked> ("Fan");
      yield return Frames (2);
      var addresses = Addresses ();
      CollectionAssert.IsSubsetOf (new[] { "/stage/fan/speed", "/Fan/Ossia.Tests.CodeMarked/gain" }, addresses);
      CollectionAssert.DoesNotContain (addresses, "/Fan.1");
      Send ("/stage/fan/speed", 3);
      yield return Until (() => fan.speed == 3);
      Assert.AreEqual (3f, fan.speed);

      // Under another name: only its full address was taken
      UnityEngine.Object.Destroy (fan.gameObject);
      var other = AddExposed<CodeMarked> ("Other fan");
      yield return Frames (2);
      addresses = Addresses ();
      CollectionAssert.Contains (addresses, "/stage/fan/speed");
      CollectionAssert.DoesNotContain (addresses, "/Fan/Ossia.Tests.CodeMarked/gain");
      Send ("/stage/fan/speed", 4);
      yield return Until (() => other.speed == 4);
      Assert.AreEqual (4f, other.speed);
    }

    // The same for an object of ExposeComponents, by the name of its node
    [UnityTest]
    public IEnumerator AnObjectOfComponentsReplacedInTheSameFrame ()
    {
      yield return Setup ();
      var lamp = AddComponents ("Lamp");
      yield return Frames (2);
      UnityEngine.Object.Destroy (lamp.gameObject);
      lamp = AddComponents ("Lamp");
      yield return Frames (2);
      var addresses = Addresses ();
      CollectionAssert.Contains (addresses, "/Lamp/CodeGain/gain");
      CollectionAssert.DoesNotContain (addresses, "/Lamp.1");
      Send ("/Lamp/CodeGain/gain", 3);
      yield return Until (() => lamp.gain == 3);
      Assert.AreEqual (3f, lamp.gain);
    }

    // Functions: nothing tells the object they use, but they throw once it is
    // destroyed
    [UnityTest]
    public IEnumerator AFunctionThatThrowsGoesAway ()
    {
      yield return Setup ();
      robot = Add<CodeRobot> ("Some robot");
      var used = robot;
      Assert.IsTrue (controller.Expose ("/robot/y", () => used.transform.position.y));
      Assert.IsTrue (controller.Expose ("/show/time", () => Time.time));
      yield return null;
      UnityEngine.Object.DestroyImmediate (used.gameObject);
      LogAssert.Expect (LogType.Warning, new Regex ("^OSSIA: /robot/y is no longer exposed: "));
      yield return Frames (2);
      CollectionAssert.AreEqual (new[] { "/", "/show", "/show/time" }, Addresses ());

      ExpectRefusal ("InvalidOperationException, not yet");
      Assert.IsFalse (controller.Expose<float> ("/robot/y", () => { throw new InvalidOperationException ("not yet"); }));
    }

    // A parameter at a node that has others under it
    [UnityTest]
    public IEnumerator AParameterAboveAnother ()
    {
      yield return Setup ();
      robot = Add<CodeRobot> ("Some robot");
      var other = Add<CodeRobot> ("Other");
      Assert.IsTrue (controller.Expose ("/robot/speed/more", other, nameof (CodeRobot.speed)));
      Assert.IsTrue (controller.Expose ("/robot/speed", robot, nameof (CodeRobot.speed)));
      yield return Frames (2);
      Assert.AreEqual (2, Regex.Matches (Get ("/robot/speed"), "\"VALUE\"").Count);
      UnityEngine.Object.DestroyImmediate (robot.gameObject);
      yield return Frames (2);
      CollectionAssert.AreEqual (new[] { "/", "/robot", "/robot/speed", "/robot/speed/more" }, Addresses ());
      Assert.AreEqual (1, Regex.Matches (Get ("/robot/speed"), "\"VALUE\"").Count);
      Send ("/robot/speed", 4);
      Send ("/robot/speed/more", 5);
      yield return Until (() => other.speed == 5);
      Assert.AreEqual (5f, other.speed);
      UnityEngine.Object.DestroyImmediate (other.gameObject);
      yield return Frames (2);
      CollectionAssert.AreEqual (new[] { "/" }, Addresses ());
    }

    // A node a script added itself stays
    [UnityTest]
    public IEnumerator TheNodesOfAScriptStay ()
    {
      yield return Setup ();
      robot = Add<CodeRobot> ("Some robot");
      var own = controller.SceneNode ().AddChild ("robot");
      Assert.IsTrue (controller.Expose ("/robot/speed", robot, nameof (CodeRobot.speed)));
      Assert.IsTrue (controller.Expose ("/robot", robot, nameof (CodeRobot.Height)));
      var mine = controller.SceneNode ().AddChild ("mine").CreateParameter (ossia_type.FLOAT);
      ExpectRefusal ("already the address of another parameter");
      Assert.IsFalse (controller.Expose ("/mine", robot, nameof (CodeRobot.speed)));
      UnityEngine.Object.DestroyImmediate (robot.gameObject);
      yield return Frames (2);
      CollectionAssert.AreEqual (new[] { "/", "/mine", "/robot" }, Addresses ());
      Assert.AreEqual (0, own.ChildSize ());
      mine.PushValue (1f);
    }

    // What a script exposed, removed by a script that goes through the tree
    [UnityTest]
    public IEnumerator ANodeThatAScriptRemoved ()
    {
      yield return Setup ();
      var first = Add<CodeRobot> ("First");
      var second = Add<CodeRobot> ("Second");
      Assert.IsTrue (controller.Expose ("/robot/speed", first, nameof (CodeRobot.speed)));
      yield return null;
      var root = controller.SceneNode ();
      root.RemoveChild (Node.FindNode (root, "/robot"));
      CollectionAssert.AreEqual (new[] { "/" }, Addresses ());
      // In the same frame, then in the next ones
      Assert.IsTrue (controller.Expose ("/robot/speed", second, nameof (CodeRobot.speed)));
      first.speed = 2;
      yield return Frames (2);
      StringAssert.Contains ("\"VALUE\":1.0", Get ("/robot/speed"));
      Send ("/robot/speed", 3);
      yield return Until (() => second.speed == 3);
      Assert.AreEqual (3f, second.speed);
      Assert.AreEqual (2f, first.speed);

      // Its parameter alone
      Node.FindNode (root, "/robot/speed").RemoveParameter ();
      Assert.IsTrue (controller.Expose ("/robot/speed", first, nameof (CodeRobot.speed)));
      yield return Frames (2);
      StringAssert.Contains ("\"VALUE\":2.0", Get ("/robot/speed"));
      Assert.IsTrue (controller.Unexpose ("/robot/speed"));
      Assert.IsFalse (controller.Unexpose ("/robot/speed"));
      CollectionAssert.AreEqual (new[] { "/" }, Addresses ());
    }

    [UnityTest]
    public IEnumerator TheConsoleSaysWhatIsWrong ()
    {
      yield return Setup ();
      robot = Add<CodeRobot> ("Some robot");
      foreach (var address in new[] { "robot/speed", "/", "", null, "/a//b", "/a/", "/a#b", "/a*", "/été" }) {
        ExpectRefusal ("a full address is names after slashes");
        Assert.IsFalse (controller.Expose (address, robot, nameof (CodeRobot.speed)), address);
      }
      ExpectRefusal ("no public field or property \"sped\"");
      Assert.IsFalse (controller.Expose ("/robot/speed", robot, "sped"));
      ExpectRefusal ("a UnityEngine.GameObject cannot be sent");
      Assert.IsFalse (controller.Expose ("/robot/target", robot, nameof (CodeRobot.target)));
      ExpectRefusal ("null or destroyed");
      Assert.IsFalse (controller.Expose ("/robot/speed", (CodeRobot)null, nameof (CodeRobot.speed)));
      ExpectRefusal ("is a struct");
      Assert.IsFalse (controller.Expose ("/robot/x", robot.transform.position, nameof (Vector3.x)));
      ExpectRefusal ("cannot be read");
      Assert.IsFalse (controller.Expose<float> ("/robot/x", null));
      var gone = robot;
      UnityEngine.Object.DestroyImmediate (robot.gameObject);
      ExpectRefusal ("null or destroyed");
      Assert.IsFalse (controller.Expose ("/robot/speed", gone, nameof (CodeRobot.speed)));
      yield return null;
      CollectionAssert.AreEqual (new[] { "/" }, Addresses ());

      var c = controller;
      UnityEngine.Object.DestroyImmediate (controller.gameObject);
      Assert.IsTrue (Ossia.Controller.main == null);
      ExpectRefusal ("the Controller is not started");
      Assert.IsFalse (c.Expose ("/show/time", () => Time.time));
      Assert.IsFalse (c.Unexpose ("/show/time"));
    }

    // An address is refused when, and only when, the library would change it
    [UnityTest]
    public IEnumerator TheCharactersOfTheLibrary ()
    {
      yield return Setup ();
      LogAssert.ignoreFailingMessages = true;
      for (char ch = ' '; ch < 127; ch++) {
        if (ch == '/')
          continue;
        // The names the library changes become the same one: told apart
        var name = "a" + (int)ch + ch + "b";
        var kept = controller.SceneNode ().AddChild (name).GetName () == name;
        Assert.AreEqual (kept, controller.Expose ("/code/" + name, () => 1f), "'" + ch + "'");
      }
    }

    // 1 000 objects that come and go while a client reads the tree and writes
    // in it without a pause. The server runs on a thread of its own: a value
    // that comes for a parameter being removed must not be set on it.
    [UnityTest]
    [NUnit.Framework.Timeout (120000)]
    public IEnumerator AThousandObjectsComeAndGoUnderAClient ()
    {
      yield return Setup ();
      const int rounds = 100, each = 5;
      var running = true;
      int reads = 0, writes = 0, failures = 0;
      var port = wsPort;
      var reader = new Thread (() => {
        while (Volatile.Read (ref running)) {
          try {
            Http (port, "/");
            Interlocked.Increment (ref reads);
            // Each takes a port of the machine for a while
            Thread.Sleep (1);
          } catch (Exception) {
            Interlocked.Increment (ref failures);
          }
        }
      });
      var to = new IPEndPoint (IPAddress.Loopback, oscPort);
      var writer = new Thread (() => {
        var messages = new List<byte[]> ();
        for (int i = 0; i < each; i++) {
          messages.Add (Osc ("/code/" + i + "/speed", 3));
          messages.Add (Osc ("/Object " + i + "/Ossia.Tests.CodeGain/gain", 3));
        }
        using (var u = new UdpClient ())
          for (int i = 0; Volatile.Read (ref running); i++) {
            var m = messages [i % messages.Count];
            u.Send (m, m.Length, to);
            Interlocked.Increment (ref writes);
            // About 20 messages a millisecond
            if (i % 20 == 0)
              Thread.Sleep (1);
          }
      });
      reader.Start ();
      writer.Start ();
      double longest = 0;
      var clock = new System.Diagnostics.Stopwatch ();
      var alive = new List<GameObject> ();
      try {
        for (int round = 0; round < rounds; round++) {
          for (int i = 0; i < each; i++) {
            var r = new GameObject ("Code").AddComponent<CodeRobot> ();
            controller.Expose ("/code/" + i + "/speed", r, nameof (CodeRobot.speed));
            alive.Add (r.gameObject);
            var m = new GameObject ("Object " + i);
            m.AddComponent<CodeGain> ();
            m.AddComponent<ExposeAttributes> ();
            alive.Add (m);
          }
          yield return Frames (2);
          clock.Restart ();
          foreach (var go in alive)
            UnityEngine.Object.DestroyImmediate (go);
          longest = Math.Max (longest, clock.Elapsed.TotalMilliseconds);
          alive.Clear ();
          yield return Frames (2);
        }
      } finally {
        Volatile.Write (ref running, false);
        reader.Join ();
        writer.Join ();
      }
      yield return Frames (2);
      Debug.Log ("EXPOSE come and go: " + 2 * rounds * each + " objects, " + reads + " reads, " + failures + " failed, "
        + writes + " writes, the removal of " + 2 * each + " objects took " + longest.ToString ("0.0") + " ms at most");
      CollectionAssert.AreEqual (new[] { "/" }, Addresses ());
      Assert.Greater (reads, 0);
      Assert.AreEqual (0, failures);
    }

    // The library itself: a callback on a parameter is called on the thread
    // that sets its value, the thread of the network for a client's value
    static class Native
    {
      public delegate void ValueCallback (IntPtr ctx, IntPtr value);

      [DllImport ("ossia")]
      public static extern IntPtr ossia_node_get_parameter (IntPtr node);

      [DllImport ("ossia")]
      public static extern IntPtr ossia_parameter_add_callback (IntPtr parameter, IntPtr callback, IntPtr ctx);

      [DllImport ("ossia")]
      public static extern void ossia_parameter_remove_callback (IntPtr parameter, IntPtr index);

      [DllImport ("ossia")]
      public static extern void ossia_value_free (IntPtr value);
    }

    static readonly Native.ValueCallback holdTheValue = HoldTheValue;
    static readonly ManualResetEventSlim valueHeld = new ManualResetEventSlim ();
    static readonly ManualResetEventSlim removalDone = new ManualResetEventSlim ();
    static readonly ManualResetEventSlim valueLeft = new ManualResetEventSlim ();
    static int mainThread, toHold;
    static volatile bool removedWhileHeld;

    // On the thread of the network, the first value only: held until a
    // removal asked meanwhile is done, one second at most
    [AOT.MonoPInvokeCallback (typeof (Native.ValueCallback))]
    static void HoldTheValue (IntPtr ctx, IntPtr value)
    {
      Native.ossia_value_free (value);
      if (Thread.CurrentThread.ManagedThreadId == mainThread || Interlocked.Exchange (ref toHold, 0) == 0)
        return;
      valueHeld.Set ();
      removedWhileHeld = removalDone.Wait (1000);
      valueLeft.Set ();
    }

    // The thread of the network applies the values of the clients, the main
    // thread adds and removes nodes: they take turns, or a value may be set
    // on a parameter being deleted. While the thread of the network holds a
    // value, a removal asked on the main thread waits until it is applied.
    [UnityTest]
    public IEnumerator ARemovalWaitsForAValueBeingApplied ()
    {
      yield return Setup ();
      ExposeTheStage ();
      yield return Frames (2);
      var node = Node.FindNode (controller.SceneNode (), "/robot/speed");
      var parameter = Native.ossia_node_get_parameter (node.GetNode ());
      Assert.AreNotEqual (IntPtr.Zero, parameter);
      mainThread = Thread.CurrentThread.ManagedThreadId;
      valueHeld.Reset ();
      removalDone.Reset ();
      valueLeft.Reset ();
      removedWhileHeld = false;
      Volatile.Write (ref toHold, 1);
      var index = Native.ossia_parameter_add_callback (parameter, Marshal.GetFunctionPointerForDelegate (holdTheValue), IntPtr.Zero);
      try {
        Send ("/robot/speed", 2);
        Assert.IsTrue (valueHeld.Wait (3000), "no value applied on the thread of the network");
        Assert.IsTrue (controller.Unexpose ("/light/level"));
        removalDone.Set ();
        Assert.IsTrue (valueLeft.Wait (3000));
        Assert.IsFalse (removedWhileHeld, "/light/level was removed while the thread of the network applied a value");
      } finally {
        Volatile.Write (ref toHold, 0);
        valueLeft.Wait (3000);
        Native.ossia_parameter_remove_callback (parameter, index);
      }
      yield return Until (() => robot.speed == 2);
      Assert.AreEqual (2f, robot.speed);
    }

    // What a script looked up and dropped is finalized on a thread of its
    // own, after the node it showed was removed
    [UnityTest]
    public IEnumerator DroppedNodesOutliveWhatTheyShow ()
    {
      yield return Setup ();
      robot = Add<CodeRobot> ("Some robot");
      for (int i = 0; i < 40; i++) {
        Assert.IsTrue (controller.Expose ("/robot/speed", robot, nameof (CodeRobot.speed)));
        LookUpAndDrop ();
        GC.Collect ();
        Assert.IsTrue (controller.Unexpose ("/robot/speed"));
      }
      GC.Collect ();
      GC.WaitForPendingFinalizers ();
      yield return Frames (2);
      CollectionAssert.AreEqual (new[] { "/" }, Addresses ());
    }

    [MethodImpl (MethodImplOptions.NoInlining)]
    void LookUpAndDrop ()
    {
      for (int i = 0; i < 100; i++)
        Assert.IsNotNull (Node.FindNode (controller.SceneNode (), "/robot/speed").GetParameter ());
    }

    // The cost of many objects that go at once, as when a scene is unloaded:
    // measured, for the log
    [UnityTest]
    [NUnit.Framework.Timeout (120000)]
    public IEnumerator ManyObjectsGoAtOnce ()
    {
      yield return Setup ();
      foreach (var n in new[] { 100, 200, 400 }) {
        var all = new List<GameObject> ();
        for (int i = 0; i < n; i++) {
          var r = new GameObject ("Code").AddComponent<CodeRobot> ();
          Assert.IsTrue (controller.Expose ("/code/" + i + "/speed", r, nameof (CodeRobot.speed)));
          all.Add (r.gameObject);
        }
        yield return Frames (2);
        var clock = System.Diagnostics.Stopwatch.StartNew ();
        foreach (var go in all)
          UnityEngine.Object.DestroyImmediate (go);
        yield return Frames (2);
        Debug.Log ("EXPOSE go at once: " + n + " objects in " + clock.Elapsed.TotalMilliseconds.ToString ("0.0") + " ms, two frames included");
        CollectionAssert.AreEqual (new[] { "/" }, Addresses ());
      }
    }
  }
}
