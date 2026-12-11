using System;
using System.Reflection;
using System.Collections.Generic;
using UnityEngine;

namespace Ossia
{
  //! What a parameter is bound to: a field or a property of an object, or two
  //! functions
  internal class Member
  {
    public readonly Type type;
    //! null: it cannot be read, nothing is published
    public readonly Func<object> get;
    //! null: it cannot be written, a value of a client is not applied
    public readonly Action<object> set;

    public Member (Type type, Func<object> get, Action<object> set)
    {
      this.type = type;
      this.get = get;
      this.set = set;
    }

    public Member (object target, FieldInfo f)
      : this (f.FieldType, () => f.GetValue (target), v => f.SetValue (target, v))
    {
    }

    //! canWrite: false, what the property sets is not written
    public Member (object target, PropertyInfo p, bool canWrite)
    {
      type = p.PropertyType;
      if (p.CanRead)
        get = () => p.GetValue (target, null);
      if (canWrite)
        set = v => p.SetValue (target, v, null);
    }
  }

  //! A parameter of the Controller's tree and the member it is bound to
  internal class OssiaEnabledElement
  {
    public readonly Ossia.Parameter ossia_parameter;
    //! Its address in the tree of the Controller
    public readonly string address;
    //! Its key in the Controller
    public IntPtr registered;
    //! A script took it out of the tree
    public bool Removed { get { return ossia_parameter.ossia_parameter == IntPtr.Zero; } }

    readonly Member member;
    // Called with each value of a client that is applied
    readonly Action<object> received;

    object previousValue;
    // The values SendUpdates pushed that have not come back yet
    readonly Published published = new Published ();
    // The frame whose bundle carries the last value published, sent at the
    // end of it by the Controller; -1 when the value left at once (no
    // bundles, or no Controller)
    int pendingFrame = -1;
    // A value published that is still in the bundle of this frame: newer
    // than a value received now, it wins. Once the bundle has left, the
    // parameter holds the newest value: a value received older than the
    // bundle is no longer the parameter's (Replaced), a newer one is applied.
    // Whether the echo of the bundle has come back tells nothing then: the
    // Controller's queue keeps the order of each thread, not the order
    // between them, and gives a value a client sent after the bundle, put
    // there by the network thread of the server, before the echo, put there
    // by the main thread when the bundle left.
    bool Pending ()
    {
      return published.Any && pendingFrame == Time.frameCount;
    }

    public OssiaEnabledElement (Member member, ossia_type t, Place place, Action<object> received = null)
    {
      this.member = member;
      this.received = received;
      address = place.address;

      ossia_parameter = place.node.CreateParameter (member.type, t);
      SendUpdates (null);
      // Pushed before the Controller registers the parameter: no message
      // comes back for it.
      published.Clear ();
    }

    //! Ossia -> C#
    public void ReceiveUpdates ()
    {
      ReceiveUpdates (ossia_parameter.GetValue ());
    }

    //! A message of the queue, with its value: the parameter may already
    //! hold a later one, and a message per value keeps Published in step
    public void ReceiveUpdates (Ossia.Value value)
    {
      if (member.get == null || member.set == null)
        return;
      try {
        var new_val = value.Get (member.type);

        // The message queue also receives the values pushed here: applying
        // one would undo what the script changed since, and a transform set
        // back would hold the object a frame behind the script that moves
        // it. When the object publishes before the Controller reads its
        // queue, the value of the frame before comes back after the one of
        // this frame is published.
        if (published.CameBack (new_val))
          return;
        if (Published.Replaced (new_val, ossia_parameter.GetValue ().Get (member.type)))
          return;

        var cur_val = member.get ();
        // A change of the script that has not left yet (its Update ran after
        // the exposed object's), or that leaves in this frame's bundle: newer
        // than the value received, it wins, and the device and its clients
        // end at it. Applying the value received lost it, or left the field
        // at it while the bundle took the device to the change, depending on
        // the order Unity runs the scripts in.
        if (!Published.Same (cur_val, previousValue) || Pending ())
          return;
        if (!Published.Same (new_val, cur_val)) {
          member.set (new_val);
        }
        // A value received does not leave again: SendUpdates sees no change
        previousValue = new_val;
        if (received != null)
          received (new_val);
      } catch (Exception e) {
        Debug.LogWarning (e.Message);
      }
    }

    //! C# -> Ossia, through the Controller; at once without it
    public void SendUpdates (Controller controller)
    {
      if (member.get == null)
        return;
      var val = member.get ();
      // A string not set yet: no value to send
      if (val == null)
        return;
      if (!Published.Same (val, previousValue)) {
        previousValue = Published.Snapshot (val);
        published.Add (Published.Snapshot (val));
        pendingFrame = controller != null && controller.bundles ? Time.frameCount : -1;
        if (controller != null)
          controller.Publish (ossia_parameter, new Value (val));
        else
          ossia_parameter.PushValue (new Value (val));
      }
    }
  }

  //! A component of an exposed object, with the parameters of its members
  internal class OssiaEnabledComponent
  {
    public readonly Component component;
    //! Its node; none while all its members have a full address
    public Place place;

    public readonly List<OssiaEnabledElement> elements = new List<OssiaEnabledElement> ();

    public OssiaEnabledComponent (Component comp)
    {
      component = comp;
    }

    //! Ossia -> C#
    public void ReceiveUpdates ()
    {
      foreach (var e in elements) {
        e.ReceiveUpdates ();
      }
    }

    //! C# -> Ossia
    public void SendUpdates (Controller controller)
    {
      foreach (var e in elements) {
        e.SendUpdates (controller);
      }
    }
  }
}
