using System;
using System.Reflection;
using System.Collections.Generic;
using UnityEngine;

namespace Ossia
{
  internal interface OssiaEnabledElement
  {
    void ReceiveUpdates ();
    void ReceiveUpdates (Ossia.Value value);
  }

  //! Used to register C# fields to Ossia
  internal class OssiaEnabledField : OssiaEnabledElement
  {
    public OssiaEnabledComponent parent;

    public FieldInfo field;
    public string attribute;

    public Ossia.Node ossia_node;
    public Ossia.Parameter ossia_parameter;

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

    public OssiaEnabledField (FieldInfo f, string attr, OssiaEnabledComponent par, ossia_type t)
    {
      field = f;
      attribute = attr;
      parent = par;

      ossia_node = parent.component_node.AddChild (attr);
      ossia_parameter = ossia_node.CreateParameter (f.FieldType, t);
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
      try {
        var new_val = value.Get (field.FieldType);

        // The message queue also receives the values pushed here: applying
        // one would undo what the script changed since. When the object
        // publishes before the Controller reads its queue, the value of the
        // frame before comes back after the one of this frame is published.
        if (published.CameBack (new_val))
          return;
        if (Published.Replaced (new_val, ossia_parameter.GetValue ().Get (field.FieldType)))
          return;

        var cur_val = field.GetValue (parent.component);
        // A change of the script that has not left yet (its Update ran after
        // the exposed object's), or that leaves in this frame's bundle: newer
        // than the value received, it wins, and the device and its clients
        // end at it. Applying the value received lost it, or left the field
        // at it while the bundle took the device to the change, depending on
        // the order Unity runs the scripts in.
        if (!Published.Same (cur_val, previousValue) || Pending ())
          return;
        if (!Published.Same (new_val, cur_val)) {
          field.SetValue (parent.component, new_val);
        }
        // A value received does not leave again: SendUpdates sees no change
        previousValue = new_val;
        parent.OnReceived (attribute, new_val);
      } catch (Exception e) {
        Debug.LogWarning (e.Message);
      }
    }

    //! C# -> Ossia, through the Controller; at once without it
    public void SendUpdates (Controller controller)
    {
      var val = field.GetValue (parent.component);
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

  //! Used to register C# properties to Ossia
  internal class OssiaEnabledProperty : OssiaEnabledElement
  {
    public OssiaEnabledComponent parent;

    public PropertyInfo field;
    public string attribute;

    public Ossia.Node ossia_node;
    public Ossia.Parameter ossia_parameter;

    object previousValue;
    // The values SendUpdates pushed that have not come back yet
    readonly Published published = new Published ();
    // As for a field: the frame whose bundle carries the last value
    // published, -1 when it left at once
    int pendingFrame = -1;
    // As for a field: a value published still in the bundle of this frame
    bool Pending ()
    {
      return published.Any && pendingFrame == Time.frameCount;
    }

    public OssiaEnabledProperty (PropertyInfo f, string attr, OssiaEnabledComponent par, ossia_type t)
    {
      field = f;
      attribute = attr;
      parent = par;

      ossia_node = parent.component_node.AddChild (attr);
      ossia_parameter = ossia_node.CreateParameter (f.PropertyType, t);
      SendUpdates (null);
      published.Clear ();
    }

    //! Ossia -> C#
    public void ReceiveUpdates ()
    {
      ReceiveUpdates (ossia_parameter.GetValue ());
    }

    public void ReceiveUpdates (Ossia.Value value)
    {
      if (field.CanRead && field.CanWrite) {   
        try {
          var new_val = value.Get (field.PropertyType);

          // As for a field: a published transform set back would hold the
          // object a frame behind the script that moves it.
          if (published.CameBack (new_val))
            return;
          if (Published.Replaced (new_val, ossia_parameter.GetValue ().Get (field.PropertyType)))
            return;

          var cur_val = field.GetValue (parent.component, null);
          // As for a field: the script's change wins
          if (!Published.Same (cur_val, previousValue) || Pending ())
            return;
          if (!Published.Same (new_val, cur_val)) {
            field.SetValue (parent.component, new_val, null);
          }
          previousValue = new_val;
          parent.OnReceived (attribute, new_val);
        } catch (Exception e) {
          Debug.LogWarning (e.Message);
        }
      }
    }

    //! C# -> Ossia, through the Controller; at once without it
    public void SendUpdates (Controller controller)
    {
      if (field.CanRead) {
        var val = field.GetValue (parent.component, null);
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
  }

  //! A component whose fields have some [Ossia.Expose] attributes
  internal class OssiaEnabledComponent
  {
    public Component component;
    public Ossia.Node component_node;
    // The object that exposes it, which raises Received
    public ExposedObject owner;

    public List<OssiaEnabledField> fields = new List<OssiaEnabledField> ();
    public List<OssiaEnabledProperty> properties = new List<OssiaEnabledProperty> ();

    public OssiaEnabledComponent (Component comp, Ossia.Node node, ExposedObject owner = null)
    {
      component = comp;
      component_node = node;
      this.owner = owner;
    }

    internal void OnReceived (string name, object value)
    {
      if (owner != null)
        owner.OnReceived (name, value);
    }

    //! Ossia -> C#
    public void ReceiveUpdates ()
    {
      foreach (var field in fields) {
        field.ReceiveUpdates ();
      }
      foreach (var property in properties) {
        property.ReceiveUpdates ();
      }
    }

    //! C# -> Ossia
    public void SendUpdates (Controller controller)
    {
      foreach (var field in fields) {
        field.SendUpdates (controller);
      }
      foreach (var property in properties) {
        property.SendUpdates (controller);
      }
    }
  }
}