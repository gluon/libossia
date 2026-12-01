// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>

namespace ossia::juce
{
/**
 * @brief A bounded queue: several producers, one consumer
 *
 * D. Vyukov's bounded queue, a sequence number per cell. Its memory is taken
 * at construction; after it, neither try_push nor try_pop allocates, locks or
 * waits. A full queue refuses: try_push returns false, and the caller counts
 * the loss.
 *
 * - try_push: any number of threads at once.
 * - try_pop: one thread at a time, always the same in practice (the audio
 *   thread).
 *
 * The capacity is the one asked for, at least 2. T is copied in and out.
 */
template <typename T>
class bounded_mpsc_queue
{
  static_assert(std::is_trivially_copyable_v<T>, "T is copied by value into the queue");

public:
  explicit bounded_mpsc_queue(std::size_t capacity)
      : m_capacity{capacity < 2 ? std::size_t{2} : capacity}
      , m_cells{new cell[m_capacity]}
  {
    for(std::size_t i = 0; i < m_capacity; i++)
      m_cells[i].seq.store(i, std::memory_order_relaxed);
  }

  bounded_mpsc_queue(const bounded_mpsc_queue&) = delete;
  bounded_mpsc_queue& operator=(const bounded_mpsc_queue&) = delete;

  std::size_t capacity() const noexcept { return m_capacity; }

  //! Any thread. false: the queue is full, v is not in it
  bool try_push(const T& v) noexcept
  {
    std::size_t pos = m_enqueue.load(std::memory_order_relaxed);
    for(;;)
    {
      cell& c = m_cells[pos % m_capacity];
      const std::size_t seq = c.seq.load(std::memory_order_acquire);
      const auto diff = std::intptr_t(seq) - std::intptr_t(pos);
      if(diff == 0)
      {
        // The cell is free for the position pos: take the position
        if(m_enqueue.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed))
        {
          c.data = v;
          c.seq.store(pos + 1, std::memory_order_release);
          return true;
        }
      }
      else if(diff < 0)
      {
        // The cell still holds the value of the previous lap: full
        return false;
      }
      else
      {
        pos = m_enqueue.load(std::memory_order_relaxed);
      }
    }
  }

  //! The consumer. false: empty
  bool try_pop(T& out) noexcept
  {
    cell& c = m_cells[m_dequeue % m_capacity];
    const std::size_t seq = c.seq.load(std::memory_order_acquire);
    // The value of the position m_dequeue is written once seq is m_dequeue + 1
    if(std::intptr_t(seq) - std::intptr_t(m_dequeue + 1) < 0)
      return false;
    out = c.data;
    c.seq.store(m_dequeue + m_capacity, std::memory_order_release);
    m_dequeue++;
    return true;
  }

private:
  struct cell
  {
    std::atomic<std::size_t> seq{};
    T data{};
  };

  const std::size_t m_capacity;
  std::unique_ptr<cell[]> m_cells;
  std::atomic<std::size_t> m_enqueue{0};
  std::size_t m_dequeue{0};
};
}
