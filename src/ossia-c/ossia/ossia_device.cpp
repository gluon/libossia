// This is an open source non-commercial project. Dear PVS-Studio, please check it.
// PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ossia_utils.hpp"

#include <ossia/detail/config.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/network/base/bundle.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>
#include <ossia/network/oscquery/oscquery_mirror.hpp>
#include <ossia/network/oscquery/oscquery_server.hpp>
#include <ossia/protocols/oscquery/oscquery_server_asio.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

global_devices& static_devices()
{
  static global_devices devs;
  return devs;
}

namespace
{
// The entry of a device in the table, looked for by the value of its
// pointer, under the lock of the table: the device itself is not read, so
// that a pointer whose device is already freed is only compared
auto find_by_value(global_devices& devs, ossia_device_t device)
{
  return std::find_if(devs.devices.begin(), devs.devices.end(), [device](const auto& entry) {
    return entry.second == device;
  });
}

// A mirror applies the answers of its value reads on its HTTP thread, the
// server of the C API the messages of its clients on its own threads: stopped
// (their threads joined) before the nodes go. A server under a multiplex
// (ossia_protocol_*_asio_create) is stopped too, but applies its messages on
// the thread that polls its network context: see ossia_device_free in
// ossia-c.h.
void stop_and_clear(ossia_device& device)
{
  if(!device.device)
    return;
  auto& proto = device.device->get_protocol();
  if(auto mirror = dynamic_cast<ossia::oscquery::oscquery_mirror_protocol*>(&proto))
    mirror->stop();
  else if(dynamic_cast<ossia::oscquery::oscquery_server_protocol*>(&proto)
          || dynamic_cast<ossia::net::multiplex_protocol*>(&proto))
    proto.stop();

  device.device->get_root_node().clear_children();
}

// Frees a device the caller took out of the table, under its lock, into the
// devices leaving. Its nodes go out of the lock: a binding (a Parameter of
// Unity) unhooks its deleting callback from the device it finds by the node of
// its parameter, with ossia_node_get_device, which takes the lock and finds it
// among the devices leaving
void free_leaving(global_devices& devs, ossia_device_t device)
{
  stop_and_clear(*device);
  {
    std::lock_guard lock{devs.mutex};
    auto it = std::find(devs.leaving.begin(), devs.leaving.end(), device);
    if(it != devs.leaving.end())
      devs.leaving.erase(it);
  }
  delete device;
}
}

