// Shared menu navigation input (pure, header only, unit-tested; ADR 0037 A): one edge / debounce / repeat state machine for the
// F1 overlay (gs.cpp) and the launcher, and the tab index model (wrap or clamp). No Windows headers. Times in milliseconds.
#pragma once
#include <cstdint>

namespace navrep {

struct Timing {
  double debounceMs, delayMs, rateMs, tapMs;
  bool repeat;
};
inline constexpr Timing kDir{40.0, 240.0, 95.0, 220.0, true};   // arrows, D-pad, stick
inline constexpr Timing kTab{40.0, 240.0, 95.0, 220.0, false};  // LB/RB, Q/E: one step per press
static_assert(kDir.delayMs >= kDir.tapMs, "a tap shorter than tapMs can never reach the first repeat");

struct Repeater {
  Timing t = kDir;
  enum class Phase : std::uint8_t { Idle, Held, Releasing } phase = Phase::Idle;
  double next = 0, upAt = 0;

  Repeater() = default;
  explicit Repeater(const Timing& timing) : t(timing) {}

  // nowMs: any steady clock in ms; pressed: the raw device state this pass. Returns the steps to apply (0 or 1).
  int Step(double nowMs, bool pressed) {
    if (phase == Phase::Releasing) {
      if (pressed && nowMs - upAt < t.debounceMs) {
        phase = Phase::Held;  // contact bounce / stick jitter: the old timeline goes on, no new edge
      } else if (nowMs - upAt >= t.debounceMs) {
        phase = Phase::Idle;
      } else {
        return 0;
      }
    }
    if (phase == Phase::Idle) {
      if (!pressed) return 0;
      phase = Phase::Held;  // rising edge
      next = nowMs + t.delayMs;
      return 1;
    }
    // Held
    if (!pressed) {
      phase = Phase::Releasing;
      upAt = nowMs;
      return 0;
    }
    if (!t.repeat || nowMs < next) return 0;
    next += t.rateMs;
    if (next <= nowMs) next = nowMs + t.rateMs;  // (a stall gives one step, never a burst)
    return 1;
  }
  // Menu opened / closed, focus lost, modal opened.
  void Reset() { phase = Phase::Idle; }
};

struct TabBar {
  int count = 1, index = 0;
  bool wrap = true;
  // Returns the new index; wraps or clamps at the ends; count <= 1: no change.
  int Move(int delta) {
    if (count <= 1) return index;
    int i = index + delta;
    if (wrap) {
      i %= count;
      if (i < 0) i += count;
    } else {
      if (i < 0) i = 0;
      if (i > count - 1) i = count - 1;
    }
    index = i;
    return index;
  }
};

}  // namespace navrep
