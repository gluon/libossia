// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
#include <atomic>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>
#include <type_traits>

namespace ossia
{
/**
 * @brief The last value of each of a fixed number of slots, handed from one
 * producer thread to one consumer thread
 *
 * The producer may be a real-time thread, such as an audio callback. After
 * the constructor, no function of this class allocates, takes a lock, makes
 * a system call or waits for the other thread, on either side.
 *
 * Each slot keeps one value: the last one written. Writes made between two
 * takes are merged, and the consumer can tell how many there were from the
 * sequence of the slot. Pulses (an impulse, a trigger) are counted apart and
 * never merged.
 *
 * The producer writes and pulses, then publishes: what it wrote before
 * publish() is reported by the next take(). A slot that take() reports gives
 * its latest value, which may be newer than the publish that marked it.
 *
 * Threads: one producer at a time and one consumer. The producer may change
 * (a thread that stands in for the audio thread while a host does not run
 * it), provided the two never run at the same time and one happens before
 * the other. Two producers at once are not supported.
 *
 * T is trivially copyable and at most 32 bits wide (float, std::int32_t,
 * std::uint32_t, bool): with its sequence, a slot is one 64-bit atomic,
 * lock-free on every platform ossia builds for.
 */
template <typename T>
  requires(std::is_trivially_copyable_v<T> && sizeof(T) <= sizeof(std::uint32_t))
class last_value_mailbox
{
public:
  struct sample
  {
    T value{};
    // Number of writes to the slot since construction, modulo 2^32. Two
    // sequences compare by their signed difference:
    // std::int32_t(a - b) > 0 when a is newer.
    std::uint32_t sequence{};
  };

  // Allocates the slots, each at T{} and sequence 0. Call it before the
  // producer thread uses the mailbox.
  explicit last_value_mailbox(int slots)
      : m_slots{slots}
      , m_box{std::make_unique<std::atomic<std::uint64_t>[]>(std::size_t(slots))}
      , m_pulses{std::make_unique<std::atomic<std::uint32_t>[]>(std::size_t(slots))}
      , m_marks{std::make_unique<std::atomic<std::uint64_t>[]>(words(slots))}
      , m_staged{std::make_unique<std::uint64_t[]>(words(slots))}
  {
    assert(slots >= 0);
    const std::uint64_t empty = pack(T{}, 0);
    for(int i = 0; i < m_slots; ++i)
      m_box[i].store(empty, std::memory_order_relaxed);
  }

  ~last_value_mailbox() = default;
  last_value_mailbox(const last_value_mailbox&) = delete;
  last_value_mailbox& operator=(const last_value_mailbox&) = delete;

  int slots() const noexcept { return m_slots; }

  // ---- Producer thread ----

  // The new value of a slot. It replaces the value not yet taken, and the
  // sequence of the slot grows by one. Reported by take() after publish().
  void write(int slot, T value) noexcept
  {
    assert(slot >= 0 && slot < m_slots);
    // Only the producer stores to the slot: its own last store is enough.
    const std::uint64_t old = m_box[slot].load(std::memory_order_relaxed);
    const std::uint32_t sequence = std::uint32_t(old >> 32) + 1;
    m_box[slot].store(pack(value, sequence), std::memory_order_release);
    stage(slot);
  }

  // One pulse on a slot: n pulses between two takes are reported as n. The
  // value and the sequence of the slot do not change. Reported by take()
  // after publish().
  void pulse(int slot) noexcept
  {
    assert(slot >= 0 && slot < m_slots);
    m_pulses[slot].fetch_add(1, std::memory_order_relaxed);
    stage(slot);
  }

  // Makes every write and pulse made since the last publish() visible to
  // take(), all at once: what the producer wrote in one cycle (an audio
  // block) is reported together. One atomic operation for each group of 64
  // slots that has a change.
  void publish() noexcept
  {
    const std::size_t n = words(m_slots);
    for(std::size_t w = 0; w < n; ++w)
    {
      if(const std::uint64_t staged = m_staged[w])
      {
        m_marks[w].fetch_or(staged, std::memory_order_release);
        m_staged[w] = 0;
      }
    }
  }

  // ---- Consumer thread ----

