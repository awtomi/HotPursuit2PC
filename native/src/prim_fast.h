// The per-primitive shortcuts of the GPU path (report 97): work that the same GS state made identical for the primitive before is
// not done again. Output is the same either way. HP2_PRIM_FAST=0 (read once) takes the full way, to compare old and new with one
// build. HP2_PRIM_CHECK=1, autotest builds only, does both and logs the first differences.
#pragma once
#include <bit>
#include <cstdint>
#include <cstdlib>

namespace primfast {

inline bool SwitchedOn(const char* value, bool otherwise) { return value ? std::atoi(value) != 0 : otherwise; }

inline const bool g_on = SwitchedOn(std::getenv("HP2_PRIM_FAST"), true);
#ifdef HP2_AUTOPILOT
inline const bool g_checkOn = SwitchedOn(std::getenv("HP2_PRIM_CHECK"), false);
inline bool Checking() { return g_checkOn; }
#else
inline bool Checking() { return false; }  // (every check compiles away; a constant in an `if` would be warning C4127)
#endif

// Add (gs_gpu.cpp): the open batch's key already is the key this primitive would get, so it is neither copied nor compared.
// memoSerial names the content of the key memo (never 0 while it is valid); batchSerial is the serial whose key the batch's key
// was last proven equal to (0: none). The anisotropy taps are the one field a primitive's vertices change, so they are compared
// bit for bit, as SameKey's memcmp does.
inline bool SameBatch(bool memoHit, bool batchOpen, std::uint64_t memoSerial, std::uint64_t batchSerial, float taps, float batchTaps) {
  return memoHit && batchOpen && memoSerial == batchSerial && std::bit_cast<std::uint32_t>(taps) == std::bit_cast<std::uint32_t>(batchTaps);
}

// Counter of a check (HP2_PRIM_CHECK): which lines to log, so that "0 mismatches" can be told from "never ran".
struct Check {
  std::uint64_t checked = 0, mismatches = 0;
  // True: log the totals now (at the first check, every 2^20th, and at each of the first 20 mismatches).
  bool Count(bool equal) {
    ++checked;
    if (!equal) return ++mismatches <= 20;
    return checked == 1 || (checked & 0xFFFFF) == 0;
  }
};

}  // namespace primfast
