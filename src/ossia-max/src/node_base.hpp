#pragma once
#include <ossia-max/src/object_base.hpp>

#include <chrono>

namespace ossia
{
namespace max_binding
{

class node_base : public object_base
{
public:
  static void preset(node_base* x, t_symbol* s, long argc, t_atom* argv);
  static void class_setup(t_class* c);
  static void set(node_base* x, t_symbol* s, int argc, t_atom* argv);
  static void push_default_value(node_base* x);

  /**
   * @brief get_namespace send the namespace through dump outlet
   * @note only relevant for client, device, model and view objects.
   * @param x
   */
  static void get_namespace(node_base* x, t_symbol* s, long argc, t_atom* argv);
  // Up to this many lines, a namespace output is sent at once, as before;
  // beyond, a slice of namespace_slice of Max's main thread at a time, from a
  // qelem, so that Max does not freeze (12.5 s for 355,240 parameters). Both
  // end with namespace_done and the number of lines sent.
  static constexpr std::size_t namespace_at_once = 10000;
  static constexpr std::chrono::milliseconds namespace_slice{10};
  static void output_namespace_slice(node_base* x);
};

} // namespace max
} // namespace ossia
