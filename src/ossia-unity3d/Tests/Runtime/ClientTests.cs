using System;
using System.Collections;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;

namespace Ossia.Tests
{
  public class ClientFields : MonoBehaviour
  {
    public float level;
    public float p0, p1, p2, p3, p4, p5, p6, p7;
    public bool flag;
  }

  // A libossia server in the test, built as ossia-max builds the device of an
  // ossia.device: a multiplex protocol exposed through the OSCQuery server
  // of ossia-max, on a network context.
  class TestServer
  {
    public readonly string Name;
    public readonly int OscPort, WsPort;
    public Device Device;
    public Parameter Level;
    public readonly List<Parameter> P = new List<Parameter> ();
    NetworkContext ctx;
    IntPtr callback;

    [DllImport ("ossia")] static extern IntPtr ossia_node_get_parameter (IntPtr node);
    [DllImport ("ossia")] static extern IntPtr ossia_parameter_add_callback (IntPtr param, IntPtr callback, IntPtr ctx);
    [DllImport ("ossia")] static extern float ossia_value_to_float (IntPtr value);
    delegate void ValueCallback (IntPtr ctx, IntPtr value);
    static readonly ValueCallback onValue = OnValue;
    //! The values /level received from the network, not the ones the test pushed
    public static readonly ConcurrentQueue<float> Received = new ConcurrentQueue<float> ();
    static int mainThread;

    [AOT.MonoPInvokeCallback (typeof (ValueCallback))]
    static void OnValue (IntPtr ctx, IntPtr value)
    {
      if (Thread.CurrentThread.ManagedThreadId != mainThread)
        Received.Enqueue (ossia_value_to_float (value));
    }

    public TestServer (string name, int osc, int ws, float level = 0.3f)
    {
      Name = name;
      OscPort = osc;
      WsPort = ws;
      mainThread = Thread.CurrentThread.ManagedThreadId;
      ctx = new NetworkContext ();
      var local = new Local ();
      Device = new Device (local, name);
      var root = Device.GetRootNode ();
      var levelNode = Node.CreateNode (root, "/level");
      Level = levelNode.CreateParameter (ossia_type.FLOAT);
      Level.PushValue (level);
      for (int i = 0; i < 8; i++)
        P.Add (Node.CreateNode (root, "/p" + i).CreateParameter (ossia_type.FLOAT));
      callback = Watch (levelNode);
      local.ExposeTo (new OSCQuery (ctx, osc, ws));
      ctx.Start ();
    }

    //! The values the node receives from the network go to Received too
    public static IntPtr Watch (Node node)
    {
      return ossia_parameter_add_callback (ossia_node_get_parameter (node.GetNode ()), Marshal.GetFunctionPointerForDelegate (onValue), IntPtr.Zero);
    }

    public string Url { get { return "ws://127.0.0.1:" + WsPort; } }

    public void Stop ()
    {
      if (Device == null)
        return;
      ctx.Stop ();
      Device.Free ();
      ctx.Free ();
      Device = null;
    }

    public static float[] Drain ()
    {
      var l = new List<float> ();
      while (Received.TryDequeue (out var v))
        l.Add (v);
      return l.ToArray ();
    }
  }

  // Ossia.Client and Ossia.Remote against a libossia server: the tree is
  // read, the server's value reaches the field, every change of the field
  // leaves, nothing comes back, the client reconnects, finds a device by its
  // name, and sends what changes in a frame in one bundle.
  public class ClientTests
  {
    const int OscPort = 29234;
    const int WsPort = 29678;

    TestServer server;
    GameObject clientObject, shape;
    Client client;
    ClientFields fields;
    UdpSink sink;
    readonly List<UnityEngine.Object> created = new List<UnityEngine.Object> ();

    [UnityTearDown]
    public IEnumerator Destroy ()
    {
      if (sink != null)
        sink.Dispose ();
      sink = null;
      foreach (var o in created)
        if (o != null)
          UnityEngine.Object.DestroyImmediate (o);
      created.Clear ();
      if (server != null)
        server.Stop ();
      server = null;
      yield return null;
    }

