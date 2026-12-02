using System.Collections;
using System.Reflection;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;

namespace Ossia.Tests
{
  public class SendUpdatesFields : MonoBehaviour
  {
    [Ossia.Expose("flag")]
    public bool flag = true;
    [Ossia.Expose("speed")]
    public float speed = 45;
    // The library holds floats: a double comes back as the float it became,
    // an array as another array
    [Ossia.Expose("ratio")]
    public double ratio = 0.5;
    [Ossia.Expose("levels")]
    public float[] levels = { 0.5f, 0.5f };
  }

  // Send Updates on: what ExposeAttributes publishes comes back through the
  // Controller's message queue, which receives the local pushes too. Unity
  // calls the Update of the Controller, of ExposeAttributes and of the script
  // that moves the object in an order of its own; when the script runs between
  // the publication and the Controller, the Controller must not set back the
  // value published before the script changed it.
  public class SendUpdatesTests
  {
    // Ports of their own for each test, as the other tests of the package:
    // a destroyed Controller does not free its device.
    static int tests;

    Controller controller;
    ExposeAttributes expose;
    SendUpdatesFields fields;
    Parameter flag;

    IEnumerator Setup()
    {
      // ExposeAttributes registers with the first object named
      // OssiaController: the one an earlier test may have left.
      for (GameObject old; (old = GameObject.Find("OssiaController")) != null; )
        Object.DestroyImmediate(old);

      var go = new GameObject("OssiaController");
      go.SetActive(false);
      controller = go.AddComponent<Controller>();
      controller.oscPort = 21234 + tests;
      controller.wsPort = 25678 + tests;
      tests++;
      controller.resolveAnnouncedName = false;
      go.SetActive(true);

      var shape = new GameObject("Shape");
      fields = shape.AddComponent<SendUpdatesFields>();
      expose = shape.AddComponent<ExposeAttributes>();
      expose.sendUpdates = true;
      yield return null;
      yield return null;

      flag = Find("flag");
      Assert.IsNotNull(flag);
    }

    // From the node of this test's object: the objects of the tests before
    // are still in the tree, as Shape.1, Shape.2...
    Parameter Find(string name)
    {
      return Node.FindNode(expose.child_node, typeof(SendUpdatesFields).ToString() + "/" + name).GetParameter();
    }

    // What Unity calls once a frame on the Controller: the messages received
    // are applied to the fields and properties.
    void ControllerUpdate()
    {
      typeof(Controller).GetMethod("Update", BindingFlags.Instance | BindingFlags.NonPublic).Invoke(controller, null);
    }

    // What the object and the Controller do in a frame: the object publishes,
    // the Controller sends the bundle at the end of the frame.
    void Publish()
    {
      expose.SendUpdates();
      typeof(Controller).GetMethod("LateUpdate", BindingFlags.Instance | BindingFlags.NonPublic).Invoke(controller, null);
    }

    // The next test looks up its Controller by name: this one must be gone.
    [UnityTearDown]
    public IEnumerator Destroy()
    {
      if (fields != null)
        Object.DestroyImmediate(fields.gameObject);
      if (controller != null)
        Object.DestroyImmediate(controller.gameObject);
      yield return null;
    }

    [UnityTest]
    public IEnumerator BoolFieldKeepsTheValueSetInUnity()
    {
      yield return Setup();
      Assert.IsTrue(fields.flag);

      foreach (var v in new[] { false, true, false }) {
        fields.flag = v;
        for (int i = 0; i < 10; i++)
          yield return null;
        Assert.AreEqual(v, fields.flag, "field after 10 frames");
        Assert.AreEqual(v, flag.GetValue().GetBool(), "parameter after 10 frames");
      }
    }

    [UnityTest]
    public IEnumerator FieldChangedAfterThePublicationIsKept()
    {
      yield return Setup();

      fields.speed = 10;
      Publish();              // publishes 10
      fields.speed = 20;      // the script changes it again
      ControllerUpdate();     // receives the publication of 10
      Assert.AreEqual(20f, fields.speed);
    }

    [UnityTest]
    public IEnumerator RotationAfterThePublicationIsKept()
    {
      yield return Setup();
      var t = fields.transform;

      for (int i = 0; i < 10; i++) {
        Publish();
        t.Rotate(Vector3.up, 5);
        var rotated = t.rotation;
        ControllerUpdate();
        Assert.AreEqual(0f, Quaternion.Angle(rotated, t.rotation), 1e-3f, "step " + i);
      }
    }

    // A value received from a client still reaches the field, also when it
    // is the value published before.
    [UnityTest]
    public IEnumerator ValueFromAClientIsApplied()
    {
      yield return Setup();
      var speed = Find("speed");

      fields.speed = 10;
      Publish();
      ControllerUpdate();

      speed.PushValue(30f);   // as a client sets it
      ControllerUpdate();
      Assert.AreEqual(30f, fields.speed);

      expose.sendUpdates = false;
      speed.PushValue(10f);   // back to the value published before
      ControllerUpdate();
      Assert.AreEqual(10f, fields.speed);
    }

    // What a double and an array published come back as is recognized, and
    // not set back into the field: the double the script set, not the float
    // it became; the array the script set, not another one.
    [UnityTest]
    public IEnumerator DoubleAndArrayPublishedAreNotSetBack()
    {
      yield return Setup();
      var levels = new float[] { 0.1f, 0.2f };
      fields.ratio = 0.1;
      fields.levels = levels;
      Publish();
      ControllerUpdate();     // receives what was published
      Assert.AreEqual(0.1, fields.ratio, "the double the script set");
      Assert.AreSame(levels, fields.levels, "the array the script set");
    }

    // The order Unity runs the scripts in is not fixed. A script changes the
    // field after the object published, and a client writes in the same
    // frame: the change of the script is newer, it is kept and leaves.
    [UnityTest]
    public IEnumerator ChangeNotSentYetWinsOverAValueReceived()
    {
      yield return Setup();
      var speed = Find("speed");
      fields.speed = 10;
      Publish();
      ControllerUpdate();     // 10 everywhere

      fields.speed = 20;      // the script, after the object published
      speed.PushValue(30f);   // a client, in the same frame
      ControllerUpdate();     // receives 30
      Assert.AreEqual(20f, fields.speed, "field once the value of the client is received");
      Publish();
      ControllerUpdate();
      Assert.AreEqual(20f, fields.speed, "field");
      Assert.AreEqual(20f, speed.GetValue().GetFloat(), "parameter");
    }

    // The object publishes, a client writes before the Controller's Update,
    // and the bundle of the frame leaves at its end: the field and the
    // parameter end at the same value.
    [UnityTest]
    public IEnumerator ValueReceivedWhileTheBundleWaitsKeepsFieldAndParameterTogether()
    {
      yield return Setup();
      var speed = Find("speed");
      fields.speed = 10;
      Publish();
      ControllerUpdate();     // 10 everywhere

      fields.speed = 20;
      expose.SendUpdates();   // 20, in the bundle of the frame
      speed.PushValue(30f);   // a client
      ControllerUpdate();     // receives 30
      typeof(Controller).GetMethod("LateUpdate", BindingFlags.Instance | BindingFlags.NonPublic).Invoke(controller, null);
      ControllerUpdate();     // 20 comes back
      Assert.AreEqual(speed.GetValue().GetFloat(), fields.speed, "field and parameter");
      Assert.AreEqual(20f, fields.speed, "the change of the script");
    }
  }
}
