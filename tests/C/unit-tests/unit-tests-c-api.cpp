// This is an open source non-commercial project. Dear PVS-Studio, please check it.
// PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <ossia/detail/config.hpp>

#include <ossia/network/generic/generic_device.hpp>

#include <ossia-c/ossia-c.h>
#include <ossia-c/ossia/ossia_utils.hpp>
#include <ossia-c/preset/preset.h>
#include <ossia-c/preset/result.h>

#include "include_catch.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <thread>

TEST_CASE("C API: Read JSON", "[read]")
{
  const char* json = R"_(
                     {"scene":
                     {"cubes":
                     [
                     {"scale": {"x":1, "y":1, "z":0.5},
                     "position": {"x":2, "y":0.5, "z":0},
                     "color": {"r":192, "g":255, "b":225, "alpha":255}
                     }
                     ],
                     "name": "Une scène"
                     }
                     }
                     )_";
  ossia_preset_t p;

  REQUIRE(ossia_presets_read_json(json, &p) == OSSIA_PRESETS_OK);

  int size;
  REQUIRE(ossia_presets_size(p, &size) == OSSIA_PRESETS_OK);
  REQUIRE(size == 11);

  ossia_presets_free(p);
}

TEST_CASE("C API: Apply preset", "[apply]")
{

  const char* json = R"_(
                     {"scene":
                     {"cubes":
                     [
                     {"scale": {"x":1, "y":1, "z":0.5},
                     "position": {"x":2, "y":0.5, "z":0},
                     "color": {"r":192, "g":255, "b":225, "alpha":255}
                     }
                     ],
                     "name": "Une scène"
                     }
                     }
                     )_";
  ossia_preset_t p;
  ossia_preset_result code;

  code = ossia_presets_read_json(json, &p);

  ossia_device dev_c{std::make_unique<ossia::net::generic_device>("scene")};

  code = ossia_devices_apply_preset(&dev_c, p, false);
  REQUIRE(code == OSSIA_PRESETS_OK);

  code = ossia_presets_free(p);
  REQUIRE(code == OSSIA_PRESETS_OK);
}

TEST_CASE("C API: create pattern", "[pattern]")
{
  auto proto = ossia_protocol_multiplex_create();
  auto dev = ossia_device_create(proto, "foo");
  ossia_node_t* n{};
  size_t sz;
  ossia_node_create_pattern(
      ossia_device_get_root_node(dev), "/{foo,bar}/baz[1-5]", &n, &sz);
  ossia_node_t* n2{};
  size_t sz2;
  ossia_node_find_pattern(
      ossia_device_get_root_node(dev), "/{foo,bar}/baz[1-5]", &n2, &sz2);
  REQUIRE(n != nullptr);
  REQUIRE(n2 != nullptr);
  REQUIRE(sz == 10);
  REQUIRE(sz == sz2);
  ossia_node_array_free(n);
  ossia_node_array_free(n2);
  ossia_device_free(dev);
  ossia_protocol_free(proto);
}

// A string the API returns is freed by ossia_string_free, one of the preset
// API by ossia_free_string: each must free it as it was allocated. A mismatch
// shows under AddressSanitizer with alloc_dealloc_mismatch=1.
TEST_CASE("C API: a string the API returns is freed as it was allocated", "[strings]")
{
  ossia_value_t v = ossia_value_create_string("a string");
  const char* s = ossia_value_to_string(v);
  REQUIRE(s);
  REQUIRE(std::string(s) == "a string");
  ossia_string_free(const_cast<char*>(s));
  ossia_value_free(v);

  ossia_preset_t p;
  REQUIRE(ossia_presets_read_json(R"_({"a": {"b": 1}})_", &p) == OSSIA_PRESETS_OK);
  const char* text{};
  REQUIRE(ossia_presets_to_string(p, &text) == OSSIA_PRESETS_OK);
  REQUIRE(text);
  REQUIRE(ossia_free_string(text) == OSSIA_PRESETS_OK);
  REQUIRE(ossia_presets_free(p) == OSSIA_PRESETS_OK);
}