    IEnumerator Connect (string target, int index = 0)
    {
      while (TestServer.Received.TryDequeue (out _)) { }
      if (server == null)
        server = new TestServer ("ossia_unity_client_server", OscPort + index, WsPort + index);

      shape = new GameObject ("Shape");
      created.Add (shape);
      fields = shape.AddComponent<ClientFields> ();

      clientObject = new GameObject ("OssiaClient");
      created.Add (clientObject);
      clientObject.SetActive (false);
      client = clientObject.AddComponent<Client> ();
      client.server = target ?? server.Url;
      clientObject.SetActive (true);

      AddRemote ("/level", "level");
      yield return Until (() => client.Status == ClientStatus.Connected, 10);
      Assert.AreEqual (ClientStatus.Connected, client.Status, client.LastError);
      yield return null;
    }

    Remote AddRemote (string address, string member)
    {
      // As a script adds one: enabled at once, set right after
      var r = shape.AddComponent<Remote> ();
      r.client = client;
      r.address = address;
      r.target = fields;
      r.member = member;
      return r;
    }

    // The entry of this client in ?PEERS once the server applied
    // the LISTEN of /level, or after 3 s. A value the server changes before it
    // applied the LISTEN of a client is not sent to that client (README, Known
    // limits): a test that pushes right after a Remote binds waits for it.
    string listenEntry = "";
    IEnumerator UntilServerHasListen ()
    {
      var name = "\"NAME\":\"unity_client_" + client.GetInstanceID () + "_1\"";
      listenEntry = "";
      float end = Time.realtimeSinceStartup + 3;
      while (!listenEntry.Contains ("\"LISTEN\":[\"/level\"]") && Time.realtimeSinceStartup < end) {
        string connections;
        using (var web = new WebClient ())
          connections = web.DownloadString ("http://127.0.0.1:" + server.WsPort + "/?PEERS");
        var at = connections.IndexOf (name, StringComparison.Ordinal);
        listenEntry = at < 0 ? "" : connections.Substring (at, connections.IndexOf ('}', at) - at);
        if (!listenEntry.Contains ("\"LISTEN\":[\"/level\"]"))
          yield return new WaitForSecondsRealtime (0.1f);
      }
    }

    static IEnumerator Until (Func<bool> done, float seconds)
    {
      float end = Time.realtimeSinceStartup + seconds;
      while (!done () && Time.realtimeSinceStartup < end)
        yield return null;
    }

    [UnityTest]
    public IEnumerator TreeReadAndValuesBothWays ()
    {
      yield return Connect (null);
      Assert.IsTrue (client.Device.GetRootNode ().ChildSize () >= 9, "tree read");

      // The server's value, read with the tree
      yield return Until (() => fields.level == 0.3f, 2);
      Assert.AreEqual (0.3f, fields.level, "value of the server on connection");

      // Server -> field, once the server sends /level to this client
      yield return UntilServerHasListen ();
      StringAssert.Contains ("\"LISTEN\":[\"/level\"]", listenEntry, "the server has the LISTEN of /level");
      server.Level.PushValue (0.8f);
      yield return Until (() => fields.level == 0.8f, 2);
      Assert.AreEqual (0.8f, fields.level, "value of the server applied");

      // Field -> server
      fields.level = 0.42f;
      yield return Until (() => server.Level.GetValue ().GetFloat () == 0.42f, 2);
      Assert.AreEqual (0.42f, server.Level.GetValue ().GetFloat (), "field sent");

      yield return new WaitForSecondsRealtime (0.3f);
      var received = TestServer.Drain ();
      Debug.Log ("CLIENT received by the server: " + string.Join (" ", received));
      Assert.AreEqual (new[] { 0.42f }, received, "the server receives the change once, and not its own values");
    }

