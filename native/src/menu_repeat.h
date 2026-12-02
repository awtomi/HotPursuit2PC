// F1 menu input helpers (pure, unit-tested): key / button auto-repeat on a real clock, "dirty" tracking of the overlay picture,
// the swallow mask for the buttons that closed the menu, and the dt-based exponential smoothing factor.
#pragma once
#include <cmath>
#include <cstdint>

namespace menurep {

constexpr double kDelayMs = 170.0;  // first repeat after this long held
constexpr double kRateMs = 55.0;    // then one every this many ms

// One held key / button. `now` in milliseconds from any steady clock.
struct Timer {
  bool held = false;
  double next = 0;
  // A fresh press (always fires).
  bool Press(double now) {
    held = true;
    next = now + kDelayMs;
    return true;
  }
  // Called each pass with the device's state. A rising edge fires when fireOnEdge (a device with its own press events, e.g.
  // WM_KEYDOWN, passes false and calls Press itself); a held input fires again from kDelayMs on, then every kRateMs.
  bool Update(bool down, double now, bool fireOnEdge) {
    if (!down) {
      held = false;
      return false;
    }
    if (!held) {
      if (fireOnEdge) return Press(now);
      held = true;
      next = now + kDelayMs;
      return false;
    }
    if (now < next) return false;
    next += kRateMs;
    if (next <= now) next = now + kRateMs;  // (a long stall: one repeat, not a burst)
    return true;
  }
};

// The overlay picture needs drawing again.
struct Dirty {
  bool value = true;
  void Set() { value = true; }
  bool Take() {
    const bool v = value;
    value = false;
    return v;
  }
};

// Buttons held when the menu closed: they stay hidden from the game until released; any other press passes at once.
struct Swallow {
  std::uint16_t mask = 0;
  void Begin(std::uint16_t held) { mask = held; }
  std::uint16_t Filter(std::uint16_t pressed) {
    mask = static_cast<std::uint16_t>(mask & pressed);
    return static_cast<std::uint16_t>(pressed & ~mask);
  }
};

// Exponential smoothing: the share of the remaining distance covered in dt seconds at `speed` (1/s). Frame-rate independent.
inline double SmoothFactor(double speed, double dtSeconds) { return 1.0 - std::exp(-speed * dtSeconds); }

}  // namespace menurep