// malloc made to fail: on macOS, a malloc defined in the test binary, which
// the library linked into it calls, and which serves through the default zone
// otherwise; not under the sanitizers, which take malloc for themselves
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define OSSIA_TEST_NO_MALLOC_HOOK 1
#endif
#endif
#if defined(__APPLE__) && !defined(OSSIA_TEST_NO_MALLOC_HOOK)
#include <malloc/malloc.h>

#include <atomic>

namespace
{
//! The size for which malloc returns null, none if 0
std::atomic<std::size_t> failing_malloc_size{0};
}

extern "C" void* malloc(std::size_t size)
{
  if(size != 0 && size == failing_malloc_size.load(std::memory_order_relaxed))
    return nullptr;
  return malloc_zone_malloc(malloc_default_zone(), size);
}

// A string the API returns is copied into a buffer from malloc: when malloc
// fails, the API returns null rather than writing through it
TEST_CASE("C API: a string the API cannot allocate is null", "[strings]")
{
  const std::string text(1234567, 'a');
  ossia_value_t v = ossia_value_create_string(text.c_str());

  failing_malloc_size = text.size() + 1;
  // through a volatile pointer: the compiler may drop a malloc whose result
  // is only compared, and take it for non-null
  void* (*volatile allocate)(std::size_t) = &malloc;
  void* probe = allocate(text.size() + 1);
  const char* s = probe ? nullptr : ossia_value_to_string(v);
  failing_malloc_size = 0;
  free(probe);

  ossia_value_free(v);
  REQUIRE(probe == nullptr);
  REQUIRE(s == nullptr);
}
#endif

