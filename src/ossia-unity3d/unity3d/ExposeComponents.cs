using System;
using System.Reflection;
using System.Collections.Generic;
using UnityEngine;

namespace Ossia
{
  //! Expose an object through ossia.
  //! This shows all the components put in the component list
  public class ExposeComponents : ExposedObject
  {
    public string NodeName = "Object";
    public List<Component> components;

    void RegisterComponent (Component component, Place place)
    {
      var flags = BindingFlags.Public | BindingFlags.Instance | BindingFlags.DeclaredOnly;
      var fields = component.GetType ().GetFields (flags);
      var properties = component.GetType ().GetProperties ();

      if (fields.Length == 0 && properties.Length == 0)
        return;
      
      // The node of the component
      var ossia_c = new OssiaEnabledComponent (component);
      ossia_c.place = place;

      ossia_components.Add (ossia_c);

      // Create nodes for all the fields that were exposed
      foreach (var field in fields) {
        // Get the type of the field
        ossia_type t;
        try {
          t = Ossia.Value.GetOssiaType (field.FieldType);
        } catch {
          continue;
        }

        Bind (ossia_c, field, field.Name, t);
      }


      // Create nodes for all the fields that were exposed
      foreach (PropertyInfo prop in properties) {
        var prop_t = prop.PropertyType;
        if (prop_t == typeof(UnityEngine.Transform)) { 
          // TODO
        } else if (prop_t == typeof(UnityEngine.Component)) { 
          try { 
            var subcomp = (Component)prop.GetValue (component, null);
            RegisterComponent (subcomp, AddNode (place, prop.Name));
          } catch {
          }
        } else { 
          // Get the type of the field
          ossia_type t;
          try {
            t = Ossia.Value.GetOssiaType (prop_t);
          } catch { 
            continue;
          }

          Bind (ossia_c, prop, prop.Name, t);
        }
      }
    }

    public override void Start ()
    {
      if (child_node != null) {
        Debug.Log ("Object already registered.");        
        return;
      }

      controller = Controller.Get ();
      if (controller.SceneNode () == null) {
        Debug.Log ("scene_node == null");
        return;
      }
      // An object destroyed in this frame may still have its node
      if (WaitsFor (NodeName, new List<string> ()))
        return;

      // The server reads the tree on its own thread: not an object half there
      lock (NetworkContext.Turn) {
        var place = AddNode (controller.Tree.Root, NodeName);
        child_node = place.node;
        foreach (var c in components) {
          RegisterComponent (c, AddNode (place, c.GetType ().Name));
        }
      }
    }
  }
}