extern "C" {
ossia_device_t ossia_device_create(ossia_protocol_t protocol, const char* name)
{
  return safe_function(__func__, [=]() -> ossia_device_t {
    std::string str_name(name);

    // Look in our cache
    auto& devs = static_devices();
    {
      std::lock_guard lock{devs.mutex};
      auto it = devs.devices.find(str_name);
      if(it != devs.devices.end())
      {
        // Found the device in the cache
        if(!it->second)
        {
          ossia_log_error("ossia_device_create: it->second is null");
          return nullptr;
        }
        return it->second;
      }
    }
    if(!protocol)
    {
      ossia_log_error("ossia_device_create: protocol is null");
      return nullptr;
    }
    // Create a device and add it to the cache. Made outside the lock: a
    // client connects to its server here, which may take seconds.
    auto dev = new ossia_device{std::make_unique<ossia::net::generic_device>(
        std::unique_ptr<ossia::net::protocol_base>(protocol->protocol), str_name)};

    ossia_device_t existing{};
    {
      std::lock_guard lock{devs.mutex};
      auto [it, inserted] = devs.devices.insert(std::make_pair(str_name, dev));
      if(inserted)
        return dev;
      existing = it->second;
    }

    // Another thread created a device of the same name while this one was
    // built: both missed the look-up above. The device of the table is
    // returned, as to a call that comes after it, and this one is freed: its
    // caller had a device out of the table, that ossia_node_get_device,
    // ossia_device_free and the reset did not find
    stop_and_clear(*dev);
    delete dev;
    return existing;
  });
}

const char* ossia_device_get_name(ossia_device_t node)
{
  return safe_function(__func__, [=]() -> const char* {
    if(!node)
    {
      ossia_log_error("ossia_device_get_name: node is null");
      return nullptr;
    }
    if(!node->device)
    {
      ossia_log_error("ossia_device_get_name: node->device");
      return nullptr;
    }

    return strdup(node->device->get_name().c_str());
  });
}

void ossia_device_free(ossia_device_t device)
{
  return safe_function(__func__, [=] {
    if(!device)
      return;
    auto& devs = static_devices();
    {
      // Looked for by the value of the pointer before anything of the device
      // is read: a device already freed, or being freed by another thread or
      // by the reset, is not in the table, and is left alone. Two calls of
      // ossia_device_create that crossed give the same device to both
      // callers, and each may free it.
      std::lock_guard lock{devs.mutex};
      auto it = find_by_value(devs, device);
      if(it == devs.devices.end())
        return;
      // Out of the table before its nodes go: a device created under its
      // name meanwhile is a new one
      devs.devices.erase(it);
      devs.leaving.push_back(device);
    }
    free_leaving(devs, device);
  });
}

void ossia_device_reset_static()
{
  return safe_function(__func__, [=] {
    // Each device is freed as ossia_device_free frees it, out of the lock of
    // the table: while its parameters go, a binding finds it by their nodes
    // with ossia_node_get_device, which takes that lock (a Parameter of Unity
    // when Play stops with a device left to Controller.Let). Deleted under
    // the lock, the first of them blocked for good on the thread that holds
    // it. All leave the table at once: an ossia_device_free of one of them
    // from another thread meanwhile finds it no more, and leaves it alone.
    auto& devs = static_devices();
    std::vector<ossia_device_t> all;
    {
      std::lock_guard lock{devs.mutex};
      all.reserve(devs.devices.size());
      for(auto& dev : devs.devices)
        all.push_back(dev.second);
      devs.devices.clear();
      devs.leaving.insert(devs.leaving.end(), all.begin(), all.end());
    }
    for(auto dev : all)
      free_leaving(devs, dev);
  });
}

int ossia_device_update_namespace(ossia_device_t device)
{
  return safe_function(__func__, [=] {
    if(device)
    {
      assert(device->device);
      return device->device->get_protocol().update(device->device->get_root_node());
    }
    else
    {
      return false;
    }
  });
}

int ossia_device_update_namespace_for(ossia_device_t device, int timeout_ms)
{
  return safe_function(__func__, [=]() -> int {
    if(!device || !device->device)
      return 0;
    auto& root = device->device->get_root_node();
    auto* mirror
        = dynamic_cast<ossia::oscquery::oscquery_mirror_protocol*>(&device->device->get_protocol());
    if(!mirror)
      return device->device->get_protocol().update(root) ? 1 : 0;
    // A call that follows one that returned -1 waits for the same reading
    if(!device->update)
      device->update = mirror->update_async(root);
    if(device->update->wait_for(std::chrono::milliseconds(std::max(timeout_ms, 0)))
       != std::future_status::ready)
      return -1;
    auto fut = std::move(*device->update);
    device->update.reset();
    try
    {
      fut.get();
      return 1;
    }
    catch(...)
    {
      // The namespace could not be read
      return 0;
    }
  });
}

int ossia_device_tree_silence(ossia_device_t device)
{
  return safe_function(__func__, [=]() -> int {
    if(!device || !device->device)
    {
      ossia_log_error("ossia_device_tree_silence: device is null");
      return -1;
    }
    auto* mirror
        = dynamic_cast<ossia::oscquery::oscquery_mirror_protocol*>(&device->device->get_protocol());
    if(!mirror)
      return -1;
    return int(std::min<std::int64_t>(
        mirror->tree_silence().count(), std::numeric_limits<int>::max()));
  });
}

int ossia_device_set_max_tree_bytes(ossia_device_t device, size_t bytes)
{
  return safe_function(__func__, [=]() -> int {
    if(!device || !device->device)
    {
      ossia_log_error("ossia_device_set_max_tree_bytes: device is null");
      return 0;
    }
    using mirror_t = ossia::oscquery::oscquery_mirror_protocol;
    auto* mirror = dynamic_cast<mirror_t*>(&device->device->get_protocol());
    if(!mirror)
      return 0;
    mirror->set_max_tree_bytes(bytes ? bytes : mirror_t::default_max_tree_bytes);
    return 1;
  });
}

int ossia_device_connected(ossia_device_t device)
{
  return safe_function(__func__, [=]() -> int {
    if(!device || !device->device)
    {
      ossia_log_error("ossia_device_connected: device is null");
      return 0;
    }
    return device->device->get_protocol().connected() ? 1 : 0;
  });
}

void ossia_device_run_commands(ossia_device_t device)
{
  return safe_function(__func__, [=] {
    if(!device || !device->device)
    {
      ossia_log_error("ossia_device_run_commands: device is null");
      return;
    }
    if(auto* mirror = dynamic_cast<ossia::oscquery::oscquery_mirror_protocol*>(
           &device->device->get_protocol()))
      mirror->run_commands();
  });
}

void ossia_device_set_echo(ossia_device_t device, int echo)
{
  return safe_function(__func__, [=] {
    if(!device || !device->device)
    {
      ossia_log_error("ossia_device_set_echo: device is null");
      return;
    }
    device->device->set_echo(echo != 0);
  });
}

void ossia_device_push_bundle(
    ossia_device_t device, const ossia_parameter_t* parameters,
    const ossia_value_t* values, int n)
{
  return safe_function(__func__, [=] {
    if(!device || !device->device)
    {
      ossia_log_error("ossia_device_push_bundle: device is null");
      return;
    }
    if(n <= 0)
      return;
    if(!parameters || !values)
    {
      ossia_log_error("ossia_device_push_bundle: parameters or values is null");
      return;
    }

    auto& dev = *device->device;
    std::vector<ossia::bundle_element> elements;
    elements.reserve(n);
    for(int i = 0; i < n; i++)
    {
      auto* param = convert_parameter(parameters[i]);
      if(!param || !values[i] || &param->get_node().get_device() != &dev)
        continue;
      // The local callbacks run here, as with a push
      auto v = param->set_value(values[i]->value);
      if(v.valid())
        elements.push_back({param, std::move(v)});
    }
    if(elements.empty())
      return;

    std::span<ossia::bundle_element> all{elements};
    auto& protocol = dev.get_protocol();
    if(dynamic_cast<ossia::oscquery::oscquery_mirror_protocol*>(&protocol))
    {
      // Split under 1400 bytes over UDP
      protocol.push_bundle(all);
    }
    else if(auto* multiplex = dynamic_cast<ossia::net::multiplex_protocol*>(&protocol))
    {
      multiplex->for_each_protocol([&](ossia::net::protocol_base& p) {
        if(dynamic_cast<ossia::oscquery_asio::oscquery_server_protocol_base*>(&p))
          p.push_bundle(all);
        else
          for(auto& e : elements)
            p.push(*e.parameter, e.values);
      });
    }
    else if(dynamic_cast<ossia::oscquery_asio::oscquery_server_protocol_base*>(&protocol))
    {
      protocol.push_bundle(all);
    }
    else
    {
      // protocol_base::push_bundle would set the values again
      for(auto& e : elements)
        protocol.push(*e.parameter, e.values);
    }
  });
}

ossia_node_t ossia_device_get_root_node(ossia_device_t device)
{
  return safe_function(__func__, [=]() -> ossia_node_t {
    if(!device)
      return {};

    assert(device->device);
    return convert(&device->device->get_root_node());
  });
}

ossia_node_callback_idx_t ossia_device_add_node_created_callback(
    ossia_device_t device, ossia_node_callback_t callback, void* ctx)
{
  return safe_function(__func__, [=]() -> ossia_node_callback_idx_t {
    if(!device)
    {
      ossia_log_error("ossia_device_add_node_created_callback: device is null");
      return nullptr;
    }
    if(!callback)
    {
      ossia_log_error("ossia_device_add_node_created_callback: callback is null");
      return nullptr;
    }

    auto the_cb = new node_cb{callback, ctx};

    convert_device(device)->on_node_created.connect<node_cb>(the_cb);
    return reinterpret_cast<ossia_node_callback_idx_t>(the_cb);
  });
}

void ossia_device_remove_node_created_callback(
    ossia_device_t device, ossia_node_callback_idx_t index)
{
  return safe_function(__func__, [=] {
    auto idx = (node_cb*)index;
    if(!device)
    {
      ossia_log_error("ossia_device_remove_node_created_callback: device is null");
      return;
    }
    if(!idx)
    {
      ossia_log_error("ossia_device_remove_node_created_callback: index is null");
      return;
    }

    convert_device(device)->on_node_created.disconnect<node_cb>(idx);
    delete idx;
  });
}

ossia_node_callback_idx_t ossia_device_add_node_removing_callback(
    ossia_device_t device, ossia_node_callback_t callback, void* ctx)
{
  return safe_function(__func__, [=]() -> ossia_node_callback_idx_t {
    if(!device)
    {
      ossia_log_error("ossia_device_add_node_removing_callback: device is null");
      return nullptr;
    }
    if(!callback)
    {
      ossia_log_error("ossia_device_add_node_removing_callback: callback is null");
      return nullptr;
    }

    auto the_cb = new node_cb{callback, ctx};

    convert_device(device)->on_node_removing.connect<node_cb>(the_cb);
    return reinterpret_cast<ossia_node_callback_idx_t>(the_cb);
  });
}

void ossia_device_remove_node_removing_callback(
    ossia_device_t device, ossia_node_callback_idx_t index)
{
  return safe_function(__func__, [=] {
    auto idx = (node_cb*)index;
    if(!device)
    {
      ossia_log_error("ossia_device_remove_node_created_callback: device is null");
      return;
    }
    if(!idx)
    {
      ossia_log_error("ossia_device_remove_node_created_callback: index is null");
      return;
    }

    convert_device(device)->on_node_removing.disconnect<node_cb>(idx);
    delete idx;
  });
}

ossia_parameter_callback_idx_t ossia_device_add_parameter_deleting_callback(
    ossia_device_t device, ossia_node_callback_t callback, void* ctx)
{
  return safe_function(__func__, [=]() -> ossia_parameter_callback_idx_t {
    if(!device)
    {
      ossia_log_error("ossia_device_add_parameter_deleting_callback: device is null");
      return nullptr;
    }
    if(!callback)
    {
      ossia_log_error("ossia_device_add_parameter_deleting_callback: callback is null");
      return nullptr;
    }

    auto the_cb = new address_cb{callback, ctx};

    convert_device(device)->on_parameter_removing.connect<address_cb>(the_cb);
    return reinterpret_cast<ossia_parameter_callback_idx_t>(the_cb);
  });
}

void ossia_device_remove_parameter_deleting_callback(
    ossia_device_t device, ossia_parameter_callback_idx_t index)
{
  return safe_function(__func__, [=] {
    auto idx = (address_cb*)index;
    if(!device)
    {
      ossia_log_error("ossia_device_remove_parameter_deleting_callback: device is null");
      return;
    }
    if(!idx)
    {
      ossia_log_error("ossia_device_remove_parameter_deleting_callback: index is null");
      return;
    }

    convert_device(device)->on_parameter_removing.disconnect<address_cb>(idx);
    delete idx;
  });
}
}
