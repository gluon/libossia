using System.Runtime;
using System.Runtime.InteropServices;
using System.Collections.Generic;
using System;

namespace Ossia {
  public class Node
  {
    internal IntPtr ossia_node = IntPtr.Zero;
    Parameter ossia_parameter = null;
    bool updating = false;
    IntPtr node_ossia_remove_callback = IntPtr.Zero;
    GCHandle self_handle;

    // IL2CPP calls back into C# only through static methods: the Node comes
    // back through a weak handle passed as the callback's context.
    static readonly Network.ossia_node_callback node_remove_callback = OnNodeDeleting;
    static readonly IntPtr node_remove_callback_ptr = Marshal.GetFunctionPointerForDelegate (node_remove_callback);

    // The library keeps these callbacks in lists of its own, which the
    // finalizers of Node and Parameter change from their thread. Taken after
    // NetworkContext.Turn, never before.
    internal static readonly object callbacks = new object ();

    [AOT.MonoPInvokeCallback (typeof (Network.ossia_node_callback))]
    static void OnNodeDeleting(IntPtr ctx, IntPtr node)
    {
      var self = GCHandle.FromIntPtr (ctx).Target as Node;
      if (self != null)
        self.CleanupCallback ();
    }

    private void CleanupCallback()
    {
      lock (callbacks) {
        if (ossia_node != IntPtr.Zero && node_ossia_remove_callback != IntPtr.Zero) {
          Network.ossia_node_remove_deleting_callback (ossia_node, node_ossia_remove_callback);

          ossia_node = IntPtr.Zero;
          ossia_parameter = null;
          node_ossia_remove_callback = IntPtr.Zero;
        }
        if (self_handle.IsAllocated)
          self_handle.Free ();
      }
    }

    public Node(IntPtr n)
    {
      ossia_node = n;

      // Until its finalizer has run: its node may be deleted before that
      self_handle = GCHandle.Alloc (this, GCHandleType.WeakTrackResurrection);
      lock (callbacks)
        node_ossia_remove_callback = Network.ossia_node_add_deleting_callback(ossia_node, node_remove_callback_ptr, GCHandle.ToIntPtr (self_handle));

      var addr = Network.ossia_node_get_parameter (ossia_node);
      if (addr != IntPtr.Zero) {
        ossia_parameter = new Ossia.Parameter (addr);
      }
    }

    ~Node()
    {
      CleanupCallback ();
    }

    public string GetName()
    {
      if (ossia_node != IntPtr.Zero) {
        IntPtr nameptr = Network.ossia_node_get_name (ossia_node);
        if (nameptr != IntPtr.Zero) {
          string name = Marshal.PtrToStringAnsi (nameptr);
          Network.ossia_string_free (nameptr);
          return name;
        }
      }
      return null;
    }

    public Node AddChild (string name)
    {
      if (ossia_node != IntPtr.Zero) {
        lock (NetworkContext.Turn) {
          var cld = Network.ossia_node_add_child (ossia_node, name);
          if (cld != IntPtr.Zero) {
            return new Node (cld);
          }
        }
      }
      return null;
    }

    public void RemoveChild(Node child)
    {
      if (child != null && ossia_node != IntPtr.Zero) {
        lock (NetworkContext.Turn)
          lock (callbacks)
            Network.ossia_node_remove_child (ossia_node, child.ossia_node);
      }
    }

    public int ChildSize()
    {
      if(ossia_node != IntPtr.Zero)
        return Network.ossia_node_child_size(ossia_node);
      return 0;
    }

    public Node GetChild(int child)
    {
      if (ossia_node != IntPtr.Zero) {
        var cld = Network.ossia_node_get_child (ossia_node, child);
        if (cld != IntPtr.Zero) {
          return new Node (cld);
        }
      }
      return null;
    }

    // The one it had may have been removed through another Node
    bool HasParameter()
    {
      return ossia_parameter != null && ossia_parameter.ossia_parameter != IntPtr.Zero;
    }

