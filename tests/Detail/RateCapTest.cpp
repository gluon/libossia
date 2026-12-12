// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// ossia::rate_cap: each guarantee of the class has its test, tagged [R1] to
// [R16], on a clock the test sets: no sleep, no timing margin. [B1] runs a
// last_value_mailbox and a rate_cap together, on the steady clock.
#include <ossia/detail/last_value_mailbox.hpp>
#include <ossia/detail/rate_cap.hpp>

#include "CountAllocations.hpp"

#include "include_catch.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
using cap = ossia::rate_cap<float>;
using offered = cap::offered;
constexpr std::int64_t ms = 1'000'000;

struct sent
{
  int key{};
  float value{};
  std::int64_t at{};
};

// The values sent, each with the time of the call that sent it
struct recorder
{
  std::vector<sent> out;
  std::int64_t now{};

  auto send()
  {
    return [this](int key, const float& value) { out.push_back({key, value, now}); };
  }
  offered offer(cap& c, int key, float value, std::int64_t t)
  {
    now = t;
    return c.offer(key, value, t, send());
  }
  void due(cap& c, std::int64_t t)
  {
    now = t;
    c.due(t, send());
  }
  void flush(cap& c, std::int64_t t)
  {
    now = t;
    c.flush(t, send());
  }
};
}

TEST_CASE("R1 the first value of a key leaves at once", "[rate_cap][R1]")
{
  cap c(4);
  recorder r;
  CHECK(r.offer(c, 2, 1.f, 0) == offered::sent);
  REQUIRE(r.out.size() == 1);
  CHECK(r.out[0].key == 2);
  CHECK(r.out[0].value == 1.f);
  CHECK(!c.held(2));
}

TEST_CASE("R2 a value every 1 ms leaves once per 10 ms", "[rate_cap][R2]")
{
  cap c(1, 10 * ms);
  recorder r;
  for(int t = 0; t < 1000; ++t)
  {
    r.offer(c, 0, float(t), t * ms);
    r.due(c, t * ms);
  }
  REQUIRE(r.out.size() == 100);
  for(std::size_t i = 1; i < r.out.size(); ++i)
    CHECK(r.out[i].at - r.out[i - 1].at >= 10 * ms);
}

TEST_CASE("R3 of the values held in one interval, the last one leaves, alone", "[rate_cap][R3]")
{
  cap c(1, 10 * ms);
  recorder r;
  CHECK(r.offer(c, 0, 0.f, 0) == offered::sent);
  CHECK(r.offer(c, 0, 1.f, 1 * ms) == offered::held);
  for(int v = 2; v <= 9; ++v)
    CHECK(r.offer(c, 0, float(v), v * ms) == offered::replaced);
  r.due(c, 10 * ms);
  REQUIRE(r.out.size() == 2);
  CHECK(r.out[1].value == 9.f);
  CHECK(r.out[1].at == 10 * ms);
  CHECK(!c.held(0));
}

TEST_CASE("R4 a value after a quiet interval leaves at once, off any grid", "[rate_cap][R4]")
{
  cap c(1, 10 * ms);
  recorder r;
  CHECK(r.offer(c, 0, 1.f, 0) == offered::sent);
  CHECK(r.offer(c, 0, 2.f, 25 * ms) == offered::sent);
  REQUIRE(r.out.size() == 2);
  CHECK(r.out[1].at == 25 * ms);
}

TEST_CASE("R5 the interval is over exactly at its end", "[rate_cap][R5]")
{
  cap c(2, 10 * ms);
  recorder r;
  r.offer(c, 0, 1.f, 0);
  CHECK(r.offer(c, 0, 2.f, 10 * ms) == offered::sent);

  r.offer(c, 1, 1.f, 0);
  CHECK(r.offer(c, 1, 2.f, 3 * ms) == offered::held);
  r.due(c, 10 * ms);
  REQUIRE(r.out.size() == 4);
  CHECK(r.out[3].key == 1);
  CHECK(r.out[3].value == 2.f);
  CHECK(r.out[3].at == 10 * ms);
}

TEST_CASE("R6 each key has its own interval", "[rate_cap][R6]")
{
  cap c(2, 10 * ms);
  recorder r;
  r.offer(c, 1, 1.f, 0);
  r.offer(c, 0, 1.f, 20 * ms);
  CHECK(r.offer(c, 0, 2.f, 21 * ms) == offered::held);
  CHECK(r.offer(c, 1, 2.f, 25 * ms) == offered::sent);
  CHECK(r.out.back().key == 1);
}

