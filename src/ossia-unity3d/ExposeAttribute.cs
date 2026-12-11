using System.Runtime;
using System.Runtime.InteropServices;
using System.Collections.Generic;
using System;
using UnityEngine;

namespace Ossia
{
	[System.AttributeUsage(System.AttributeTargets.All)]
	public class Expose : System.Attribute
	{
		//! The name of the parameter; one that starts with / is its full
		//! address, wherever its object is in the scene
		public string ExposedName;

		//! Bounds published in RANGE; NaN, the default, leaves that side open.
		//! For a vector, each component has the same bound.
		public float Min = float.NaN;
		public float Max = float.NaN;
		//! An ossia unit, e.g. "angle.degree", "gain.db", "position.cart3D";
		//! null, the default: the unit of the type (a Color, a Quaternion)
		public string Unit;
		//! GET: clients read it, a value they send is ignored; SET: they
		//! write it only; BI, the default: both
		public ossia_access_mode Access = ossia_access_mode.BI;

		public Expose()
		{
			this.ExposedName = String.Empty;
		}
		public Expose(string name)
		{
			this.ExposedName = name;
		}

		internal bool FullAddress
		{
			get { return !string.IsNullOrEmpty (ExposedName) && ExposedName [0] == '/'; }
		}

		//! The options on a parameter whose member is a t. Unit first: it may
		//! change the type of the bounds.
		internal void Apply(Ossia.Parameter p, Type t)
		{
			if (!string.IsNullOrEmpty (Unit))
				Network.ossia_parameter_set_unit (p.ossia_parameter, Unit);
			if (!float.IsNaN (Min))
				p.SetMin (Bound (Min, t));
			if (!float.IsNaN (Max))
				p.SetMax (Bound (Max, t));
			if (Access != ossia_access_mode.BI)
				p.SetAccessMode (Access);
		}

		// The bound in the type of the member, the same for each component
		static Ossia.Value Bound(float v, Type t)
		{
			if (t == typeof(int))
				return new Ossia.Value ((int)v);
			if (t == typeof(Vector2))
				return new Ossia.Value (new Vector2 (v, v));
			if (t == typeof(Vector3))
				return new Ossia.Value (new Vector3 (v, v, v));
			if (t == typeof(Vector4))
				return new Ossia.Value (new Vector4 (v, v, v, v));
			return new Ossia.Value (v);
		}
	}
}
