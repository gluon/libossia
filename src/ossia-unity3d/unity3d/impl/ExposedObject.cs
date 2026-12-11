using System;
using System.Reflection;
using System.Collections.Generic;
using UnityEngine;

namespace Ossia
{
  public abstract class ExposedObject : MonoBehaviour
  {
    //! Pushes to the clients, each frame, what changed in Unity. On by default;
    //! a scene keeps the value it saved.
    public bool sendUpdates = true;
    public Ossia.Node child_node;
    internal List<OssiaEnabledComponent> ossia_components = new List<OssiaEnabledComponent>();
    protected Ossia.Controller controller = null;

    //! A value from a client applied to a field or a property, on the main
    //! thread: its exposed name and the value. Not for what Unity publishes.
    public event Action<string, object> Received;
    internal void OnReceived (string name, object value)
    {
      Received?.Invoke (name, value);
    }

    public abstract void Start();
    public void ReceiveUpdates()
    {
      if (child_node == null) {
        Start ();
      }

      if (!child_node.GetValueUpdating ()) 
        child_node.SetValueUpdating (true);

      foreach (var component in ossia_components) {
        component.ReceiveUpdates ();
      }
    }

    public void SendUpdates()
    {
      if (child_node == null) {
        Start ();
      }

      if(child_node.GetValueUpdating())
        child_node.SetValueUpdating (false);

      foreach (var component in ossia_components) {
        component.SendUpdates (controller);
      }
    }

    public void Update()
    {
      // Its Controller was destroyed, and its parameters with it
      if (child_node != null && controller == null)
        return;

      if (child_node == null) {
        Debug.Log("Object not registered.");  
        Start ();
      }

      if (sendUpdates) {
        SendUpdates ();
      }
    }

    // The addresses of the nodes of this object
    readonly List<string> nodes = new List<string> ();

    internal Place AddNode (Place parent, string name)
    {
      var place = controller.Tree.AddNode (parent, name);
      nodes.Add (place.address);
      return place;
    }

    //! A parameter of this object: under the node of its component, or at
    //! the full address its options give
    internal void Bind (OssiaEnabledComponent c, MemberInfo m, string name, ossia_type t, Expose options = null)
    {
      var member = m is FieldInfo
        ? new Member (c.component, (FieldInfo)m)
        : new Member (c.component, (PropertyInfo)m, ((PropertyInfo)m).CanWrite);
      var what = c.component.GetType ().Name + "." + m.Name + " of \"" + gameObject.name + "\"";
      Action<object> received = v => OnReceived (name, v);

      OssiaEnabledElement element = null;
      if (options != null && options.FullAddress) {
        element = controller.Exposures.Add (member, options, what, c.component, received);
      } else {
        Place place;
        string taken;
        if (controller.Tree.AddLeaf (c.place, name, out place, out taken)) {
          nodes.Add (place.address);
          element = controller.Exposures.Bind (member, t, place, options, what, received);
        } else {
          Exposures.RefuseTaken (place.address, what, taken, c.component);
        }
      }
      if (element != null)
        c.elements.Add (element);
    }

    //! Its addresses go with it
    protected virtual void OnDestroy ()
    {
      // Play stops, or its Controller was destroyed, and the tree with it
      if (child_node == null || controller == null || controller.Exposures == null)
        return;
      lock (NetworkContext.Turn) {
        foreach (var address in nodes)
          controller.Tree.Release (address);
        foreach (var c in ossia_components)
          foreach (var element in c.elements)
            controller.Exposures.Remove (element);
      }
      nodes.Clear ();
      ossia_components.Clear ();
    }

  }
}