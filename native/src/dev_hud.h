// Dev-only frame-rate / smoothness HUD (ADR 0042). Compiled only when HP2_DEV_HUD is defined (CMake option HP2_DEV_HUD; OFF in the
// "dist" preset that tools/package-release.ps1 builds), so a shipped exe contains none of it. Shown only in debug runs (see smoothness.h).
#pragma once
#ifdef HP2_DEV_HUD
#include <cstdint>
#include <vector>

namespace devhud {

struct Image {
  std::vector<std::uint32_t> pixels;  // premultiplied BGRA, w x h
  int w = 0, h = 0, x = 0, y = 0;     // top-right placement in the window
};

// True when the process was started as a debug run (environment scanned once).
bool Enabled();
// One finished present (seconds, monotonic); tick: a new sim frame went out with it; lost: sim ticks the pacer skipped meanwhile.
void Sample(double nowS, bool tick, unsigned lost);
// Re-evaluates every 0.5 s (and when the window size changes) and redraws only if the text changed. Returns true when `img` has new
// pixels. targetMs: the ideal present interval.
bool Update(double nowS, double targetMs, int winW, int winH, Image& img);

}  // namespace devhud
#endif