    public Parameter CreateParameter(ossia_type type)
    {
      if(ossia_node != IntPtr.Zero && !HasParameter ()) {
        lock (NetworkContext.Turn)
          ossia_parameter = new Parameter (Network.ossia_node_create_parameter (ossia_node, type));
      }
      return ossia_parameter;
    }

    public Parameter CreateParameter(Type t, ossia_type ossia_t)
    {
      if (ossia_node != IntPtr.Zero && !HasParameter ()) {

        IntPtr p;
        lock (NetworkContext.Turn) {
          p = Network.ossia_node_create_parameter (ossia_node, ossia_t);
          ossia_parameter = new Parameter (p);
        }

        // A vector is a size, a direction, a position: no unit of its own
        if (t == typeof(UnityEngine.Quaternion)) {
          Network.ossia_parameter_set_unit (p, "orientation.quaternion");
        } else if (t == typeof(UnityEngine.Color)) {
          Network.ossia_parameter_set_unit (p, "color.rgba");
        } else if (t == typeof(UnityEngine.Color32)) {
          Network.ossia_parameter_set_unit (p, "color.rgba8");
        }
      }

      return ossia_parameter;
    }

    public void RemoveParameter()
    {
      if (ossia_node != IntPtr.Zero) {
        lock (NetworkContext.Turn)
          lock (callbacks)
            Network.ossia_node_remove_parameter (ossia_node);
      }
      ossia_parameter = null;
    }

    public IntPtr GetNode() {
      return ossia_node;
    }
    public Ossia.Parameter GetParameter() {
      return ossia_parameter;
    }

    public bool GetValueUpdating() {
      return updating;
    }
    public void SetValueUpdating(bool b)
    {
      if (ossia_node != IntPtr.Zero) {
        if (ossia_parameter != null) {
          ossia_parameter.SetValueUpdating (b);
        }

        for (int i = 0; i < ChildSize (); i++) {
          Node child = GetChild (i);
          child.SetValueUpdating (b);
        }

        updating = b;
      }
    }

    //! Usage: Node.CreateNode(myRootNode, "/foo/baz/bar");
    public static Node CreateNode(Node root, string s)
    {
      if (root.ossia_node != IntPtr.Zero) {
        lock (NetworkContext.Turn) {
          IntPtr p = Network.ossia_node_create(root.ossia_node, s);
          return new Node(p);
        }
      }
      return null;
    }
    //! Usage: Node.FindNode(myRootNode, "/foo/baz/bar");
    public static Node FindNode(Node root, string s)
    {
      if (root.ossia_node != IntPtr.Zero) {
        IntPtr p = Network.ossia_node_find (root.ossia_node, s);
        if (p != IntPtr.Zero)
          return new Node (p);
      }
        return null;
    }

    //! Usage: Node.FindPattern(myRootNode, "/foo/baz.*");
    public static unsafe Node[] FindPattern(Node root, string s)
    {
      if (root.ossia_node != IntPtr.Zero) {
        IntPtr data;
        UIntPtr size;

        Network.ossia_node_find_pattern (root.ossia_node, s, out data, out size);
        int sz = (int)size;
        if (sz == 0)
          return null;

        void** ptr = (void**)data.ToPointer();
        Node[] arr = new Node[sz];
        for (int i = 0; i < sz; i++) {
          arr[i] = new Node(new IntPtr(ptr[i]));
        }
        Network.ossia_node_array_free (data);
        return arr;
      }
      return null;
    }

    //! Usage: Node.FindPattern(myRootNode, "/foo/baz.*");
    public static unsafe Node[] CreatePattern(Node root, string s)
    {
      if (root.ossia_node != IntPtr.Zero) {
        IntPtr data;
        UIntPtr size;

        lock (NetworkContext.Turn)
          Network.ossia_node_create_pattern (root.ossia_node, s, out data, out size);
        int sz = (int)size;
        if (sz == 0)
          return null;

        void** ptr = (void**)data.ToPointer();
        Node[] arr = new Node[sz];
        for (int i = 0; i < sz; i++) {
          arr[i] = new Node(new IntPtr(ptr[i]));
        }
        Network.ossia_node_array_free (data);
        return arr;
      }
      return null;
    }
  }
}
