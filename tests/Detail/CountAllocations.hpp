// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// Counts the allocations made through operator new by the threads that ask
// for it. Include it in one source file of a test program only: it replaces
// the global operator new and operator delete of that program.
//
// Under a sanitizer, which has its own operator new, nothing is replaced and
// count_allocations::available is false.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <new>

#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
#define DETAIL_TEST_NO_ALLOCATION_COUNT 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
#define DETAIL_TEST_NO_ALLOCATION_COUNT 1
#endif
#endif

namespace count_allocations
{
#if defined(DETAIL_TEST_NO_ALLOCATION_COUNT)
inline constexpr bool available = false;
#else
inline constexpr bool available = true;
#endif

inline thread_local bool counting = false;
inline std::atomic<long> count{0};

// Counts the allocations of this thread while it lives
struct scope
{
  scope() noexcept { counting = true; }
  ~scope() { counting = false; }
  scope(const scope&) = delete;
  scope& operator=(const scope&) = delete;
};
}

#if !defined(DETAIL_TEST_NO_ALLOCATION_COUNT)
namespace count_allocations::detail
{
inline void* allocate(std::size_t n)
{
  if(counting)
    count.fetch_add(1, std::memory_order_relaxed);
  if(void* p = std::malloc(n > 0 ? n : 1))
    return p;
  throw std::bad_alloc{};
}

inline void* allocate(std::size_t n, std::align_val_t al)
{
  if(counting)
    count.fetch_add(1, std::memory_order_relaxed);
  auto alignment = std::size_t(al);
  if(alignment < sizeof(void*))
    alignment = sizeof(void*);
#if defined(_WIN32)
  if(void* p = _aligned_malloc(n > 0 ? n : 1, alignment))
    return p;
#else
  void* p = nullptr;
  if(posix_memalign(&p, alignment, n > 0 ? n : 1) == 0)
    return p;
#endif
  throw std::bad_alloc{};
}

inline void release(void* p) noexcept
{
  std::free(p);
}

inline void release(void* p, std::align_val_t) noexcept
{
#if defined(_WIN32)
  _aligned_free(p);
#else
  std::free(p);
#endif
}
}

void* operator new(std::size_t n)
{
  return count_allocations::detail::allocate(n);
}
void* operator new[](std::size_t n)
{
  return count_allocations::detail::allocate(n);
}
void* operator new(std::size_t n, std::align_val_t al)
{
  return count_allocations::detail::allocate(n, al);
}
void* operator new[](std::size_t n, std::align_val_t al)
{
  return count_allocations::detail::allocate(n, al);
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept
{
  try
  {
    return count_allocations::detail::allocate(n);
  }
  catch(...)
  {
    return nullptr;
  }
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept
{
  try
  {
    return count_allocations::detail::allocate(n);
  }
  catch(...)
  {
    return nullptr;
  }
}
void* operator new(std::size_t n, std::align_val_t al, const std::nothrow_t&) noexcept
{
  try
  {
    return count_allocations::detail::allocate(n, al);
  }
  catch(...)
  {
    return nullptr;
  }
}
void* operator new[](std::size_t n, std::align_val_t al, const std::nothrow_t&) noexcept
{
  try
  {
    return count_allocations::detail::allocate(n, al);
  }
  catch(...)
  {
    return nullptr;
  }
}

void operator delete(void* p) noexcept
{
  count_allocations::detail::release(p);
}
void operator delete[](void* p) noexcept
{
  count_allocations::detail::release(p);
}
void operator delete(void* p, std::size_t) noexcept
{
  count_allocations::detail::release(p);
}
void operator delete[](void* p, std::size_t) noexcept
{
  count_allocations::detail::release(p);
}
void operator delete(void* p, const std::nothrow_t&) noexcept
{
  count_allocations::detail::release(p);
}
void operator delete[](void* p, const std::nothrow_t&) noexcept
{
  count_allocations::detail::release(p);
}
void operator delete(void* p, std::align_val_t al) noexcept
{
  count_allocations::detail::release(p, al);
}
void operator delete[](void* p, std::align_val_t al) noexcept
{
  count_allocations::detail::release(p, al);
}
void operator delete(void* p, std::size_t, std::align_val_t al) noexcept
{
  count_allocations::detail::release(p, al);
}
void operator delete[](void* p, std::size_t, std::align_val_t al) noexcept
{
  count_allocations::detail::release(p, al);
}
void operator delete(void* p, std::align_val_t al, const std::nothrow_t&) noexcept
{
  count_allocations::detail::release(p, al);
}
void operator delete[](void* p, std::align_val_t al, const std::nothrow_t&) noexcept
{
  count_allocations::detail::release(p, al);
}
#endif