TEST_CASE("C API: a device is freed while its network threads apply values", "[network]")
{
  // The server applies what the mirror writes on its own threads, the mirror
  // what the server sends on its: each is stopped before its nodes go
  // (a data race, then a use after free, under the sanitizers before)
  for(int run = 0; run < 5; run++)
  {
    auto server = ossia_device_create(
        ossia_protocol_oscquery_server_create(1745, 5745), "c_free_server");
    REQUIRE(server);
    auto level = ossia_node_create_parameter(
        ossia_node_create(ossia_device_get_root_node(server), "/level"), FLOAT_T);

    auto mirror = ossia_device_create(
        ossia_protocol_oscquery_mirror_create("ws://127.0.0.1:5745"), "c_free_mirror");
    REQUIRE(mirror);
    ossia_device_update_namespace(mirror);
    auto node = ossia_node_find(ossia_device_get_root_node(mirror), "/level");
    REQUIRE(node);
    auto remote = ossia_node_get_parameter(node);
    REQUIRE(remote);

    // The server writes too, so that the mirror applies values, while the
    // mirror is freed first; the mirror alone, while the server is
    const bool mirror_first = run % 2 == 0;
    std::atomic_bool done{false};
    std::thread writer{[&] {
      for(int i = 0; !done; i++)
      {
        ossia_parameter_push_f(mirror_first ? level : remote, float(i));
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
    }};
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if(mirror_first)
    {
      ossia_device_free(mirror);
      done = true;
      writer.join();
      ossia_device_free(server);
    }
    else
    {
      ossia_device_free(server);
      done = true;
      writer.join();
      ossia_device_free(mirror);
    }
  }
}

namespace
{
// What a binding of the C API does, as a Parameter of Unity: when its
// parameter goes, it finds the device by the node of the parameter, unhooks
// its callback, and frees what the context points to
struct deleting_hook
{
  ossia_parameter_t parameter{};
  ossia_parameter_callback_idx_t index{};
  bool freed{};
  int device_not_found{};
  int called_after_free{};
};

void on_parameter_deleting(void* ctx, ossia_parameter_t gone)
{
  auto& hook = *static_cast<deleting_hook*>(ctx);
  if(hook.freed)
  {
    hook.called_after_free++;
    return;
  }
  if(gone != hook.parameter)
    return;
  if(auto dev = ossia_node_get_device(ossia_parameter_get_node(gone)))
    ossia_device_remove_parameter_deleting_callback(dev, hook.index);
  else
    hook.device_not_found++;
  hook.freed = true;
}
}

TEST_CASE(
    "C API: a device freed lets each parameter unhook its deleting callback",
    "[deleting-callback]")
{
  // While the device is freed its parameters go one after the other: the
  // device is still found by their nodes, so that each callback is unhooked
  // and none is called on a context already freed
  auto proto = ossia_protocol_multiplex_create();
  auto dev = ossia_device_create(proto, "c_deleting_callback");
  REQUIRE(dev);
  deleting_hook hooks[3];
  const char* names[3] = {"/a", "/b", "/c"};
  for(int i = 0; i < 3; i++)
  {
    hooks[i].parameter = ossia_node_create_parameter(
        ossia_node_create(ossia_device_get_root_node(dev), names[i]), FLOAT_T);
    REQUIRE(hooks[i].parameter);
    hooks[i].index = ossia_device_add_parameter_deleting_callback(
        dev, on_parameter_deleting, &hooks[i]);
    REQUIRE(hooks[i].index);
  }

  ossia_device_free(dev);
  ossia_protocol_free(proto);

  int freed = 0, not_found = 0, after_free = 0;
  for(auto& hook : hooks)
  {
    freed += hook.freed;
    not_found += hook.device_not_found;
    after_free += hook.called_after_free;
  }
  std::cout << "deleting-callback: " << freed << " of 3 called for their parameter, device not found "
            << not_found << ", called after free " << after_free << std::endl;
  CHECK(freed == 3);
  CHECK(not_found == 0);
  CHECK(after_free == 0);
}

TEST_CASE(
    "C API: the reset of the library lets each parameter unhook its deleting callback",
    "[.][reset-static]")
{
  // ossia_device_reset_static frees every device of the table, as Unity does
  // when Play stops with a device left to Controller.Let (CustomDevice). Each
  // parameter that goes calls back its binding, which finds the device with
  // ossia_node_get_device, which takes the lock of the table. The reset runs
  // on a thread of its own: if it has not returned after 10 s, the test fails
  // instead of freezing, and that thread stays blocked until the process
  // ends. Hidden ([.]): the reset also frees the devices the other cases
  // leave; ctest runs it apart (ossia_target_api_c_reset_static).
  struct reset_state
  {
    deleting_hook hooks[3];
    std::promise<void> returned;
  };
  auto state = std::make_shared<reset_state>();
  auto proto = ossia_protocol_multiplex_create();
  auto dev = ossia_device_create(proto, "c_reset_static");
  REQUIRE(dev);
  const char* names[3] = {"/a", "/b", "/c"};
  for(int i = 0; i < 3; i++)
  {
    auto& hook = state->hooks[i];
    hook.parameter = ossia_node_create_parameter(
        ossia_node_create(ossia_device_get_root_node(dev), names[i]), FLOAT_T);
    REQUIRE(hook.parameter);
    hook.index = ossia_device_add_parameter_deleting_callback(
        dev, on_parameter_deleting, &hook);
    REQUIRE(hook.index);
  }

  auto returned = state->returned.get_future();
  std::thread{[state] {
    ossia_device_reset_static();
    state->returned.set_value();
  }}.detach();
  const bool in_time
      = returned.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
  if(!in_time)
    std::cout << "reset-static: ossia_device_reset_static has not returned after 10 s"
              << std::endl;
  REQUIRE(in_time);
  ossia_protocol_free(proto);

  int freed = 0, not_found = 0, after_free = 0;
  for(auto& hook : state->hooks)
  {
    freed += hook.freed;
    not_found += hook.device_not_found;
    after_free += hook.called_after_free;
  }
  std::cout << "reset-static: " << freed << " of 3 called for their parameter, device not found "
            << not_found << ", called after free " << after_free << std::endl;
  CHECK(freed == 3);
  CHECK(not_found == 0);
  CHECK(after_free == 0);
}