    // Received: a value of the device applied to the field, not what the
    // field sends
    [UnityTest]
    public IEnumerator RemoteRaisesReceivedForTheValuesOfTheDevice ()
    {
      yield return Connect (null);
      var remote = shape.GetComponent<Remote> ();
      yield return Until (() => fields.level == 0.3f, 2);
      var received = new List<object> ();
      remote.Received += v => received.Add (v);

      for (int i = 0; i < 5; i++) {
        fields.level = 0.5f + i / 10f;
        yield return null;
      }
      yield return new WaitForSecondsRealtime (0.3f);
      Assert.IsEmpty (received, "after changes made in Unity");

      server.Level.PushValue (0.25f);
      yield return Until (() => received.Count > 0, 2);
      Assert.AreEqual (new object[] { 0.25f }, received.ToArray ());
    }

    [UnityTest]
    public IEnumerator InspectorAndAnimationAreSent ()
    {
      yield return Connect (null);
      yield return Until (() => fields.level == 0.3f, 2);
      TestServer.Drain ();

#if UNITY_EDITOR
      var so = new UnityEditor.SerializedObject (fields);
      so.FindProperty ("level").floatValue = 0.55f;
      so.ApplyModifiedProperties ();
      yield return Until (() => TestServer.Received.Contains (0.55f), 2);
      Assert.Contains (0.55f, TestServer.Drain (), "Inspector");
#endif

      var clip = new AnimationClip { legacy = true };
      clip.SetCurve ("", typeof (ClientFields), "level", AnimationCurve.Linear (0, 0, 0.5f, 1));
      var animation = shape.AddComponent<Animation> ();
      animation.AddClip (clip, "ramp");
      animation.Play ("ramp");
      yield return new WaitForSecondsRealtime (0.8f);
      animation.Stop ();
      yield return new WaitForSecondsRealtime (0.3f);
      var ramp = TestServer.Drain ();
      Debug.Log ("CLIENT animation values received by the server=" + ramp.Length);
      Assert.Greater (ramp.Length, 1, "animation");
    }

    // The server and a script write the same address, in turn, for 5 s
    [UnityTest]
    public IEnumerator NoEchoWhenBothWriteFor5Seconds ()
    {
      yield return Connect (null);
      TestServer.Drain ();
      const float ServerBase = 1000, ScriptBase = 2000;

      int serverWrites = 0, scriptWrites = 0;
      var all = new List<float> ();
      float end = Time.realtimeSinceStartup + 5;
      for (int i = 0; Time.realtimeSinceStartup < end; i++) {
        if (i % 2 == 0)
          server.Level.PushValue (ServerBase + (serverWrites++ % 900));
        else
          fields.level = ScriptBase + (scriptWrites++ % 900);
        yield return new WaitForSecondsRealtime (1f / 120);
        all.AddRange (TestServer.Drain ());
      }

      server.Level.PushValue (ServerBase + 950);
      yield return Until (() => fields.level == ServerBase + 950, 2);
      Assert.AreEqual (ServerBase + 950, fields.level, "Unity converges on the server's last value");

      fields.level = ScriptBase + 950;
      yield return Until (() => TestServer.Received.Contains (ScriptBase + 950), 2);
      all.AddRange (TestServer.Drain ());
      Assert.Contains (ScriptBase + 950, all, "the server receives the script's last value");

      yield return new WaitForSecondsRealtime (1);
      var after = TestServer.Drain ();
      all.AddRange (after);
      var echoes = all.Count (v => v >= ServerBase && v < ScriptBase);
      Debug.Log ("CLIENT serverWrites=" + serverWrites + " scriptWrites=" + scriptWrites
        + " received=" + all.Count + " echoes=" + echoes + " afterStop=" + after.Length);
      Assert.AreEqual (0, echoes, "values the server wrote came back to it");
      Assert.AreEqual (0, after.Length, "messages after both stopped");
      Assert.LessOrEqual (all.Count, scriptWrites + 1, "at most one message per change of the field");
    }