  // For each slot written or pulsed, and published, since the last take(), in
  // slot order: f(int slot, sample latest, std::uint32_t pulses).
  // - latest: the value of the slot now, read in one load with its sequence;
  // - pulses: the pulses since the last take of this slot, 0 when only its
  //   value changed.
  // A slot is reported once per take, whatever the number of writes. A pulse
  // made while take() runs can be counted by this take and marked again for
  // the next one: f then sees the slot with no new write and 0 pulses, and
  // must accept it.
  // If f throws, the slot it was given and the slots not yet reported stay
  // marked, with their pulses, for the next take().
  template <typename F>
  void take(F&& f) noexcept(std::is_nothrow_invocable_v<F&, int, sample, std::uint32_t>)
  {
    const std::size_t n = words(m_slots);
    for(std::size_t w = 0; w < n; ++w)
    {
      std::uint64_t marks = m_marks[w].exchange(0, std::memory_order_acquire);
      while(marks != 0)
      {
        const std::uint64_t bit = marks & (~marks + 1);
        const int slot = int(w * 64) + std::countr_zero(marks);
        marks &= ~bit;
        const std::uint32_t pulses
            = m_pulses[slot].exchange(0, std::memory_order_relaxed);
        if constexpr(std::is_nothrow_invocable_v<F&, int, sample, std::uint32_t>)
        {
          f(slot, load(slot), pulses);
        }
        else
        {
          try
          {
            f(slot, load(slot), pulses);
          }
          catch(...)
          {
            if(pulses != 0)
              m_pulses[slot].fetch_add(pulses, std::memory_order_relaxed);
            m_marks[w].fetch_or(marks | bit, std::memory_order_relaxed);
            throw;
          }
        }
      }
    }
  }

  // take() for one slot: if the slot was written or pulsed, and published,
  // since it was last taken, f(int slot, sample latest, std::uint32_t pulses)
  // as take() calls it, and true; otherwise false, and f is not called. The
  // other slots stay marked, with their pulses, for the next take() or
  // take_one(): a consumer that needs one slot now (a target switched on or
  // off) takes it alone, and keeps no marks of its own for the others.
  // If f throws, the slot stays marked, with its pulses.
  template <typename F>
  bool take_one(int slot, F&& f) noexcept(
      std::is_nothrow_invocable_v<F&, int, sample, std::uint32_t>)
  {
    assert(slot >= 0 && slot < m_slots);
    const std::size_t w = std::size_t(slot) / 64;
    const std::uint64_t bit = std::uint64_t(1) << (slot % 64);
    if((m_marks[w].fetch_and(~bit, std::memory_order_acquire) & bit) == 0)
      return false;
    const std::uint32_t pulses = m_pulses[slot].exchange(0, std::memory_order_relaxed);
    if constexpr(std::is_nothrow_invocable_v<F&, int, sample, std::uint32_t>)
    {
      f(slot, load(slot), pulses);
    }
    else
    {
      try
      {
        f(slot, load(slot), pulses);
      }
      catch(...)
      {
        if(pulses != 0)
          m_pulses[slot].fetch_add(pulses, std::memory_order_relaxed);
        m_marks[w].fetch_or(bit, std::memory_order_relaxed);
        throw;
      }
    }
    return true;
  }

  // The value and the sequence of a slot now, reported or not.
  sample load(int slot) const noexcept
  {
    assert(slot >= 0 && slot < m_slots);
    const std::uint64_t box = m_box[slot].load(std::memory_order_acquire);
    sample s;
    const auto bits = std::uint32_t(box);
    std::memcpy(&s.value, &bits, sizeof(T));
    s.sequence = std::uint32_t(box >> 32);
    return s;
  }

private:
  static constexpr std::size_t words(int slots) noexcept
  {
    return slots > 0 ? (std::size_t(slots) + 63) / 64 : 0;
  }

  static std::uint64_t pack(T value, std::uint32_t sequence) noexcept
  {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(T));
    return (std::uint64_t(sequence) << 32) | bits;
  }

  // The producer's mark for a slot, made visible by publish()
  void stage(int slot) noexcept
  {
    m_staged[std::size_t(slot) / 64] |= std::uint64_t(1) << (slot % 64);
  }

  int m_slots{};
  // sequence << 32 | the bits of the value
  std::unique_ptr<std::atomic<std::uint64_t>[]> m_box;
  std::unique_ptr<std::atomic<std::uint32_t>[]> m_pulses;
  // one bit per slot: published, taken by the consumer
  std::unique_ptr<std::atomic<std::uint64_t>[]> m_marks;
  // the producer's own: marks not yet published
  std::unique_ptr<std::uint64_t[]> m_staged;

  static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
  static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
};
}
