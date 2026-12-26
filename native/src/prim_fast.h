// The per-primitive shortcuts of the GPU path (report 97): work that the same GS state made identical for the primitive before is
// not done again. Output is the same either way. HP2_PRIM_FAST=0 (read once) takes the full way, to compare old and new with one
// build. HP2_PRIM_CHECK=1, autotest builds only: every textured triangle's texture answer and every memoised primitive's batch key
// are also worked out anew, past the memos, and compared; the log says how many. No other switch is needed.
#pragma once
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <optional>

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

// What the open batch's key is proven equal to, and Add's steps around it (here so that they can be tested without a device).
struct BatchSerial {
  std::uint64_t proven = 0;  // the memo serial whose key the batch's key equals in every field, the taps apart (0: none)

  bool Keeps(bool memoHit, bool batchOpen, std::uint64_t memoSerial, float taps, float batchTaps) const {
    return SameBatch(memoHit, batchOpen, memoSerial, proven, taps, batchTaps);
  }
  // Once the target holds the rows: draws the open batch when the primitive cannot join it, stores the primitive's key in an empty
  // batch, and notes what the batch's key is now proven equal to. `own` is the primitive's key; it is empty while `kept`, and
  // `rebuild` fills it when the batch was drawn after all (by the vertex limit, or while a target grew). `flush` gets the key of the
  // primitive that is about to be drawn, readable on either path.
  template <class Key, class Open, class Differs, class Full, class Flush, class Rebuild>
  void Join(Key& batch, const std::optional<Key>& own, bool kept, bool memoHolds, std::uint64_t memoSerial, Open open, Differs differs,
            Full full, Flush flush, Rebuild rebuild) {
    if (open() && ((!kept && differs(*own)) || full())) flush(kept ? batch : *own);  // (the next key; `own` is empty while kept)
    if (!open()) {
      if (kept) rebuild();
      batch = *own;
    }
    proven = memoHolds ? memoSerial : 0;
  }
};

// The box handed on to HudEdges: only while no rule has written the vertices and left the primitive to the rules after it.
struct HandOver {
  bool moved = false;
  template <class Box>
  const Box* Known(bool on, const Box& box) const {
    return on && !moved ? &box : nullptr;
  }
};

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
