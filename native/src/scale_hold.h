// A change of internal resolution drops every GPU target, and GS memory behind them is stale (the software fallback would show an
// old screen, then a cleared or half-drawn target). The last presented picture is kept until the game has redrawn the displayed
// frame buffer at the new scale. Pure logic.
#pragma once

#include <cstdint>

namespace scalehold {

// Changes of the displayed buffer before the new targets are shown: the first buffer after a drop may be half drawn (the drop can
// land in the middle of a frame), the second one was drawn after it from start to end.
inline constexpr int kFlips = 2;
// The hold ends after this many refreshes whatever happens (0.5 s at 59.94 Hz), so a screen that keeps one buffer, or never
// redraws, cannot freeze. Two game frames take 4 refreshes at 30 FPS; steps down happen under heavy load, with frames of several
// refreshes each.
inline constexpr int kMaxRefreshes = 30;

struct Hold {
  int left = 0, flips = 0;
  std::uint32_t base = ~0u;  // FBP of the displayed buffer at the last refresh (~0: none seen since Start)

  // Targets were dropped. `showing`: the last refresh's picture came from a GPU target (else there is nothing to keep: the
  // screen shows GS memory, which is current).
  void Start(bool showing) {
    if (!showing) return;
    left = kMaxRefreshes;
    flips = 0;
    base = ~0u;
  }
  void Cancel() { left = 0; }
  // Once per refresh. `hasTarget`: the GPU has a target for the displayed buffer. True: keep the old picture.
  bool Keep(std::uint64_t dispfb, bool hasTarget) {
    if (left <= 0) return false;
    const auto now = static_cast<std::uint32_t>(dispfb & 0x1FF);  // (the buffer only: DBX/DBY may move without a flip)
    if (base != ~0u && now != base) ++flips;
    base = now;
    --left;
    if (flips >= kFlips && hasTarget) left = 0;
    else return true;
    return false;
  }
};

}  // namespace scalehold
