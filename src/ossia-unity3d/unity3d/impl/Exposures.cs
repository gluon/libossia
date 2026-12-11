using System;
using System.Collections.Generic;
using System.Reflection;
using UnityEngine;

namespace Ossia
{
  //! What scripts expose with Controller.Expose, and the parameters at a full
  //! address. On the main thread, as everything that touches the objects of
  //! Unity.
  internal class Exposures
  {
    // What a script exposed: the Controller publishes it, and takes it out
    // once its object is destroyed
    class Exposure
    {
      public OssiaEnabledElement element;
      // The object of Unity it reads, null for two functions or for an object
      // that is not one of Unity's
      public UnityEngine.Object owner;
      public bool owned;
      public bool Gone { get { return element.Removed || owned && owner == null; } }
    }

    readonly Controller controller;
    readonly AddressTree tree;
    readonly List<Exposure> exposed = new List<Exposure> ();

    public Exposures (Controller controller, AddressTree tree)
    {
      this.controller = controller;
      this.tree = tree;
    }

    //! A field or a property of target, with the options of options, at its
    //! address
    public bool Expose (object target, string member, Expose options)
    {
      var owner = target as UnityEngine.Object;
      if (target == null || target is UnityEngine.Object && owner == null)
        return Refuse (options.ExposedName, "its object is null or destroyed", null);
      var t = target.GetType ();
      if (t.IsValueType)
        return Refuse (options.ExposedName, t + " is a struct, and what comes here is a copy of it", null);
      var m = MemberOf (target, member);
      if (m == null)
        return Refuse (options.ExposedName, t + " has no public field or property \"" + member + "\"", owner);
      return Expose (m, options, t.Name + "." + member + (owner != null ? " of \"" + owner.name + "\"" : ""), owner);
    }

    public bool Expose (Member member, Expose options, string what, UnityEngine.Object owner)
    {
      // The address of an object destroyed in this frame is free
      RemoveGone ();
      var element = Add (member, options, what, owner, null);
      if (element == null)
        return false;
      exposed.Add (new Exposure { element = element, owner = owner, owned = owner != null });
      return true;
    }

    static Member MemberOf (object target, string name)
    {
      const BindingFlags flags = BindingFlags.Public | BindingFlags.Instance;
      var field = target.GetType ().GetField (name, flags);
      if (field != null)
        return new Member (target, field);
      foreach (var p in target.GetType ().GetProperties (flags))
        if (p.Name == name && p.GetIndexParameters ().Length == 0)
          return new Member (target, p, p.GetSetMethod () != null);
      return null;
    }

    //! A parameter at the full address of options. Null when it cannot be
    //! there: the console says why.
    public OssiaEnabledElement Add (Member member, Expose options, string what, UnityEngine.Object context, Action<object> received)
    {
      var address = options.ExposedName;
      if (!AddressTree.IsAddress (address)) {
        Refuse (address, "a full address is names after slashes, as /stage/fan/speed, "
          + "with letters, digits, spaces and . ~ _ ( ) - : = only", context);
        return null;
      }
      ossia_type t;
      try {
        t = Ossia.Value.GetOssiaType (member.type);
      } catch {
        Refuse (address, "a " + member.type + " cannot be sent (" + what + ")", context);
        return null;
      }
      if (member.get == null) {
        Refuse (address, what + " cannot be read", context);
        return null;
      }
      try {
        member.get ();
      } catch (Exception e) {
        Refuse (address, Cause (e), context);
        return null;
      }

      if (member.set == null)
        options.Access = ossia_access_mode.GET;
      // The server reads the tree on its own thread: not a parameter
      // without its options
      lock (NetworkContext.Turn) {
        Place place;
        string taken;
        if (!tree.AddAt (address, out place, out taken)) {
          RefuseTaken (address, what, taken, context);
          return null;
        }
        return Bind (member, t, place, options, what, received);
      }
    }

    //! A parameter at a node just added
    public OssiaEnabledElement Bind (Member member, ossia_type t, Place place, Expose options, string what, Action<object> received)
    {
      var element = new OssiaEnabledElement (member, t, place, received);
      if (options != null)
        options.Apply (element.ossia_parameter, member.type);
      tree.Name (place.address, what);
      controller.Register (element);
      return element;
    }

    public void Remove (OssiaEnabledElement element)
    {
      lock (NetworkContext.Turn) {
        controller.Unregister (element);
        // Another one may be at its address since
        if (!element.Removed)
          tree.RemoveParameter (element.address);
      }
    }

    public bool Unexpose (string address)
    {
      RemoveGone ();
      int i = exposed.FindIndex (e => e.element.address == address);
      if (i < 0)
        return false;
      Remove (i);
      return true;
    }

    void Remove (int i)
    {
      var element = exposed [i].element;
      exposed.RemoveAt (i);
      Remove (element);
    }

    //! The addresses of the objects destroyed
    public void RemoveGone ()
    {
      for (int i = exposed.Count - 1; i >= 0; i--)
        if (exposed [i].Gone)
          Remove (i);
    }

    //! What changed since the last frame
    public void SendUpdates ()
    {
      RemoveGone ();
      for (int i = 0; i < exposed.Count; i++) {
        var element = exposed [i].element;
        try {
          element.SendUpdates (controller);
        } catch (Exception e) {
          // Two functions on an object that was destroyed
          Debug.LogWarning ("OSSIA: " + element.address + " is no longer exposed: " + Cause (e));
          Remove (i--);
        }
      }
    }

    // A property called by its name wraps what it throws
    static string Cause (Exception e)
    {
      if (e is TargetInvocationException && e.InnerException != null)
        e = e.InnerException;
      return e.GetType ().Name + ", " + e.Message;
    }

    static bool Refuse (string address, string why, UnityEngine.Object context)
    {
      Debug.LogError ("OSSIA: " + address + " is not exposed: " + why, context);
      return false;
    }

    public static void RefuseTaken (string address, string what, string taken, UnityEngine.Object context)
    {
      Refuse (address, "it is already the address of " + (taken ?? "another parameter") + " (asked for " + what + ")", context);
    }
  }
}