TEST_CASE("R7 next_deadline is the earliest end of interval of a held value", "[rate_cap][R7]")
{
  cap c(2);
  c.set_interval(0, 10 * ms);
  c.set_interval(1, 20 * ms);
  recorder r;
  CHECK(c.next_deadline() == std::nullopt);
  r.offer(c, 0, 1.f, 0);
  r.offer(c, 1, 1.f, 2 * ms);
  CHECK(c.next_deadline() == std::nullopt);
  r.offer(c, 0, 2.f, 3 * ms);
  r.offer(c, 1, 2.f, 4 * ms);
  CHECK(c.next_deadline() == std::optional<std::int64_t>{10 * ms});
  r.due(c, 10 * ms);
  CHECK(c.next_deadline() == std::optional<std::int64_t>{22 * ms});
}

TEST_CASE("R8 flush sends every held value once, and starts their intervals", "[rate_cap][R8]")
{
  cap c(3, 10 * ms);
  recorder r;
  for(int k = 0; k < 3; ++k)
  {
    r.offer(c, k, 0.f, 0);
    CHECK(r.offer(c, k, float(k + 1), 1 * ms) == offered::held);
  }
  r.flush(c, 2 * ms);
  REQUIRE(r.out.size() == 6);
  for(int k = 0; k < 3; ++k)
  {
    CHECK(r.out[3 + k].key == k);
    CHECK(r.out[3 + k].value == float(k + 1));
    CHECK(!c.held(k));
  }
  r.due(c, 12 * ms);
  CHECK(r.out.size() == 6);
  CHECK(r.offer(c, 0, 9.f, 5 * ms) == offered::held);
}

TEST_CASE("R9 reset drops the held value and lets the next one leave at once", "[rate_cap][R9]")
{
  cap c(1, 10 * ms);
  recorder r;
  r.offer(c, 0, 1.f, 0);
  r.offer(c, 0, 2.f, 1 * ms);
  c.reset(0);
  CHECK(!c.held(0));
  CHECK(c.next_deadline() == std::nullopt);
  CHECK(r.offer(c, 0, 3.f, 2 * ms) == offered::sent);
  r.due(c, 20 * ms);
  REQUIRE(r.out.size() == 2);
  CHECK(r.out[1].value == 3.f);
}

