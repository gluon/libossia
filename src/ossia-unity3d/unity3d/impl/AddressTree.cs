using System;
using System.Collections.Generic;

namespace Ossia
{
  //! A node and its address in the tree of the Controller
  internal struct Place
  {
    public Ossia.Node node;
    public string address;
  }

  //! The nodes the package adds to the tree of a Controller, and takes out
  //! when nothing is left under them. A node that a script added itself, with
  //! Node.AddChild, is never taken out.
  internal class AddressTree
  {
    class Added
    {
      public Ossia.Node node;
      // An exposed object has it. Otherwise it is there for what is under
      // it, or for a parameter exposed at its full address.
      public bool claimed;
      // What its parameter is bound to, for the console
      public string what;
    }

    readonly Ossia.Node root;
    readonly Dictionary<string, Added> added = new Dictionary<string, Added> ();

    public AddressTree (Ossia.Node root)
    {
      this.root = root;
    }

    public Place Root { get { return new Place { node = root, address = "" }; } }

    //! The library keeps this name as it is: the other characters, it
    //! replaces with _ (is_valid_character_for_name)
    public static bool IsName (string name)
    {
      if (string.IsNullOrEmpty (name))
        return false;
      foreach (char c in name)
        if (!(c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9' || ".~_()-: =".IndexOf (c) >= 0))
          return false;
      return true;
    }

    //! A full address: /a, /a/b...
    public static bool IsAddress (string address)
    {
      return !string.IsNullOrEmpty (address) && address [0] == '/'
        && Array.TrueForAll (address.Substring (1).Split ('/'), IsName);
    }

    static string Parent (string address)
    {
      return address.Substring (0, address.LastIndexOf ('/'));
    }

    // Null once a script removed it
    Added Find (string address)
    {
      Added a;
      if (!added.TryGetValue (address, out a))
        return null;
      if (a.node.GetNode () != IntPtr.Zero)
        return a;
      added.Remove (address);
      return null;
    }

    static bool HasParameter (Ossia.Node node)
    {
      return Network.ossia_node_get_parameter (node.GetNode ()) != IntPtr.Zero;
    }

    // A child by its name, which the library changes when it is taken
    // (Robot.1) or when it cannot hold it
    Place Add (Place parent, string name, bool claimed)
    {
      var node = parent.node.AddChild (name);
      string address = parent.address + "/" + node.GetName ();
      added [address] = new Added { node = node, claimed = claimed };
      return new Place { node = node, address = address };
    }

    //! The node of an exposed object, or of one of its components. A node
    //! that is only on the way to a full address is taken as it is: with
    //! /Robot/speed exposed by a script, the object Robot is at /Robot all
    //! the same, not at /Robot.1.
    public Place AddNode (Place parent, string name)
    {
      var address = parent.address + "/" + name;
      var a = IsName (name) ? Find (address) : null;
      if (a == null || a.claimed)
        return Add (parent, name, true);
      a.claimed = true;
      return new Place { node = a.node, address = address };
    }

    //! An exposed object has the node of this name under parent: another
    //! object that asks for it gets name.1
    public bool Claimed (Place parent, string name)
    {
      var a = IsName (name) ? Find (parent.address + "/" + name) : null;
      return a != null && a.claimed;
    }

    //! A parameter the package added is at this full address
    public bool HasParameterAt (string address)
    {
      var a = IsAddress (address) ? Find (address) : null;
      return a != null && HasParameter (a.node);
    }

    //! The same for a parameter of an exposed object. False when a full
    //! address already has its place: taken tells what is there.
    public bool AddLeaf (Place parent, string name, out Place place, out string taken)
    {
      taken = null;
      var a = IsName (name) ? Find (parent.address + "/" + name) : null;
      if (a != null && !a.claimed && HasParameter (a.node)) {
        place = new Place { node = null, address = parent.address + "/" + name };
        taken = a.what;
        return false;
      }
      place = AddNode (parent, name);
      return true;
    }

    //! The node at a full address, added with the ones on the way when they
    //! are missing. False when a parameter is there already: taken tells
    //! what it is bound to, null when the package does not know.
    public bool AddAt (string address, out Place place, out string taken)
    {
      place = Root;
      taken = null;
      foreach (var name in address.Substring (1).Split ('/')) {
        var next = place.address + "/" + name;
        var a = Find (next);
        var node = a != null ? a.node : Ossia.Node.FindNode (place.node, name);
        place = node != null ? new Place { node = node, address = next } : Add (place, name, false);
      }
      if (!HasParameter (place.node))
        return true;
      var there = Find (address);
      taken = there != null ? there.what : null;
      return false;
    }

    //! What the parameter at an address is bound to
    public void Name (string address, string what)
    {
      var a = Find (address);
      if (a != null)
        a.what = what;
    }

    //! Takes a parameter out of the tree
    public void RemoveParameter (string address)
    {
      var a = Find (address);
      if (a == null) {
        // Exposed at the node of a script, which keeps it
        var node = Ossia.Node.FindNode (root, address);
        if (node != null)
          node.RemoveParameter ();
        return;
      }
      a.what = null;
      if (a.claimed || a.node.ChildSize () > 0)
        a.node.RemoveParameter ();
      else
        Remove (address, a);
      Prune (Parent (address));
    }

    //! The object that had this node is gone: it is taken out, now or with
    //! the last parameter under it
    public void Release (string address)
    {
      var a = Find (address);
      if (a == null)
        return;
      a.claimed = false;
      Prune (address);
    }

    // Takes out the node at address, then the ones above, up to the first
    // that has a use
    void Prune (string address)
    {
      for (; address != ""; address = Parent (address)) {
        var a = Find (address);
        if (a == null || a.claimed || a.node.ChildSize () > 0 || HasParameter (a.node))
          return;
        Remove (address, a);
      }
    }

    void Remove (string address, Added a)
    {
      added.Remove (address);
      var above = Parent (address);
      var up = Find (above);
      var parent = above == "" ? root : up != null ? up.node : Ossia.Node.FindNode (root, above);
      if (parent != null)
        parent.RemoveChild (a.node);
    }
  }
}
