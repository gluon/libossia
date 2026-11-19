#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/oscquery/detail/value_to_json.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/preset/preset.hpp>

#include <ossia-max/src/node_base.hpp>
#include <ossia-max/src/utils.hpp>

#include <boost/algorithm/string/case_conv.hpp>

#include <rapidjson/allocators.h>
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>

namespace ossia
{
namespace max_binding
{

void node_base::preset(node_base* x, t_symbol*, long argc, t_atom* argv)
{
  ossia::net::node_base* node{};
  switch(x->m_otype)
  {
    case object_class::client:
    case object_class::device:
      if(x->m_device)
        node = &x->m_device->get_root_node();
      break;
    case object_class::model:
    case object_class::view:
      // TODO oups how to get that ?
      assert(!x->m_matchers.empty());
      node = x->m_matchers[0]->get_node();
      break;
    default:
      node = nullptr;
  }

  t_atom status[3];
  status[0] = argv[0];

  if(argc < 2 || argv[0].a_type != A_SYM || argv[1].a_type != A_SYM)
  {
    object_error(
        (t_object*)x,
        "Wrong argument number to 'preset' message"
        "needs 2 symbol arguments: <load|save> <filename>");
    return;
  }

  if(node)
  {
    if(argv[0].a_w.w_sym == gensym("save"))
    {
      argc--;
      argv++;

      A_SETLONG(status + 1, 0);
      status[2] = argv[0];

      std::string filename = argv[0].a_w.w_sym->s_name;

      bool make_kiss = filename.size() >= 4
                       && filename.compare(filename.size() - 4, 4, ".txt") == 0;

      ossia::presets::preset_save_options opt{};
      opt.save_bi = x->m_savebi > 0;
      opt.save_get = x->m_saveget > 0;
      opt.save_set = x->m_saveset > 0;
      try
      {
        if(make_kiss)
        {
          auto preset = ossia::presets::make_preset(*node, opt);
          auto kiss = ossia::presets::to_string(preset);
          ossia::presets::write_file(kiss, filename);
        }
        else
        {

          auto json = ossia::presets::make_json_preset(*node, opt);
          ossia::presets::write_file(json, filename);
        }
        A_SETLONG(status + 1, 1);
      }
      catch(std::ifstream::failure e)
      {
        object_error(
            (t_object*)x, "Can't open file %s, error: %s", argv[0].a_w.w_sym->s_name,
            e.what());
      }

      outlet_anything(x->m_dumpout, gensym("preset"), 3, status);
    }
    else if(argv[0].a_w.w_sym == gensym("load"))
    {
      argc--;
      argv++;

      A_SETFLOAT(status + 1, 0);
      status[2] = argv[0];
      try
      {

        auto json = ossia::presets::read_file(argv[0].a_w.w_sym->s_name);
        ossia::presets::preset preset;

        if(!ossia::presets::apply_json(json, *node))
        {
          ossia::presets::apply_preset(json, *node);
        }

        A_SETFLOAT(status + 1, 1);
      }
      catch(std::ifstream::failure e)
      {
        object_error(
            (t_object*)x, "Can't open file %s, error: %s", argv[0].a_w.w_sym->s_name,
            e.what());
      }
      catch(const std::exception& e)
      {
        object_error(
            (t_object*)x, "Can't apply preset to current device:  %s", e.what());
      }
      catch(...)
      {
        object_error((t_object*)x, "Can't apply preset to current device...");
      }

      outlet_anything(x->m_dumpout, gensym("preset"), 3, status);
    }
    else
      object_error(
          (t_object*)x, "unknown preset command '%s'", argv[0].a_w.w_sym->s_name);
  }
  else
  {
    object_error((t_object*)x, "No node to save or to load into.");
  }
}

void node_base::get_namespace(node_base* x, t_symbol* s, long argc, t_atom* argv)
{
  bool only_parameter = argc == 0;
  std::vector<namespace_output::line> lines;

  if(x->m_matchers.empty())
  {
    namespace_output::line l;
    l.size = 0;
    lines.push_back(std::move(l));
  }

  for(const auto& m : x->m_matchers)
  {
    auto n = m->get_node();
    std::vector<ossia::net::node_base*> children = ossia::net::list_all_children(n);

    if(only_parameter)
    {
      ossia::remove_erase_if(
          children, [](const auto& n) { return n->get_parameter() == nullptr; });
    }

    {
      namespace_output::line l;
      l.size = long(children.size());
      lines.push_back(std::move(l));
    }

    // Those nothing follows are read again for next time: many at once, their
    // tree is read once instead of a value read each
    {
      std::vector<ossia::net::parameter_base*> params;
      params.reserve(children.size());
      for(auto* child : children)
        if(auto p = child->get_parameter())
          params.push_back(p);
      ossia::oscquery::refresh_followed_values(params);
    }

    int pos = ossia::net::osc_parameter_string(*n).length();
    if(pos > 1)
      pos++; // root node always have '/' osc_address,
             // while subnode doesn't ends with '/' (e.g. '/foo')
    // What the tree holds now: a later change of the tree does not reach the
    // lines still to send
    lines.reserve(lines.size() + children.size());
    for(ossia::net::node_base* child : children)
    {
      namespace_output::line l;
      l.name = ossia::net::osc_parameter_string(*child).substr(pos);
      if(auto param = child->get_parameter())
      {
        l.value = param->value();
        l.has_value = true;
      }
      lines.push_back(std::move(l));
    }
  }

  // A namespace asked while another is being sent replaces it
  if(x->m_namespace_qelem)
    qelem_unset(x->m_namespace_qelem);
  x->m_namespace_pending = std::make_unique<namespace_output>();
  x->m_namespace_pending->lines = std::move(lines);
  if(x->m_namespace_pending->lines.size() <= namespace_at_once)
  {
    output_namespace_slice(x);
    return;
  }
  if(!x->m_namespace_qelem)
    x->m_namespace_qelem = qelem_new(x, (method)node_base::output_namespace_slice);
  output_namespace_slice(x);
}

void node_base::output_namespace_slice(node_base* x)
{
  const static t_symbol* prependsym = gensym("namespace");
  auto* out = x->m_namespace_pending.get();
  if(!out)
    return;
  const bool at_once = out->lines.size() <= namespace_at_once;
  const auto end = std::chrono::steady_clock::now() + namespace_slice;
  std::vector<t_atom> va;
  while(out->next < out->lines.size())
  {
    auto& l = out->lines[out->next++];
    if(l.size >= 0)
    {
      t_atom a;
      A_SETLONG(&a, l.size);
      outlet_anything(x->m_dumpout, gensym("namespace_size"), 1, &a);
      if(x->m_namespace_pending.get() != out)
        return;
      continue;
    }
    va.clear();
    value2atom vm{va};
    ossia::value name{std::move(l.name)};
    name.apply(vm);
    if(l.has_value)
      l.value.apply(vm);
    outlet_anything(x->m_dumpout, prependsym, va.size(), va.data());
    // The patch may have asked for another namespace, or freed the output
    if(x->m_namespace_pending.get() != out)
      return;
    if(!at_once && (out->next & 63) == 0 && std::chrono::steady_clock::now() >= end)
    {
      qelem_set(x->m_namespace_qelem);
      return;
    }
  }
  long sent = 0;
  for(const auto& l : out->lines)
    if(l.size < 0)
      sent++;
  t_atom a;
  A_SETLONG(&a, sent);
  x->m_namespace_pending.reset();
  outlet_anything(x->m_dumpout, gensym("namespace_done"), 1, &a);
}

void node_base::push_default_value(node_base* x)
{
  std::vector<ossia::net::node_base*> list;
  for(const auto& m : x->m_matchers)
  {
    auto n = m->get_node();
    list = ossia::net::list_all_children(n);

    for(ossia::net::node_base* child : list)
    {
      if(auto param = child->get_parameter())
      {
        auto val = ossia::net::get_default_value(*child);
        if(val)
        {
          x->push_parameter_value(param, *val);
        }
      }
    }
  }
}

void node_base::class_setup(t_class* c)
{
  object_base::class_setup(c);
  class_addmethod(c, (method)node_base::set, "set", A_GIMME, 0);
  class_addmethod(c, (method)node_base::get_namespace, "namespace", A_GIMME, 0);
  class_addmethod(c, (method)node_base::preset, "preset", A_GIMME, 0);
  class_addmethod(c, (method)node_base::push_default_value, "reset", A_NOTHING, 0);
}

void node_base::set(node_base* x, t_symbol*, int argc, t_atom* argv)
{
  if(argc > 0 && argv[0].a_type == A_SYM)
  {
    std::string addr = argv[0].a_w.w_sym->s_name;
    argv++;
    argc--;
    auto v = atom2value(nullptr, argc, argv);
    for(const auto& m : x->m_matchers)
    {
      auto nodes = ossia::net::find_nodes(*m->get_node(), addr);
      for(auto& node : nodes)
      {
        if(auto param = node->get_parameter())
        {
          x->push_parameter_value(param, v);
        }
      }
    }
  }
}

} // namespace max
} // namespace ossia
