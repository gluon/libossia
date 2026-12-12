// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
#include <bit>
#include <cassert>
#include <cstdint>
#include <exception>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace ossia
{
/**
 * @brief At most one value per key per interval, the last one always sent
 *
 * A value offered for a key leaves at once, through the callback, if that key
 * sent nothing during its interval. Otherwise it is held, in place of any
 * value already held for that key, and leaves at the first due() call once
 * the interval is over. So a burst is cut to one value per interval, the
 * first value of a burst leaves without delay, and the last value offered
 * always leaves.
 *
 * The interval of a key runs from the time its last value was sent. Time is
 * given by the caller, in nanoseconds of a monotonic clock
 * (std::chrono::steady_clock): tests run it on a clock of their own.
 *
 * For one thread: the one that sends. Nothing here is thread-safe.
 *
 * After the constructor and resize(), no function allocates, provided that
 * copying or moving a Value does not (a number, a fixed array). An
 * ossia::value that holds a string or a list allocates, as it does anywhere
 * else.
 *
 * A value that must never be merged, such as an impulse, does not go
 * through it.
 *
 * Send is any callable void(int key, const Value& value).
 */
template <typename Value>
class rate_cap
{
public:
  enum class offered
  {
    sent,    // left at once
    held,    // held until the end of the interval
    replaced // held, in place of a value that will never leave: one merged
  };

  // Allocates the keys, each with the given interval: 10 ms, 100 values a
  // second, by default.
  explicit rate_cap(int keys, std::int64_t interval_ns = 10'000'000)
      : m_default_interval{interval_ns}
  {
    resize(keys);
  }

  int keys() const noexcept { return int(m_state.size()); }

  // More or fewer keys. The keys kept keep their state; a new key has the
  // default interval and has sent nothing. Allocates.
  void resize(int keys)
  {
    assert(keys >= 0);
    const auto n = std::size_t(keys > 0 ? keys : 0);
    m_state.resize(n, key_state{m_default_interval, 0, false});
    m_held_value.resize(n);
    m_held.resize((n + 63) / 64);
    if(n % 64 != 0)
      m_held.back() &= (std::uint64_t(1) << (n % 64)) - 1;
  }

  // The interval of a key. 0: no cap, every value leaves at once. It applies
  // to the value held now as well.
  void set_interval(int key, std::int64_t interval_ns) noexcept
  {
    assert(key >= 0 && key < keys());
    m_state[key].interval_ns = interval_ns;
  }

  std::int64_t interval(int key) const noexcept
  {
    assert(key >= 0 && key < keys());
    return m_state[key].interval_ns;
  }

  // A value for a key, at now_ns. Calls send(key, value) at once and returns
  // sent, or holds it and returns held or replaced. If send throws, nothing is
  // recorded: the key is as before the call.
  // A value still held when the interval is over (due() not called since)
  // is older than this one: it is dropped, and this one is sent.
  template <typename Send>
  offered offer(int key, Value value, std::int64_t now_ns, Send&& send)
  {
    assert(key >= 0 && key < keys());
    key_state& s = m_state[key];
    if(interval_over(s, now_ns))
    {
      send(key, std::as_const(value));
      mark_sent(s, now_ns);
      release(key);
      return offered::sent;
    }

    m_held_value[key] = std::move(value);
    if(held(key))
      return offered::replaced;
    m_held[std::size_t(key) / 64] |= bit(key);
    return offered::held;
  }

  // Calls send(key, value) for each held value whose interval is over at
  // now_ns (now_ns - last sent >= interval), in key order. A value whose
  // send throws stays held: due() goes on with the other keys, then throws
  // the first exception again.
  template <typename Send>
  void due(std::int64_t now_ns, Send&& send)
  {
    send_held(now_ns, send, false);
  }

  // Calls send(key, value) for every held value now, whatever its interval,
  // in key order: before the keys change meaning (a tree rearranged). Each
  // key sent starts its interval at now_ns. A value whose send throws stays
  // held, as in due().
  template <typename Send>
  void flush(std::int64_t now_ns, Send&& send)
  {
    send_held(now_ns, send, true);
  }

  // Forgets a key: its held value is dropped, and its next value leaves at
  // once. For a key whose parameter is gone or bound to another.
  void reset(int key) noexcept
  {
    assert(key >= 0 && key < keys());
    release(key);
    m_state[key].last_sent_ns = 0;
    m_state[key].ever_sent = false;
  }

  // Forgets the value held for a key, and nothing else: the interval of its
  // last value goes on, and its next value waits for the end of it. For a
  // key that stops sending for a while, or whose value held is no longer
  // the one to send. reset() forgets the interval too.
  void drop(int key) noexcept
  {
    assert(key >= 0 && key < keys());
    release(key);
  }

  // A value of a key sent at now_ns by another way than offer(), such as a
  // correction sent to a client: the interval of the key starts at now_ns, as
  // if offer() had sent it, and the value held for the key, older than the
  // one sent, is dropped.
  void sent(int key, std::int64_t now_ns) noexcept
  {
    assert(key >= 0 && key < keys());
    mark_sent(m_state[key], now_ns);
    release(key);
  }

  bool held(int key) const noexcept
  {
    assert(key >= 0 && key < keys());
    return (m_held[std::size_t(key) / 64] & bit(key)) != 0;
  }

  // The earliest time at which a held value can leave, to sleep until then;
  // nullopt when nothing is held.
  std::optional<std::int64_t> next_deadline() const noexcept
  {
    std::optional<std::int64_t> earliest;
    for(std::size_t w = 0; w < m_held.size(); ++w)
    {
      for(std::uint64_t bits = m_held[w]; bits != 0; bits &= bits - 1)
      {
        const auto key = w * 64 + std::size_t(std::countr_zero(bits));
        const std::int64_t d = deadline(m_state[key]);
        if(!earliest || d < *earliest)
          earliest = d;
      }
    }
    return earliest;
  }

private:
  struct key_state
  {
    std::int64_t interval_ns{};
    std::int64_t last_sent_ns{};
    bool ever_sent{};
  };

  static constexpr std::uint64_t bit(int key) noexcept
  {
    return std::uint64_t(1) << (key % 64);
  }

  static bool interval_over(const key_state& s, std::int64_t now_ns) noexcept
  {
    return !s.ever_sent || now_ns - s.last_sent_ns >= s.interval_ns;
  }

  static std::int64_t deadline(const key_state& s) noexcept
  {
    return s.last_sent_ns + s.interval_ns;
  }

  static void mark_sent(key_state& s, std::int64_t now_ns) noexcept
  {
    s.last_sent_ns = now_ns;
    s.ever_sent = true;
  }

  // Drops the value held for a key, if any
  void release(int key) noexcept
  {
    if(!held(key))
      return;
    m_held[std::size_t(key) / 64] &= ~bit(key);
    if constexpr(
        std::is_nothrow_default_constructible_v<Value>
        && std::is_nothrow_move_assignable_v<Value>)
      m_held_value[key] = Value{};
  }

  template <typename Send>
  void send_held(std::int64_t now_ns, Send& send, bool all)
  {
    std::exception_ptr first_error;
    for(std::size_t w = 0; w < m_held.size(); ++w)
    {
      // The keys of this group held when its visit starts
      for(std::uint64_t bits = m_held[w]; bits != 0; bits &= bits - 1)
      {
        const int key = int(w * 64) + std::countr_zero(bits);
        key_state& s = m_state[key];
        if(!all && !interval_over(s, now_ns))
          continue;
        try
        {
          send(key, std::as_const(m_held_value[key]));
        }
        catch(...)
        {
          if(!first_error)
            first_error = std::current_exception();
          continue;
        }
        mark_sent(s, now_ns);
        release(key);
      }
    }
    if(first_error)
      std::rethrow_exception(first_error);
  }

  std::int64_t m_default_interval{};
  std::vector<key_state> m_state;
  std::vector<Value> m_held_value;
  // one bit per key with a held value: due() and next_deadline() visit those
  // only
  std::vector<std::uint64_t> m_held;
};
}
