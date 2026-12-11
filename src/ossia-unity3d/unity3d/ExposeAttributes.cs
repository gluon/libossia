using System;
using System.Reflection;
using System.Collections.Generic;
using UnityEngine;

namespace Ossia
{

  //! Expose an object through ossia.
  //! This shows only the transform and the fields explicitly marked with [Ossia.Expose].
  public class ExposeAttributes : ExposedObject
  {
    void RegisterComponent(Component component)
    {
      // The public fields of its class and of the classes it derives from
      const BindingFlags flags = BindingFlags.Public | BindingFlags.Instance;

      // Find the fields and the properties that are marked for exposition
      OssiaEnabledComponent ossia_c = null;
      foreach (FieldInfo field in component.GetType ().GetFields (flags))
        RegisterMember (component, field, field.FieldType, ref ossia_c);
      foreach (PropertyInfo prop in component.GetType ().GetProperties ())
        RegisterMember (component, prop, prop.PropertyType, ref ossia_c);
    }

    void RegisterMember (Component component, MemberInfo member, Type type, ref OssiaEnabledComponent ossia_c)
    {
      if (!Attribute.IsDefined (member, typeof(Ossia.Expose)))
        return;

      // Get the type of the member
      ossia_type t;
      try { t = Ossia.Value.GetOssiaType (type); } catch { return; }

      if (ossia_c == null) {
        ossia_c = new OssiaEnabledComponent (component);
        ossia_components.Add (ossia_c);
      }

      var attr = (Ossia.Expose) Attribute.GetCustomAttribute (member, typeof(Ossia.Expose));

      // Create a node for the component, unless the member has no use for it
      if (!attr.FullAddress && ossia_c.place.node == null)
        ossia_c.place = AddNode (object_place, component.GetType ().ToString ());

      Bind (ossia_c, member, NameOf (attr, member.Name), t, attr);
    }

    // The transform once: localPosition, eulerAngles, localEulerAngles,
    // localRotation, right, up, forward and lossyScale say again what these
    // say, and set back they disagree with them: up or right holds a part of
    // the orientation only, and the object takes another one.
    static readonly string[] transformProperties = { "position", "rotation", "localScale" };

    void RegisterTransform()
    {
      var ossia_c = new OssiaEnabledComponent (this.transform);
      ossia_c.place = AddNode (object_place, "transform");
      ossia_components.Add (ossia_c);

      foreach (var name in transformProperties)
      {
        var prop = typeof(Transform).GetProperty (name);
        var t = Ossia.Value.GetOssiaType (prop.PropertyType);

        // A vector has no unit of its own: the position has one
        Bind (ossia_c, prop, name, t, name == "position" ? new Ossia.Expose { Unit = "position.cart3D" } : null);
      }
    }

    // The full addresses its attributes ask for
    List<string> FullAddresses ()
    {
      var addresses = new List<string> ();
      const BindingFlags flags = BindingFlags.Public | BindingFlags.Instance;
      foreach (var component in this.gameObject.GetComponents <Component>()) {
        if (component == null)
          continue;
        var type = component.GetType ();
        foreach (MemberInfo m in type.GetFields (flags))
          AddFullAddress (m, addresses);
        foreach (MemberInfo m in type.GetProperties ())
          AddFullAddress (m, addresses);
      }
      return addresses;
    }

    static void AddFullAddress (MemberInfo member, List<string> addresses)
    {
      var attr = (Ossia.Expose) Attribute.GetCustomAttribute (member, typeof(Ossia.Expose));
      if (attr != null && attr.FullAddress)
        addresses.Add (attr.ExposedName);
    }

    // [Ossia.Expose] without a name: the name of the field or property
    static string NameOf (Ossia.Expose attr, string member)
    {
      return string.IsNullOrEmpty (attr.ExposedName) ? member : attr.ExposedName;
    }

    public override void Start()
    {
      if (child_node != null) {
        Debug.Log("Object already registered.");        
        return;
      }

      controller = Controller.Get ();
      scene_node = controller.SceneNode ();
      if (scene_node == null) {
        Debug.Log("scene_node == null");  
        return;
      }
      // An object destroyed in this frame may still have them
      if (WaitsFor (this.gameObject.name, FullAddresses ()))
        return;

      // The server reads the tree on its own thread: not an object half there
      lock (NetworkContext.Turn) {
        object_place = AddNode (controller.Tree.Root, this.gameObject.name);
        child_node = object_place.node;

        // For each component, we check the public fields.
        // If these fields have the Ossia.Expose attribute,
        // then we create node structures for them.
        foreach (var component in this.gameObject.GetComponents <Component>()) {
          RegisterComponent (component);
        }

        // We also register the transform in all cases.
        RegisterTransform ();
      }
    }

    Ossia.Node scene_node;
    // The node of the object
    Place object_place;
  }
}

