// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// ossia::last_value_mailbox: each guarantee of the class has its test, tagged
// [M1] to [M15]. The concurrent ones are [M7], [M8], [M9] and [M14].
#include <ossia/detail/last_value_mailbox.hpp>

#include "CountAllocations.hpp"

#include "include_catch.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
using mailbox = ossia::last_value_mailbox<std::uint32_t>;

struct report
{
  int slot{};
  std::uint32_t value{};
  std::uint32_t sequence{};
  std::uint32_t pulses{};
};

template <typename T>
std::vector<report> take_all(ossia::last_value_mailbox<T>& m)
{
  std::vector<report> r;
  m.take([&](int slot, typename ossia::last_value_mailbox<T>::sample s,
             std::uint32_t pulses) {
    r.push_back({slot, std::uint32_t(s.value), s.sequence, pulses});
  });
  return r;
}

template <typename T>
concept mailbox_of = requires { typename ossia::last_value_mailbox<T>; };
}

static_assert(mailbox_of<float> && mailbox_of<bool> && mailbox_of<std::int32_t>);
static_assert(!mailbox_of<double> && !mailbox_of<std::uint64_t>);

TEST_CASE("M1 three writes to a slot are reported once, with the third value", "[last_value_mailbox][M1]")
{
  mailbox m(4);
  m.write(1, 10);
  m.write(1, 20);
  m.write(1, 30);
  m.publish();
  const auto r = take_all(m);
  REQUIRE(r.size() == 1);
  CHECK(r[0].slot == 1);
  CHECK(r[0].value == 30);
  CHECK(r[0].sequence == 3);
  CHECK(r[0].pulses == 0);
}

TEST_CASE("M2 a take reports nothing that an earlier take reported", "[last_value_mailbox][M2]")
{
  mailbox m(4);
  m.write(0, 1);
  m.write(3, 2);
  m.publish();
  CHECK(take_all(m).size() == 2);
  CHECK(take_all(m).empty());
}

TEST_CASE("M3 a write is reported only after publish", "[last_value_mailbox][M3]")
{
  mailbox m(4);
  m.write(2, 7);
  CHECK(take_all(m).empty());
  m.publish();
  const auto r = take_all(m);
  REQUIRE(r.size() == 1);
  CHECK(r[0].slot == 2);
  CHECK(r[0].value == 7);
}

TEST_CASE("M4 the slots on both sides of a group of 64 are reported, in slot order", "[last_value_mailbox][M4]")
{
  mailbox m(130);
  m.write(129, 4);
  m.write(64, 3);
  m.write(63, 2);
  m.write(0, 1);
  m.publish();
  const auto r = take_all(m);
  REQUIRE(r.size() == 4);
  const int slots[] = {0, 63, 64, 129};
  for(int i = 0; i < 4; ++i)
  {
    CHECK(r[i].slot == slots[i]);
    CHECK(r[i].value == std::uint32_t(i + 1));
  }
}

TEST_CASE("M5 pulses are counted, not merged, and leave the value alone", "[last_value_mailbox][M5]")
{
  mailbox m(4);
  for(int i = 0; i < 5; ++i)
    m.pulse(2);
  m.publish();
  const auto r = take_all(m);
  REQUIRE(r.size() == 1);
  CHECK(r[0].slot == 2);
  CHECK(r[0].pulses == 5);
  CHECK(r[0].sequence == 0);
  CHECK(m.load(2).sequence == 0);
}

TEST_CASE("M6 a slot written again after a take is reported again", "[last_value_mailbox][M6]")
{
  mailbox m(4);
  m.write(1, 1);
  m.publish();
  CHECK(take_all(m).size() == 1);
  m.write(1, 2);
  m.publish();
  const auto r = take_all(m);
  REQUIRE(r.size() == 1);
  CHECK(r[0].value == 2);
  CHECK(r[0].sequence == 2);
}

TEST_CASE("M7 a value is never reported with the sequence of another write", "[last_value_mailbox][M7][concurrent]")
{
  // Write i has the value i and the sequence i.
  constexpr std::uint32_t writes = 1'000'000;
  mailbox m(1);
  std::atomic<bool> done{false};
  std::thread producer{[&] {
    for(std::uint32_t i = 1; i <= writes; ++i)
    {
      m.write(0, i);
      m.publish();
    }
    done.store(true, std::memory_order_release);
  }};

  long mismatched = 0, older = 0, reports = 0;
  std::uint32_t last_value = 0, last_sequence = 0;
  auto f = [&](int, mailbox::sample s, std::uint32_t) noexcept {
    if(s.value != s.sequence)
      ++mismatched;
    if(std::int32_t(s.sequence - last_sequence) < 0)
      ++older;
    last_value = s.value;
    last_sequence = s.sequence;
    ++reports;
  };
  while(!done.load(std::memory_order_acquire))
    m.take(f);
  producer.join();
  m.take(f);

  INFO("reports: " << reports);
  CHECK(mismatched == 0);
  CHECK(older == 0);
  CHECK(last_value == writes);
  CHECK(last_sequence == writes);
  CHECK(m.load(0).sequence == writes);
}

