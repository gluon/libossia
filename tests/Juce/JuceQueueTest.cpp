// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// The bounded queue of the triggers, on its own: order, capacity, losses
// counted, several producers at once (run under TSan too), and a drain that
// allocates nothing.
#include <ossia_juce/ossia_juce.h>

#include <catch2/catch_all.hpp>

#include <atomic>
#include <cstdlib>
#include <new>
#include <thread>
#include <vector>

#if defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
#define OSSIA_JUCE_TEST_SANITIZED 1
#endif
#endif
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
#define OSSIA_JUCE_TEST_SANITIZED 1
#endif

#if !defined(OSSIA_JUCE_TEST_SANITIZED)
// Counts the allocations a thread makes while it counts: the drain must make
// none. A sanitizer replaces operator new itself: the count is left out there.
namespace
{
thread_local bool counting = false;
thread_local int allocations = 0;
}

void* operator new(std::size_t n)
{
  if(counting)
    allocations++;
  if(void* p = std::malloc(n ? n : 1))
    return p;
  throw std::bad_alloc{};
}
void operator delete(void* p) noexcept
{
  std::free(p);
}
void operator delete(void* p, std::size_t) noexcept
{
  std::free(p);
}
#endif

using ossia::juce::bounded_mpsc_queue;

TEST_CASE("Queue: order, capacity, empty, laps", "[queue]")
{
  bounded_mpsc_queue<int> q{4};
  CHECK(q.capacity() == 4);
  int v = -1;
  CHECK_FALSE(q.try_pop(v));

  for(int i = 0; i < 4; i++)
    CHECK(q.try_push(i));
  CHECK_FALSE(q.try_push(99)); // full: refused
  for(int i = 0; i < 4; i++)
  {
    REQUIRE(q.try_pop(v));
    CHECK(v == i);
  }
  CHECK_FALSE(q.try_pop(v));

  // Many laps around the cells, one in one out, then three in three out
  int next_in = 0, next_out = 0;
  for(int lap = 0; lap < 1000; lap++)
  {
    const int n = lap % 2 ? 3 : 1;
    for(int k = 0; k < n; k++)
      REQUIRE(q.try_push(next_in++));
    for(int k = 0; k < n; k++)
    {
      REQUIRE(q.try_pop(v));
      REQUIRE(v == next_out++);
    }
    REQUIRE_FALSE(q.try_pop(v));
  }

  // At least 2 cells
  CHECK(bounded_mpsc_queue<int>{0}.capacity() == 2);
  CHECK(bounded_mpsc_queue<int>{1}.capacity() == 2);
}

TEST_CASE("Queue: several producers, one consumer", "[queue]")
{
  struct item
  {
    int producer;
    int seq;
  };
  constexpr int producers = 4;
  constexpr int per_producer = 20000;
  bounded_mpsc_queue<item> q{64};
  std::atomic<int> refused{0};
  std::atomic<bool> go{false};

  std::vector<std::thread> threads;
  for(int p = 0; p < producers; p++)
  {
    threads.emplace_back([&, p] {
      while(!go)
        std::this_thread::yield();
      for(int s = 0; s < per_producer; s++)
      {
        while(!q.try_push(item{p, s}))
        {
          refused++;
          std::this_thread::yield();
        }
      }
    });
  }

  int last[producers];
  for(int& l : last)
    l = -1;
  int received = 0;
  bool in_order = true;
  go = true;
  while(received < producers * per_producer)
  {
    item it{};
    if(q.try_pop(it))
    {
      if(it.producer < 0 || it.producer >= producers || it.seq != last[it.producer] + 1)
        in_order = false;
      else
        last[it.producer] = it.seq;
      received++;
    }
    else
    {
      std::this_thread::yield();
    }
  }
  for(auto& t : threads)
    t.join();
  CHECK(in_order);
  CHECK(received == producers * per_producer);
  item extra{};
  CHECK_FALSE(q.try_pop(extra));
  INFO("pushes refused while full, then retried: " << refused.load());
}

TEST_CASE("Trigger: losses counted, payload exact, drained in order", "[queue]")
{
  ossia::juce::trigger<3> t{"strike", 8};
  CHECK(t.capacity() == 8);
  for(int i = 0; i < 10; i++)
  {
    const float v[3] = {float(i), float(i) + 0.5f, 1.f};
    const bool ok = t.push(v, 3);
    CHECK(ok == (i < 8));
  }
  CHECK(t.dropped() == 2);

  std::vector<std::array<float, 3>> got;
  got.reserve(16);
  t.drain([&](const std::array<float, 3>& p) { got.push_back(p); });
  REQUIRE(got.size() == 8);
  for(int i = 0; i < 8; i++)
  {
    CHECK(got[std::size_t(i)][0] == float(i));
    CHECK(got[std::size_t(i)][1] == float(i) + 0.5f);
    CHECK(got[std::size_t(i)][2] == 1.f);
  }
  // Fewer floats than the payload: the others are 0
  const float one = 7.f;
  t.push(&one, 1);
  got.clear();
  t.drain([&](const std::array<float, 3>& p) { got.push_back(p); });
  REQUIRE(got.size() == 1);
  CHECK(got[0] == std::array<float, 3>{7.f, 0.f, 0.f});

  ossia::juce::trigger<0> bang{"bang", 4};
  CHECK(bang.push(nullptr, 0));
  int bangs = 0;
  bang.drain([&](const std::array<float, 0>&) { bangs++; });
  CHECK(bangs == 1);
}

#if !defined(OSSIA_JUCE_TEST_SANITIZED)
TEST_CASE("Trigger: the drain allocates nothing", "[queue]")
{
  ossia::juce::trigger<3> t{"strike", 64};
  for(int i = 0; i < 64; i++)
  {
    const float v[3] = {1.f, 2.f, 3.f};
    t.push(v, 3);
  }
  float sum = 0.f;
  allocations = 0;
  counting = true;
  t.drain([&](const std::array<float, 3>& p) { sum += p[0] + p[1] + p[2]; });
  counting = false;
  CHECK(sum == 64.f * 6.f);
  CHECK(allocations == 0);
}
#endif