    // A node the server adds after the connection reaches the client, and
    // the Remote waiting for it binds
    [UnityTest]
    public IEnumerator AddressAddedLaterBinds ()
    {
      yield return Connect (null, 4);
      var later = AddRemote ("/later", "p0");
      yield return new WaitForSecondsRealtime (0.5f);
      Assert.IsFalse (later.Bound, "no /later yet");

      var p = Node.CreateNode (server.Device.GetRootNode (), "/later").CreateParameter (ossia_type.FLOAT);
      p.PushValue (0.7f);
      yield return Until (() => later.Bound && fields.p0 == 0.7f, 3);
      Assert.IsTrue (later.Bound, "bound once the server added it");
      Assert.AreEqual (0.7f, fields.p0, "its value applied");
    }

    // Rule R18 of spec/, binding writes nothing: a leaf whose value the field
    // cannot take, a float for a bool, a bool for a float. The field keeps its
    // own value, and that value left for the server at
    // the binding, at each connection. A change of the field leaves.
    [UnityTest]
    public IEnumerator BindingToAValueTheFieldCannotTakeWritesNothing ()
    {
      server = new TestServer ("ossia_unity_client_server", OscPort + 8, WsPort + 8);
      var root = server.Device.GetRootNode ();
      var number = Node.CreateNode (root, "/number");
      number.CreateParameter (ossia_type.FLOAT).PushValue (0.3f);
      TestServer.Watch (number);
      var toggle = Node.CreateNode (root, "/toggle");
      toggle.CreateParameter (ossia_type.BOOL).PushValue (false);
      TestServer.Watch (toggle);

      yield return Connect (null, 8);
      fields.flag = true;
      fields.p1 = 0.77f;
      var a = AddRemote ("/number", "flag");
      var b = AddRemote ("/toggle", "p1");
      yield return Until (() => a.Bound && b.Bound, 3);
      Assert.IsTrue (a.Bound && b.Bound, "both bound");
      yield return new WaitForSecondsRealtime (0.5f);
      Assert.AreEqual (new float[0], TestServer.Drain (), "binding wrote the value of a field");

      fields.flag = false;
      yield return Until (() => !TestServer.Received.IsEmpty, 2);
      yield return new WaitForSecondsRealtime (0.3f);
      Assert.AreEqual (1, TestServer.Drain ().Length, "a change of the field leaves, once");

      client.Disconnect ();
      fields.flag = true;
      client.Connect ();
      yield return Until (() => a.Bound && b.Bound, 10);
      Assert.IsTrue (a.Bound && b.Bound, "both bound again");
      yield return new WaitForSecondsRealtime (0.5f);
      Assert.AreEqual (new float[0], TestServer.Drain (), "binding again wrote the value of a field");
    }

    // The value of a node the server adds while the client is connected
    // reaches the Remote once, then once for each change: the server sends
    // two ATTRIBUTES_CHANGED for a new parameter, and the mirror read the
    // value for each.
    [UnityTest]
    public IEnumerator AddressAddedLaterGetsItsValueOnce ()
    {
      yield return Connect (null, 5);
      var later = AddRemote ("/later", "p0");
      var received = new List<object> ();
      later.Received += v => received.Add (v);
      yield return new WaitForSecondsRealtime (0.5f);
      Assert.IsFalse (later.Bound, "no /later yet");

      // Set without a push: what the client gets is what it reads
      var p = Node.CreateNode (server.Device.GetRootNode (), "/later").CreateParameter (ossia_type.FLOAT);
      p.SetValue (new Value (0.7f));
      yield return Until (() => later.Bound && fields.p0 == 0.7f, 3);
      Assert.AreEqual (0.7f, fields.p0, "its value applied");
      yield return new WaitForSecondsRealtime (0.5f);
      Debug.Log ("CLIENT added node, received: " + string.Join (" ", received));
      Assert.AreEqual (1, received.Count (v => v.Equals (0.7f)), "the added value: " + string.Join (" ", received));

      p.PushValue (0.9f);
      yield return Until (() => fields.p0 == 0.9f, 2);
      yield return new WaitForSecondsRealtime (0.5f);
      Debug.Log ("CLIENT added node, after one change: " + string.Join (" ", received));
      Assert.AreEqual (1, received.Count (v => v.Equals (0.9f)), "one change: " + string.Join (" ", received));
    }

