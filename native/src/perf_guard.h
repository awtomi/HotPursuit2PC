// Pure helpers of the runtime's pacing (no Windows or game state; unit-tested in tests/test_perf_guard.cpp):
//  - idle::SpinDetector: the game's thread polls memory in a loop only an interrupt can end (perf round 3, L1)
//  - idle::WaitMicros: how long the game's thread may sleep before a deadline
//  - dynres::Guard: the dynamic resolution step-down guard (L12)
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace idle {

// A pass of translated code that came back to the address it started from, with no runtime event during it (no hardware
// write, no timer or Count read, no kernel call: see main.cpp g_events), is a function of the registers and memory only. If it
// also left every register exactly as the previous pass left them, the pass is a fixed point: as long as memory does not
// change it runs the same way for ever. Memory changes only through the game's own threads and the runtime's events
// (interrupt handlers, the refresh), so with no other game thread ready the loop can only end after the next event.
// Pass() counts such passes in a row (0: this one differs, came from somewhere else or had an event).
class SpinDetector {
 public:
  int Pass(const void* owner, std::uint32_t pc, const void* regs, std::size_t n, bool quiet) {
    const bool same = quiet && owner == owner_ && pc == pc_ && n == snap_.size() && std::memcmp(regs, snap_.data(), n) == 0;
    if (same) return ++repeats_;
    owner_ = owner;
    pc_ = pc;
    snap_.assign(static_cast<const std::uint8_t*>(regs), static_cast<const std::uint8_t*>(regs) + n);
    repeats_ = 0;
    return 0;
  }
  void Reset() {
    owner_ = nullptr;
    repeats_ = 0;
  }
  int Repeats() const { return repeats_; }

 private:
  const void* owner_ = nullptr;
  std::uint32_t pc_ = 0;
  std::vector<std::uint8_t> snap_;
  int repeats_ = 0;
};

// Microseconds to sleep so that the thread wakes `marginMicros` before a deadline `remaining` ticks away (`perSecond` ticks per
// second); 0 when the deadline is closer than the margin (or past): the rest is spun, so a late wake-up cannot move the refresh.
inline std::int64_t WaitMicros(std::int64_t remaining, std::int64_t perSecond, std::int64_t marginMicros) {
  if (remaining <= 0 || perSecond <= 0) return 0;
  const std::int64_t us = remaining * 1000000 / perSecond - marginMicros;
  return us > 0 ? us : 0;
}

}  // namespace idle

// The shader's HdWrap (gs_gpu.cpp kHlsl) in C++: a fine texel p of a replacement k times the texture's size, wrapped on the GS texel
// it belongs to. Div: floor division (the ADR 0023 code); Shift: the power-of-two k path (perf round 3). The test checks both agree.
namespace hdwrap {
inline int WrapC(int v, int size, unsigned mode, int mn, int mx) {
  if (mode == 0) return v & (size - 1);
  if (mode == 1) return v < 0 ? 0 : (v > size - 1 ? size - 1 : v);
  if (mode == 2) return v < mn ? mn : (v > mx ? mx : v);
  return (v & mn) | mx;
}
inline int Div(int p, int k, int size, unsigned mode, int mn, int mx) {
  if (mode == 1) return p < 0 ? 0 : (p > size * k - 1 ? size * k - 1 : p);
  if (mode == 2) return p < mn * k ? mn * k : (p > mx * k + k - 1 ? mx * k + k - 1 : p);
  const int g = p >= 0 ? static_cast<int>(static_cast<unsigned>(p) / static_cast<unsigned>(k))
                       : -static_cast<int>(static_cast<unsigned>(k - 1 - p) / static_cast<unsigned>(k));
  return (WrapC(g, size, mode, mn, mx) & (size - 1)) * k + (p - g * k);
}
inline int Shift(int p, int k, int size, unsigned mode, int mn, int mx) {
  if (mode == 1 || mode == 2 || (k & (k - 1)) != 0) return Div(p, k, size, mode, mn, mx);
  int sh = 0;
  while (!((k >> sh) & 1)) ++sh;  // (firstbitlow)
  return (WrapC(p >> sh, size, mode, mn, mx) & (size - 1)) << sh | (p & (k - 1));
}
}  // namespace hdwrap

