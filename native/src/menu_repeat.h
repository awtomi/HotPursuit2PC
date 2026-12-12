// F1 menu input helpers (pure, unit-tested): "dirty" tracking of the overlay picture, the swallow mask for the buttons that
// closed the menu, and the dt-based exponential smoothing factor.
#pragma once
#include <cmath>
#include <cstdint>

namespace menurep {

// (The key / button auto-repeat lives in nav_repeat.h: navrep::Repeater.)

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