    // The server lists a Client under the name of its device: the name a
    // client of the package for Max takes is not given to this one. A Max
    // on the machine connects to this server too, under its own process.
    [UnityTest]
    public IEnumerator ServerListsTheClientUnderItsOwnName ()
    {
      yield return Connect (null, 6);
      var name = "\"NAME\":\"unity_client_" + client.GetInstanceID () + "_1\"";
      string connections = "";
      float end = Time.realtimeSinceStartup + 3;
      while (!connections.Contains (name) && Time.realtimeSinceStartup < end) {
        using (var web = new WebClient ())
          connections = web.DownloadString ("http://127.0.0.1:" + server.WsPort + "/?PEERS");
        yield return new WaitForSecondsRealtime (0.1f);
      }
      Debug.Log ("CLIENT connections: " + connections);
      StringAssert.Contains (name, connections);
      StringAssert.DoesNotContain ("max_client_" + System.Diagnostics.Process.GetCurrentProcess ().Id, connections);
    }

    // A client gets only what it listens to: the Remote of /level listens to
    // /level, and a value of /p0, which no Remote follows, does not come.
    // Read once, after, /p0 still holds the value read with the tree.
    [UnityTest]
    public IEnumerator ClientGetsOnlyWhatItsRemotesListenTo ()
    {
      yield return Connect (null, 7);
      yield return Until (() => fields.level == 0.3f, 2);
      yield return UntilServerHasListen ();
      Debug.Log ("CLIENT listens: " + listenEntry);
      StringAssert.Contains ("\"LISTEN\":[\"/level\"]", listenEntry, "the client listens to /level only");

      server.P[0].PushValue (0.5f);
      server.Level.PushValue (0.8f);
      yield return Until (() => fields.level == 0.8f, 2);
      Assert.AreEqual (0.8f, fields.level, "the value listened to");
      yield return new WaitForSecondsRealtime (0.3f);
      var p0 = Node.FindNode (client.Device.GetRootNode (), "/p0").GetParameter ();
      Assert.AreEqual (0f, p0.GetValue ().GetFloat (), "a value no Remote follows does not come");
    }

    [UnityTest]
    public IEnumerator ReconnectsWhenTheServerComesBack ()
    {
      yield return Connect (null, 1);
      var url = server.Url;

      server.Stop ();
      server = null;
      LogAssert.Expect (LogType.Warning, "OSSIA client: lost " + url);
      yield return Until (() => client.Status == ClientStatus.Lost, 3);
      Assert.AreEqual (ClientStatus.Lost, client.Status, "after the server stopped");
      yield return new WaitForSecondsRealtime (1.5f);
      Assert.AreEqual (ClientStatus.Lost, client.Status, "while the server is away");

      server = new TestServer ("ossia_unity_client_server", OscPort + 1, WsPort + 1, 0.6f);
      yield return Until (() => client.Status == ClientStatus.Connected, 6);
      Assert.AreEqual (ClientStatus.Connected, client.Status, "after the server came back: " + client.LastError);
      yield return Until (() => fields.level == 0.6f, 2);
      Assert.AreEqual (0.6f, fields.level, "the value of the new server");

      fields.level = 0.9f;
      yield return Until (() => server.Level.GetValue ().GetFloat () == 0.9f, 2);
      Assert.AreEqual (0.9f, server.Level.GetValue ().GetFloat (), "field sent to the new server");
    }