TEST_CASE("M8 the pulses reported add up to the pulses made", "[last_value_mailbox][M8][concurrent]")
{
  constexpr std::uint32_t pulses = 1'000'000;
  mailbox m(1);
  std::atomic<bool> done{false};
  std::thread producer{[&] {
    for(std::uint32_t i = 0; i < pulses; ++i)
    {
      m.pulse(0);
      m.publish();
    }
    done.store(true, std::memory_order_release);
  }};

  std::uint64_t reported = 0;
  long takes = 0;
  auto f = [&](int, mailbox::sample, std::uint32_t n) noexcept { reported += n; };
  while(!done.load(std::memory_order_acquire))
  {
    m.take(f);
    ++takes;
  }
  producer.join();
  m.take(f);

  INFO("takes: " << takes);
  CHECK(reported == pulses);
}

TEST_CASE("M9 the producer never waits for a consumer blocked in take", "[last_value_mailbox][M9][concurrent]")
{
  using namespace std::chrono;
  mailbox m(4);
  m.write(0, 1);
  m.publish();

  std::atomic<bool> in_callback{false}, released{false};
  std::thread consumer{[&] {
    m.take([&](int, mailbox::sample, std::uint32_t) noexcept {
      in_callback.store(true);
      // Blocked until the producer is done, or 3 s at most
      const auto until = steady_clock::now() + seconds(3);
      while(!released.load() && steady_clock::now() < until)
        std::this_thread::yield();
    });
  }};
  while(!in_callback.load())
    std::this_thread::yield();

  const auto start = steady_clock::now();
  for(std::uint32_t i = 0; i < 10'000; ++i)
  {
    m.write(1, i);
    m.pulse(2);
    m.publish();
  }
  const auto took = steady_clock::now() - start;
  released.store(true);
  consumer.join();

  INFO("the producer took " << duration_cast<microseconds>(took).count() << " us");
  CHECK(took < seconds(1));
  // What the producer did while the consumer was blocked is still there
  const auto r = take_all(m);
  REQUIRE(r.size() == 2);
  CHECK(r[0].slot == 1);
  CHECK(r[0].value == 9'999);
  CHECK(r[1].slot == 2);
  CHECK(r[1].pulses == 10'000);
}

TEST_CASE("M10 no allocation after the constructor, on either thread", "[last_value_mailbox][M10]")
{
  if constexpr(!count_allocations::available)
  {
    SKIP("operator new belongs to the sanitizer");
  }
  else
  {
    constexpr int slots = 130, times = 10'000;
    mailbox m(slots);
    count_allocations::count = 0;
    std::atomic<bool> done{false};
    std::thread producer{[&] {
      count_allocations::scope counted;
      for(int i = 0; i < times; ++i)
      {
        m.write(i % slots, std::uint32_t(i));
        m.pulse((i * 7) % slots);
        m.publish();
      }
      done.store(true, std::memory_order_release);
    }};

    std::uint64_t seen = 0;
    {
      count_allocations::scope counted;
      auto f = [&](int slot, mailbox::sample s, std::uint32_t pulses) noexcept {
        seen += std::uint64_t(slot) + s.value + pulses;
      };
      int takes = 0;
      while(takes < times || !done.load(std::memory_order_acquire))
      {
        m.take(f);
        seen += m.load(takes % slots).sequence;
        ++takes;
      }
      m.take(f);
    }
    producer.join();
    INFO("checksum " << seen);
    CHECK(count_allocations::count.load() == 0);
  }
}

TEST_CASE("M11 a callback that throws loses no slot and no pulse", "[last_value_mailbox][M11]")
{
  mailbox m(4);
  m.write(0, 1);
  m.write(1, 2);
  m.pulse(1);
  m.pulse(1);
  m.write(2, 3);
  m.publish();

  std::vector<int> seen;
  REQUIRE_THROWS_AS(
      m.take([&](int slot, mailbox::sample, std::uint32_t) {
        seen.push_back(slot);
        if(slot == 1)
          throw std::runtime_error{"refused"};
      }),
      std::runtime_error);
  CHECK(seen == std::vector<int>{0, 1});

  const auto r = take_all(m);
  REQUIRE(r.size() == 2);
  CHECK(r[0].slot == 1);
  CHECK(r[0].value == 2);
  CHECK(r[0].pulses == 2);
  CHECK(r[1].slot == 2);
  CHECK(r[1].value == 3);
}

TEST_CASE("M12 a float and a bool come back bit for bit", "[last_value_mailbox][M12]")
{
  ossia::last_value_mailbox<float> f(2);
  CHECK(f.load(0).value == 0.f);
  f.write(0, 0.5f);
  f.write(1, -1.25f);
  f.publish();
  std::vector<float> values;
  f.take([&](int, ossia::last_value_mailbox<float>::sample s, std::uint32_t) {
    values.push_back(s.value);
  });
  CHECK(values == std::vector<float>{0.5f, -1.25f});

  ossia::last_value_mailbox<bool> b(1);
  b.write(0, true);
  b.publish();
  bool value = false;
  b.take([&](int, ossia::last_value_mailbox<bool>::sample s, std::uint32_t) {
    value = s.value;
  });
  CHECK(value);
}

TEST_CASE("M13 take_one takes its slot alone; the others stay for take", "[last_value_mailbox][M13]")
{
  mailbox m(130);
  m.write(1, 10);
  m.pulse(1);
  m.write(2, 20);
  m.pulse(2);
  m.pulse(2);
  m.write(70, 30);
  m.write(129, 40);
  m.publish();

  std::vector<report> one;
  auto keep = [&](int slot, mailbox::sample s, std::uint32_t pulses) {
    one.push_back({slot, s.value, s.sequence, pulses});
  };
  CHECK(m.take_one(2, keep));
  CHECK(m.take_one(70, keep));
  REQUIRE(one.size() == 2);
  CHECK(one[0].slot == 2);
  CHECK(one[0].value == 20);
  CHECK(one[0].pulses == 2);
  CHECK(one[1].slot == 70);
  CHECK(one[1].value == 30);
  CHECK(one[1].sequence == 1);

  // A slot taken, or never written, is not taken again
  one.clear();
  CHECK_FALSE(m.take_one(2, keep));
  CHECK_FALSE(m.take_one(3, keep));
  CHECK(one.empty());

  // The others, with their pulses, for take
  const auto r = take_all(m);
  REQUIRE(r.size() == 2);
  CHECK(r[0].slot == 1);
  CHECK(r[0].value == 10);
  CHECK(r[0].pulses == 1);
  CHECK(r[1].slot == 129);
  CHECK(r[1].value == 40);

  // Taken by take: not by take_one
  CHECK_FALSE(m.take_one(1, keep));
  m.pulse(1);
  m.publish();
  CHECK(m.take_one(1, keep));
  REQUIRE(one.size() == 1);
  CHECK(one[0].pulses == 1);
  CHECK(one[0].value == 10);
}

TEST_CASE("M14 the pulses that take_one and take report add up to the pulses made", "[last_value_mailbox][M14][concurrent]")
{
  constexpr std::uint32_t pulses = 500'000;
  mailbox m(70);
  std::atomic<bool> done{false};
  std::thread producer{[&] {
    for(std::uint32_t i = 0; i < pulses; ++i)
    {
      m.pulse(0);
      m.pulse(65);
      m.write(1, i);
      m.publish();
    }
    done.store(true, std::memory_order_release);
  }};

  std::uint64_t reported[70]{};
  auto f = [&](int slot, mailbox::sample, std::uint32_t n) noexcept { reported[slot] += n; };
  long rounds = 0;
  while(!done.load(std::memory_order_acquire))
  {
    m.take_one(0, f);
    if(++rounds % 3 == 0)
      m.take(f);
    m.take_one(65, f);
  }
  producer.join();
  m.take_one(0, f);
  m.take(f);

  INFO("rounds: " << rounds);
  CHECK(reported[0] == pulses);
  CHECK(reported[65] == pulses);
  CHECK(m.load(1).value == pulses - 1);
}

TEST_CASE("M15 take_one with a callback that throws keeps its slot and its pulses", "[last_value_mailbox][M15]")
{
  mailbox m(4);
  m.write(1, 2);
  m.pulse(1);
  m.pulse(1);
  m.write(3, 4);
  m.publish();

  REQUIRE_THROWS_AS(
      m.take_one(1, [](int, mailbox::sample, std::uint32_t) { throw std::runtime_error{"refused"}; }),
      std::runtime_error);

  const auto r = take_all(m);
  REQUIRE(r.size() == 2);
  CHECK(r[0].slot == 1);
  CHECK(r[0].value == 2);
  CHECK(r[0].pulses == 2);
  CHECK(r[1].slot == 3);
}