namespace dynres {

// One second of the stutter recorder.
struct Second {
  double frames = 0;      // game frames shown
  double targetFps = 60;  // 60 or 30 (the Frame rate setting)
  double gsBusy = 0;      // % of the second the GS thread worked
  double gpuFrameMs = 0;  // GPU time per frame (timestamp queries; 0 unknown)
  double swapMs = 0;      // presenter time in IDXGISwapChain::Present per refresh (GPU queue full: back-pressure)
  bool eligible = true;   // real time, the GPU renderer on, not paused in the settings menu
  bool canStepDown = true;  // the scale is above 1x
};

// The internal resolution is stepped down (never up) when rendering keeps the game below its frame rate: `kWindow` seconds in
// which at least `kBad` were slow (frames < 90 % of the target) AND render-bound (the GS thread or the GPU saturated: GS busy
// >= 95 %, GPU frame >= 95 % of a frame's time, or the presenter blocked >= 4 ms per refresh in Present). A slow second that is
// not render-bound (disc loading, the game's own code) does not count. After a step the history starts again and
// `kCooldown` seconds pass before the next decision (the new scale's first seconds recreate targets).
// Severe stalls (stutter-cache round): at 16x the race's pre-start camera and countdown ran at 15-45 fps for 10-20 s, render-bound,
// before the 8-of-10 window stepped down. A second below 75 % of the target and render-bound is severe; `kFastBad` severe seconds
// among the last `kFastWindow` step down at once (the 2-second dips of the race start at 8x stay below it). `fast` false: only
// the 10-second window (HP2_DYNRES_FAST=0).
// Collapse rule (mid-race GPU saturation bursts at 8x: 60 -> 25, 24, 50, 47, 29 fps, the 3-of-5 rule fired on the 5th second):
// `kCollapseRun` CONSECUTIVE seconds below 50 % of the target and render-bound step down at once. One such second, or two with
// >= 50 %, never trigger; a step resets history and cooldown as always, so it cannot oscillate. Also off with `fast` false.
// Right after a step down, `kRecheck` severe seconds in a row (the new level is nowhere near enough) step down again without
// waiting for the cooldown.
// Back up: see TickUp. A step down within `kRelapse` seconds of a step up doubles the calm time the next step up needs (20, 40,
// 80, 160 s) so the two cannot alternate; NewRace starts from 20 s again.
class Guard {
 public:
  static constexpr int kWindow = 10, kBad = 8, kCooldown = 20, kUpHold = 20;
  static constexpr int kRecheck = 3, kRelapse = 15, kUpHoldMax = 160, kUpSettle = 3;
  static constexpr int kFastWindow = 5, kFastBad = 3, kCollapseRun = 2;
  static bool Collapse(const Second& s) { return s.frames < s.targetFps * 0.5 && RenderBound(s); }
  static bool Severe(const Second& s) { return s.frames < s.targetFps * 0.75 && RenderBound(s); }
  bool fast = true;
  static constexpr double kUpBusy = 80.0;  // % of the second the GS thread may work for a step up to be considered
  static bool Slow(const Second& s) { return s.frames < s.targetFps * 0.9; }
  static bool RenderBound(const Second& s) {
    const double frameMs = 1000.0 / (s.targetFps > 0 ? s.targetFps : 60.0);
    return s.gsBusy >= 95.0 || s.gpuFrameMs >= frameMs * 0.95 || s.swapMs >= 4.0;
  }
  // True when this second completes a window that asks for a lower resolution.
  bool Tick(const Second& s) {
    if (sinceUp_ >= 0 && sinceUp_ <= kRelapse) ++sinceUp_;
    if (cooldown_ > 0) {
      --cooldown_;
      if (recheck_ > 0) {
        --recheck_;
        if (fast && s.eligible && s.canStepDown && Severe(s)) {
          if (recheck_ == 0) {
            ++fastSteps_;
            Lower();
            return true;
          }
        } else {
          recheck_ = 0;
        }
      }
      return false;
    }
    if (!s.eligible) {  // (a pause, a movie at its own rate, turbo: the window starts again)
      n_ = bad_ = 0;
      sevBits_ = 0;
      collapseRun_ = 0;
      return false;
    }
    const bool b = s.canStepDown && Slow(s) && RenderBound(s);
    hist_[pos_] = b;
    pos_ = (pos_ + 1) % kWindow;
    if (n_ < kWindow) ++n_;
    bad_ = 0;
    for (int i = 0; i < n_; ++i) bad_ += hist_[i] ? 1 : 0;
    sevBits_ = ((sevBits_ << 1) | (s.canStepDown && Severe(s) ? 1u : 0u)) & ((1u << kFastWindow) - 1);
    collapseRun_ = s.canStepDown && Collapse(s) ? collapseRun_ + 1 : 0;
    int severe = 0;
    for (unsigned v = sevBits_; v; v &= v - 1) ++severe;
    const bool fastStep = fast && (severe >= kFastBad || collapseRun_ >= kCollapseRun);
    if (!fastStep && (n_ < kWindow || bad_ < kBad)) return false;
    if (fastStep) ++fastSteps_;
    Lower();
    return true;
  }
  // Step back up: after a step down of this guard, UpHold() seconds in a row (20, longer after a relapse) at >= 98 % of the target
  // frame rate (no dropped pictures) with the GS thread below kUpBusy and no blocking in Present. The GPU's frame time is not
  // asked: the timestamps span idle time and read about a whole frame at any scale. True when one level up is due. The caller
  // never goes above the user's level (the renderer caps it). Call every second, after Tick.
  bool TickUp(const Second& s) {
    if (lowered_ == 0 || !s.eligible) {
      upStreak_ = 0;
      return false;
    }
    const bool good = s.frames >= s.targetFps * 0.98 && s.gsBusy < kUpBusy && s.swapMs < 1.0;
    upStreak_ = good ? upStreak_ + 1 : 0;
    if (upStreak_ < upHold_) return false;
    --lowered_;
    Reset();
    cooldown_ = kUpSettle;  // (the targets are recreated; then a relapse is noticed at once)
    recheck_ = 0;
    sinceUp_ = 0;
    ++ups_;
    return true;
  }
  void NewRace() {  // another track or car: a relapse before it says nothing
    upHold_ = kUpHold;
    sinceUp_ = -1;
  }
  int UpHold() const { return upHold_; }
  int Steps() const { return steps_; }
  int FastSteps() const { return fastSteps_; }  // of Steps(), decided by the severe-stall rule
  int Ups() const { return ups_; }
  int Lowered() const { return lowered_; }
  int BadSeconds() const { return bad_; }

 private:
  void Reset() {
    for (bool& h : hist_) h = false;
    n_ = bad_ = pos_ = 0;
    sevBits_ = 0;
    collapseRun_ = 0;
    upStreak_ = 0;
  }
  void Lower() {
    Reset();
    if (sinceUp_ >= 0 && sinceUp_ <= kRelapse) upHold_ = upHold_ * 2 > kUpHoldMax ? kUpHoldMax : upHold_ * 2;
    sinceUp_ = -1;
    cooldown_ = kCooldown;
    recheck_ = kRecheck;
    ++steps_;
    ++lowered_;
  }
  int upHold_ = kUpHold, sinceUp_ = -1, recheck_ = 0;
  bool hist_[kWindow] = {};
  int pos_ = 0, n_ = 0, bad_ = 0, cooldown_ = 0, steps_ = 0, ups_ = 0, lowered_ = 0, upStreak_ = 0, fastSteps_ = 0;
  int collapseRun_ = 0;  // consecutive collapse seconds
  unsigned sevBits_ = 0;  // severe seconds, newest in bit 0 (kFastWindow bits)
};

}  // namespace dynres
