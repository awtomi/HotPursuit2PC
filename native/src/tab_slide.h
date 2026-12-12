// The F1 tab strip's sliding underline (ADR 0037 A): an eased 160 ms slide to the newly selected tab; with reduce_motion it snaps at
// once. Pure code (no drawing, no clock): the caller passes the time in milliseconds.
#pragma once
#include "startup_card.h"

namespace tabslide {

inline constexpr double kSlideMs = 160.0;

class Underline {
 public:
  void Reset() { init_ = false; }
  // The underline's left edge for `target` at `nowMs`. The first call, and every call with reduceMotion, snap to the target.
  float Pos(float target, double nowMs, bool reduceMotion) {
    if (!init_ || reduceMotion) {
      from_ = to_ = target;
      t0_ = nowMs;
      init_ = true;
      return target;
    }
    if (target != to_) {  // a new tab: start from where the underline is now (no jump when changed mid-slide)
      from_ = Current(nowMs);
      to_ = target;
      t0_ = nowMs;
    }
    return Current(nowMs);
  }
  bool Moving(double nowMs) const { return init_ && from_ != to_ && nowMs - t0_ < kSlideMs; }

 private:
  float Current(double nowMs) const { return from_ + (to_ - from_) * startupcard::EaseOutCubic((nowMs - t0_) / kSlideMs); }
  float from_ = 0, to_ = 0;
  double t0_ = 0;
  bool init_ = false;
};

}  // namespace tabslide