TEST_CASE("R10 an interval of 0 caps nothing", "[rate_cap][R10]")
{
  cap c(1, 10 * ms);
  c.set_interval(0, 0);
  CHECK(c.interval(0) == 0);
  recorder r;
  for(int i = 0; i < 100; ++i)
  {
    CHECK(r.offer(c, 0, float(i), i * 100'000) == offered::sent);
    CHECK(!c.held(0));
  }
  CHECK(r.out.size() == 100);
}

TEST_CASE("R11 a new interval applies to the value held", "[rate_cap][R11]")
{
  cap c(1, 10 * ms);
  recorder r;
  r.offer(c, 0, 1.f, 0);
  r.offer(c, 0, 2.f, 2 * ms);
  c.set_interval(0, 30 * ms);
  CHECK(c.next_deadline() == std::optional<std::int64_t>{30 * ms});
  r.due(c, 10 * ms);
  r.due(c, 29 * ms);
  CHECK(r.out.size() == 1);
  r.due(c, 30 * ms);
  REQUIRE(r.out.size() == 2);
  CHECK(r.out[1].value == 2.f);
}

TEST_CASE("R12 resize keeps the state of the keys it keeps", "[rate_cap][R12]")
{
  cap c(4, 10 * ms);
  recorder r;
  for(int k = 0; k < 4; ++k)
    r.offer(c, k, 0.f, 0);
  r.offer(c, 0, 1.f, 1 * ms);

  c.resize(200);
  CHECK(c.keys() == 200);
  CHECK(c.held(0));
  CHECK(c.interval(150) == 10 * ms);
  CHECK(r.offer(c, 150, 1.f, 2 * ms) == offered::sent);
  CHECK(r.offer(c, 1, 1.f, 3 * ms) == offered::held);
  r.offer(c, 199, 1.f, 3 * ms);
  CHECK(r.offer(c, 199, 2.f, 4 * ms) == offered::held);

  c.resize(4);
  CHECK(c.keys() == 4);
  CHECK(c.held(0));
  CHECK(c.held(1));
  CHECK(r.offer(c, 3, 1.f, 4 * ms) == offered::held);
  // The value held for key 199 went with it
  r.due(c, 20 * ms);
  REQUIRE(r.out.size() == 4 + 1 + 1 + 3);
  for(std::size_t i = 6; i < r.out.size(); ++i)
    CHECK(r.out[i].key < 4);
}

TEST_CASE("R13 a value whose send throws stays held, the others leave", "[rate_cap][R13]")
{
  cap c(3, 10 * ms);
  recorder r;
  for(int k = 0; k < 3; ++k)
  {
    r.offer(c, k, 0.f, 0);
    r.offer(c, k, float(k + 1), 1 * ms);
  }
  REQUIRE(r.out.size() == 3);
  REQUIRE_THROWS_AS(
      c.due(10 * ms,
            [&](int key, const float& value) {
              if(key == 1)
                throw std::runtime_error{"refused"};
              r.out.push_back({key, value, 10 * ms});
            }),
      std::runtime_error);
  REQUIRE(r.out.size() == 5);
  CHECK(r.out[3].key == 0);
  CHECK(r.out[4].key == 2);
  CHECK(!c.held(0));
  CHECK(c.held(1));
  CHECK(!c.held(2));

  r.due(c, 10 * ms);
  REQUIRE(r.out.size() == 6);
  CHECK(r.out[5].key == 1);
  CHECK(r.out[5].value == 2.f);
}

TEST_CASE("R14 no allocation after the constructor", "[rate_cap][R14]")
{
  if constexpr(!count_allocations::available)
  {
    SKIP("operator new belongs to the sanitizer");
  }
  else
  {
    constexpr int keys = 130, times = 10'000;
    cap c(keys, 10 * ms);
    double checksum = 0;
    auto send = [&](int key, const float& value) noexcept { checksum += key + value; };
    count_allocations::count = 0;
    {
      count_allocations::scope counted;
      // A key comes back every 1.3 ms: most of its values are held
      for(int i = 0; i < times; ++i)
      {
        const std::int64_t t = i * 10'000;
        c.offer(i % keys, float(i), t, send);
        c.due(t, send);
        if(i % 97 == 0)
          c.flush(t, send);
        if(i % 13 == 0)
          c.reset((i * 7) % keys);
        if(i % 11 == 0)
          c.drop((i * 5) % keys);
        if(i % 17 == 0)
          c.sent((i * 3) % keys, t);
        if(auto d = c.next_deadline())
          checksum += double(*d);
      }
    }
    INFO("checksum " << checksum);
    CHECK(count_allocations::count.load() == 0);
  }
}

TEST_CASE("R15 drop forgets the held value and keeps the interval", "[rate_cap][R15]")
{
  cap c(2, 10 * ms);
  recorder r;
  r.offer(c, 0, 1.f, 0);
  r.offer(c, 1, 5.f, 0);
  r.offer(c, 0, 2.f, 1 * ms);
  r.offer(c, 1, 6.f, 1 * ms);
  REQUIRE(r.out.size() == 2);

  // The value held leaves neither at the end of the interval nor later, and
  // the other key keeps its own
  c.drop(0);
  CHECK(!c.held(0));
  CHECK(c.held(1));
  CHECK(c.next_deadline() == 10 * ms);
  c.drop(1);
  CHECK(c.next_deadline() == std::nullopt);

  SECTION("nothing leaves")
  {
    r.due(c, 10 * ms);
    r.flush(c, 11 * ms);
    CHECK(r.out.size() == 2);
  }

  SECTION("a value before the end of the interval waits for it")
  {
    CHECK(r.offer(c, 0, 3.f, 5 * ms) == offered::held);
    CHECK(c.next_deadline() == 10 * ms);
    r.due(c, 10 * ms - 1);
    CHECK(r.out.size() == 2);
    r.due(c, 10 * ms);
    REQUIRE(r.out.size() == 3);
    CHECK(r.out[2].key == 0);
    CHECK(r.out[2].value == 3.f);
  }

  SECTION("a value after the interval leaves at once")
  {
    CHECK(r.offer(c, 0, 3.f, 10 * ms) == offered::sent);
    REQUIRE(r.out.size() == 3);
    CHECK(r.out[2].value == 3.f);
  }

  SECTION("a key that holds nothing is left as it is")
  {
    c.drop(0);
    CHECK(r.offer(c, 0, 3.f, 5 * ms) == offered::held);
  }
}

TEST_CASE("R16 sent starts the interval at its time and drops the held value", "[rate_cap][R16]")
{
  cap c(2, 10 * ms);
  recorder r;

  SECTION("a key that sent nothing waits for the end of the interval")
  {
    c.sent(0, 2 * ms);
    CHECK(!c.held(0));
    CHECK(r.offer(c, 0, 1.f, 3 * ms) == offered::held);
    CHECK(c.next_deadline() == 12 * ms);
    r.due(c, 12 * ms - 1);
    CHECK(r.out.empty());
    r.due(c, 12 * ms);
    REQUIRE(r.out.size() == 1);
    CHECK(r.out[0].key == 0);
    CHECK(r.out[0].value == 1.f);
  }

  SECTION("the value held never leaves, and the interval runs from the time given")
  {
    r.offer(c, 0, 1.f, 0);
    r.offer(c, 1, 5.f, 0);
    CHECK(r.offer(c, 0, 2.f, 1 * ms) == offered::held);
    CHECK(r.offer(c, 1, 6.f, 1 * ms) == offered::held);
    REQUIRE(r.out.size() == 2);

    c.sent(0, 4 * ms);
    CHECK(!c.held(0));
    // The other key keeps its value and its interval
    CHECK(c.held(1));
    CHECK(c.next_deadline() == 10 * ms);
    r.due(c, 10 * ms);
    REQUIRE(r.out.size() == 3);
    CHECK(r.out[2].key == 1);
    CHECK(r.out[2].value == 6.f);
    CHECK(c.next_deadline() == std::nullopt);
    r.flush(c, 11 * ms);
    CHECK(r.out.size() == 3);

    // Its next value waits for 4 ms + 10 ms, not for 0 + 10 ms
    CHECK(r.offer(c, 0, 3.f, 12 * ms) == offered::held);
    CHECK(c.next_deadline() == 14 * ms);
    r.due(c, 14 * ms - 1);
    CHECK(r.out.size() == 3);
    r.due(c, 14 * ms);
    REQUIRE(r.out.size() == 4);
    CHECK(r.out[3].key == 0);
    CHECK(r.out[3].value == 3.f);
  }

  SECTION("a value after the interval leaves at once")
  {
    c.sent(0, 2 * ms);
    CHECK(r.offer(c, 0, 1.f, 12 * ms) == offered::sent);
    REQUIRE(r.out.size() == 1);
    CHECK(r.out[0].value == 1.f);
  }
}

TEST_CASE("B1 a ramp written on one thread leaves capped, and its last value leaves", "[rate_cap][last_value_mailbox][B1][concurrent]")
{
  using namespace std::chrono;
  constexpr std::uint32_t ramp = 10'000;
  const auto steady_ns = [] {
    return std::int64_t(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
  };

  ossia::last_value_mailbox<std::uint32_t> m(1);
  ossia::rate_cap<std::uint32_t> c(1, 10 * ms);

  std::atomic<bool> done{false};
  std::thread producer{[&] {
    for(std::uint32_t v = 1; v <= ramp; ++v)
    {
      m.write(0, v);
      m.publish();
      std::this_thread::sleep_for(microseconds(10));
    }
    done.store(true, std::memory_order_release);
  }};

  struct out
  {
    std::uint32_t value;
    std::int64_t at;
    std::uint32_t last_offered;
  };
  std::vector<out> sent;
  std::uint32_t seen = 0, last_offered = 0;
  std::int64_t now = steady_ns(), stop = 0;
  auto send = [&](int, const std::uint32_t& v) { sent.push_back({v, now, last_offered}); };
  // due() before the offers of the tick: the values held during an interval
  // leave through due(), not through the first offer after it
  for(;;)
  {
    now = steady_ns();
    c.due(now, send);
    m.take([&](int slot, ossia::last_value_mailbox<std::uint32_t>::sample s, std::uint32_t) {
      if(std::int32_t(s.sequence - seen) > 0)
      {
        seen = s.sequence;
        last_offered = s.value;
        c.offer(slot, s.value, now, send);
      }
    });
    if(stop == 0 && done.load(std::memory_order_acquire))
      stop = now + 50 * ms;
    if(stop != 0 && now >= stop)
      break;
    std::this_thread::sleep_for(milliseconds(1));
  }
  producer.join();

  REQUIRE(!sent.empty());
  INFO("values sent: " << sent.size());
  CHECK(sent.back().value == ramp);
  CHECK(!c.held(0));
  long stale = 0, early = 0;
  for(std::size_t i = 0; i < sent.size(); ++i)
  {
    // What leaves is the last value offered, never an older one
    if(sent[i].value != sent[i].last_offered)
      ++stale;
    if(i > 0 && sent[i].at - sent[i - 1].at < 10 * ms)
      ++early;
  }
  CHECK(stale == 0);
  CHECK(early == 0);
}