    // A device whose tree takes more than 3 s to come, as a Live set of 64
    // tracks: ossia_LargeTreeBench serve (tests/Network), started by the
    // script that runs these tests, at OSSIA_TEST_LARGE_TREE_URL; ignored
    // without it.
    IEnumerator ConnectToLargeTree ()
    {
      var url = Environment.GetEnvironmentVariable ("OSSIA_TEST_LARGE_TREE_URL");
      if (string.IsNullOrEmpty (url))
        Assert.Ignore ("OSSIA_TEST_LARGE_TREE_URL is not set");
      clientObject = new GameObject ("OssiaClient");
      created.Add (clientObject);
      clientObject.SetActive (false);
      client = clientObject.AddComponent<Client> ();
      client.server = url;
      clientObject.SetActive (true);
      yield return null;
    }

    // The client waited 3 s for the tree, failed and tried again without end
    [UnityTest]
    public IEnumerator LargeTreeIsWaitedFor ()
    {
      yield return ConnectToLargeTree ();
      float t0 = Time.realtimeSinceStartup;
      yield return Until (() => client.Status == ClientStatus.Connected, 30);
      Debug.Log ("CLIENT large tree: " + client.Status + " after " + (Time.realtimeSinceStartup - t0) + " s " + client.LastError);
      Assert.AreEqual (ClientStatus.Connected, client.Status, client.LastError);
    }

    // Disconnected (Play stops, the object is disabled) while the tree is on
    // its way: the main thread is not held until the wait for the tree ends
    [UnityTest]
    public IEnumerator DisconnectWhileTheTreeComesDoesNotHold ()
    {
      yield return ConnectToLargeTree ();
      yield return new WaitForSecondsRealtime (1);
      Assert.AreEqual (ClientStatus.Connecting, client.Status, "the tree is on its way");
      var held = System.Diagnostics.Stopwatch.StartNew ();
      client.Disconnect ();
      held.Stop ();
      Debug.Log ("CLIENT large tree: Disconnect held the main thread " + held.ElapsedMilliseconds + " ms");
      Assert.Less (held.ElapsedMilliseconds, 500, "Disconnect held the main thread");
    }

    [UnityTest]
    public IEnumerator ConnectsByName ()
    {
      var name = "ossia_unity_client_test_" + System.Diagnostics.Process.GetCurrentProcess ().Id;
      server = new TestServer (name, OscPort + 2, WsPort + 2);
      yield return Connect (name, 2);
      Debug.Log ("CLIENT by name: " + name + " -> " + client.Url);
      StringAssert.EndsWith (":" + (WsPort + 2), client.Url);
      yield return Until (() => fields.level == 0.3f, 2);
      Assert.AreEqual (0.3f, fields.level);
    }

    // Eight fields changed in one frame leave in one datagram
    [UnityTest]
    public IEnumerator ChangesOfAFrameLeaveInOneBundle ()
    {
      yield return Connect (null, 3);
      for (int i = 0; i < 8; i++)
        AddRemote ("/p" + i, "p" + i);
      yield return null;
      yield return null;
      sink = new UdpSink (server.OscPort);

      SetAll (1);
      yield return new WaitForSecondsRealtime (0.3f);
      var bundled = sink.Drain ();
      Debug.Log ("CLIENT bundles on: datagrams=" + bundled.Length + " messages=" + bundled.Sum ());
      Assert.AreEqual (new[] { 8 }, bundled, "one datagram, eight messages");

      client.bundles = false;
      SetAll (2);
      yield return new WaitForSecondsRealtime (0.3f);
      var single = sink.Drain ();
      Debug.Log ("CLIENT bundles off: datagrams=" + single.Length + " messages=" + single.Sum ());
      Assert.AreEqual (8, single.Length, "bundles off: one datagram per value");
    }

    void SetAll (float v)
    {
      fields.p0 = fields.p1 = fields.p2 = fields.p3 = v;
      fields.p4 = fields.p5 = fields.p6 = fields.p7 = v;
    }
  }
}
