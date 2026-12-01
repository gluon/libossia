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

    //! v is a value pushed here: it and the ones pushed before it are back
    public bool CameBack (object v)
    {
      int i = values.FindIndex (p => v.Equals (p));
      if (i < 0)
        return false;
      values.RemoveRange (0, i + 1);
      return true;
    }

    //! A value of the queue that is not the parameter's any more: what
    //! replaced it left after it, and has its own message
    public static bool Replaced (object v, object current)
    {
      return !System.Collections.StructuralComparisons.StructuralEqualityComparer.Equals (v, current);
    }
  }
}
