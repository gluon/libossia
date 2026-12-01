using System.Collections.Generic;

namespace Ossia
{
  //! The values a binding pushed, in order, until each one comes back
  //! through the Controller's message queue
  internal class Published
  {
    // A value comes back at the latest a frame after it left: more than
    // that is a value whose message was lost, kept no longer
    const int Kept = 16;
    readonly List<object> values = new List<object> ();

    public void Add (object v)
    {
      values.Add (v);
      if (values.Count > Kept)
        values.RemoveAt (0);
    }

    public void Clear ()
    {
      values.Clear ();
    }

    //! Values pushed have not come back yet
    public bool Any { get { return values.Count > 0; } }

    //! v is a value pushed here: it and the ones pushed before it are back
    public bool CameBack (object v)
    {
      int i = values.FindIndex (p => Same (v, p));
      if (i < 0)
        return false;
      values.RemoveRange (0, i + 1);
      return true;
    }

    //! A value of the queue that is not the parameter's any more: what
    //! replaced it left after it, and has its own message
    public static bool Replaced (object v, object current)
    {
      return !Same (v, current);
    }

    //! The same value once it went through the library, which holds floats:
    //! a double compared as the float it becomes, an array by its elements.
    //! Equals alone took a double back for another value, and an array for
    //! another one whatever it held.
    public static bool Same (object a, object b)
    {
      if (ReferenceEquals (a, b))
        return true;
      if (a == null || b == null)
        return false;
      if (a is double da && b is double db)
        return ((float)da).Equals ((float)db);
      if (a is System.Collections.IList la && b is System.Collections.IList lb) {
        if (la.Count != lb.Count)
          return false;
        for (int i = 0; i < la.Count; i++)
          if (!Same (la [i], lb [i]))
            return false;
        return true;
      }
      return a.Equals (b);
    }

    //! What a binding keeps of a value it sent or received: an array is
    //! copied, as the script may change it in place
    public static object Snapshot (object v)
    {
      return v is System.Array a ? a.Clone () : v;
    }
  }
}
