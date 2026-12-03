// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The echo of a value published by an exposed field of Unity
// (src/ossia-unity3d/unity3d/impl/Published.cs), without Unity: compiled
// with Published.cs alone into a console program, see README.md here.
//
// A binding recognizes the values it pushed when they come back through the
// Controller's message queue. They come back as the library holds them: a
// double as a float, an array as another array.
using System;

namespace Ossia.Tests
{
  static class PublishedTest
  {
    static int failures;

    static void Check (bool ok, string what)
    {
      Console.WriteLine ((ok ? "ok    " : "FAIL  ") + what);
      if (!ok)
        failures++;
    }

    // What Value.Get gives back for a value pushed: the library holds floats
    static object Back (object v)
    {
      switch (v) {
      case double d:
        return (double)(float)d;
      case float[] a:
        return (float[])a.Clone ();
      case int[] a:
        return (int[])a.Clone ();
      default:
        return v;
      }
    }

    static int Main ()
    {
      {
        var p = new Published ();
        p.Add (0.1);
        Check (p.CameBack (Back (0.1)), "a double comes back as the float the library holds");
      }
      {
        var p = new Published ();
        var a = new float[] { 0.1f, 0.2f };
        p.Add (a);
        Check (p.CameBack (Back (a)), "a float[] comes back as another array of the same values");
      }
      {
        var p = new Published ();
        var a = new int[] { 1, 2, 3 };
        p.Add (a);
        Check (p.CameBack (Back (a)), "an int[] comes back as another array of the same values");
      }
      {
        var p = new Published ();
        p.Add (0.25f);
        Check (p.CameBack (0.25f), "a float comes back as itself");
        Check (!p.CameBack (0.25f), "and only once");
      }
      {
        var p = new Published ();
        p.Add (0.1);
        Check (!p.CameBack (Back (0.2)), "another double did not come back");
        var a = new float[] { 0.1f, 0.2f };
        p.Add (a);
        Check (!p.CameBack (new float[] { 0.1f, 0.3f }), "nor another array");
      }
      {
        var p = new Published ();
        p.Add (1);
        p.Add (2);
        Check (p.CameBack (2) && !p.CameBack (1), "the values pushed before it are back with it");
      }
      Check (!Published.Replaced (Back (0.1), Back (0.1)), "a value the parameter still holds is not replaced");
      Check (Published.Replaced (0.25, 0.5), "another one is");

      Console.WriteLine (failures == 0 ? "PASS" : failures + " FAILURE(S)");
      return failures == 0 ? 0 : 1;
    }
  }
}
