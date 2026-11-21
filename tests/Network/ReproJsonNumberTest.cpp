// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// JSON has no NaN and no Infinity: ossia::write_number writes null for them.
// Built twice: with the flags of the library, and with -ffast-math added,
// under which the compiler takes every number to be finite and folds
// std::isfinite to true.
#include <ossia/detail/json.hpp>

#include "include_catch.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace
{
// A double from its bits, read through a volatile: under -ffast-math the
// compiler may not be asked for a NaN or an infinity by name
double from_bits(std::uint64_t bits)
{
  volatile std::uint64_t hidden = bits;
  const std::uint64_t b = hidden;
  double d;
  std::memcpy(&d, &b, sizeof(d));
  return d;
}

std::string written(std::uint64_t bits)
{
  rapidjson::StringBuffer buf;
  ossia::json_writer writer{buf};
  ossia::write_number(writer, from_bits(bits));
  return std::string{buf.GetString(), buf.GetSize()};
}

const char* flags()
{
#if defined(__FAST_MATH__)
  return "-ffast-math";
#elif defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
  return "-ffinite-math-only";
#else
  return "no fast math";
#endif
}
}

TEST_CASE("JSON: a number that is not finite is written as null", "[json-number]")
{
  const std::string nan = written(0x7ff8000000000000ull);
  const std::string signaling = written(0x7ff0000000000001ull);
  const std::string negative_nan = written(0xfff8000000000000ull);
  const std::string inf = written(0x7ff0000000000000ull);
  const std::string negative_inf = written(0xfff0000000000000ull);
  const std::string half = written(0x3fe0000000000000ull);
  const std::string zero = written(0);
  const std::string largest = written(0x7fefffffffffffffull);
  std::printf(
      "json-number: built with %s: NaN -> %s, signaling NaN -> %s, -NaN -> %s, "
      "Infinity -> %s, -Infinity -> %s, 0.5 -> %s, 0 -> %s, the largest double -> %s\n",
      flags(), nan.c_str(), signaling.c_str(), negative_nan.c_str(), inf.c_str(),
      negative_inf.c_str(), half.c_str(), zero.c_str(), largest.c_str());
  CHECK(nan == "null");
  CHECK(signaling == "null");
  CHECK(negative_nan == "null");
  CHECK(inf == "null");
  CHECK(negative_inf == "null");
  CHECK(half == "0.5");
  CHECK(zero == "0.0");
  CHECK(largest == "1.7976931348623157e308");
}
