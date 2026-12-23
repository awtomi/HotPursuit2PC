// An unchanged picture is not copied or presented again. The GS thread presents once per refresh; while one heavy frame is being
// drawn it shows the same target several times, and each of those Presents can wait for the GPU with the graphics lock held (a
// Present hook, d3d11_present.cpp), which keeps the GS thread from finishing the next picture. Pure logic.
#pragma once

#include <cstdint>

namespace repeat {

// What the last copied picture was made from. `epoch` changes when a target is created, grown or freed (so a reused address or a
// new internal resolution never looks unchanged), `serial` with every draw or upload into the shown target.
struct Shown {
  const void* target = nullptr;
  std::uint64_t serial = 0, epoch = 0, dispfb = 0;
  int x = 0, y = 0, w = 0, h = 0, scale = 0;
  bool operator==(const Shown&) const = default;
};

// An unchanged picture still goes to the swap chain this often (a covered window, a lost device).
inline constexpr double kKeepAliveMs = 250.0;

// GS thread: whether the GPU renderer's picture of this refresh is a new one for the window. `fresh` compares with the last GPU
// picture only: after a refresh shown from GS memory the window holds that one, so the GPU's picture is new to it even unchanged.
inline bool NewPicture(bool shown, bool fresh, bool windowHadGpuPicture) { return shown && (fresh || !windowHadGpuPicture); }

// Window thread: whether this refresh's picture goes to the swap chain. Plans with more than one present per game tick
// (ADR 0038) keep every refresh: their pacing counts them.
inline bool SendPicture(bool fresh, int presentsPerTick, double msSinceSent) {
  return fresh || presentsPerTick >= 2 || msSinceSent >= kKeepAliveMs;
}

}  // namespace repeat
