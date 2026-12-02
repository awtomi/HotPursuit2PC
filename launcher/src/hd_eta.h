// The HD generation's live "Estimated time left" (v0.5.5 D): pure logic, no GUI, no i18n calls.
// Fed with hp2-texup's `plan` / `work` lines (native/src/hd_progress.h parses them). Two throughputs, in input pixels a second:
// fast (textures made on the CPU: glyph, few-colour, flat, tiny, Lanczos) and tool (sent to Real-ESRGAN), each an EMA that starts at
// a prior from hd_estimate.h and is recalibrated when the tool falls back to the Safe device (safe_mode 0 -> 1).
// The shown countdown only falls: it drops halfway to a lower estimate at once, slows down (never below 1/4 speed) when the estimate
// is higher, never reaches 0 while work remains, and between updates it just counts down with the elapsed time. A recalibration
// (safe mode) is the one moment it may jump up.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>

#include "hd_estimate.h"
#include "hd_progress.h"

namespace hdeta {

// Input megapixels a second of the CPU classes at Maximum (a rough constant: the estimate is dominated by the tool's share).
constexpr double kFastInputMpxPerSec = 12.0;

struct Priors {
  double fastPxPerSec = 0, toolNativePxPerSec = 0, toolSafePxPerSec = 0;
};

// hd_estimate.h's rates (output Mpx/s, Maximum) x the usage preset's factor, per INPUT pixel (/ scale^2).
inline Priors MakePriors(int usageIndex, unsigned scale) {
  const int u = std::clamp(usageIndex, 0, 5);
  const double s2 = static_cast<double>(std::max(1u, scale)) * std::max(1u, scale);
  const double f = hdest::kUsageFactor[u];
  Priors p;
  p.fastPxPerSec = kFastInputMpxPerSec * 1.0e6 * f;
  p.toolNativePxPerSec = hdest::kNativeMpxPerSec * 1.0e6 * f / s2;
  p.toolSafePxPerSec = hdest::kD3d12MpxPerSec * 1.0e6 * f / s2;
  return p;
}

class Tracker {
 public:
  void Reset(const Priors& p) {
    *this = Tracker();
    priors_ = p;
    fastRate_ = p.fastPxPerSec;
    toolRate_ = p.toolNativePxPerSec;
  }
  bool HasPlan() const { return hasPlan_; }

  void SetPlan(const hdprogress::Plan& plan, double now) {
    plan_ = plan;
    hasPlan_ = true;
    work_ = {};
    fastAt_ = toolAt_ = lastNow_ = now;
    Recompute(now, true);
  }

  void Update(const hdprogress::Work& w, double now) {
    if (!hasPlan_) return;
    bool recalibrated = false;
    if (w.safeMode != work_.safeMode) {  // the tool moved to / from the Safe device: its old rate says nothing about the new one
      toolRate_ = w.safeMode ? priors_.toolSafePxPerSec : priors_.toolNativePxPerSec;
      recalibrated = true;
    }
    Sample(w.fastPxDone, work_.fastPxDone, fastAt_, now, priors_.fastPxPerSec, fastRate_);
    Sample(w.toolPxDone, work_.toolPxDone, toolAt_, now, w.safeMode ? priors_.toolSafePxPerSec : priors_.toolNativePxPerSec, toolRate_);
    work_ = w;
    lastNow_ = now;
    Recompute(now, recalibrated);
  }

  // A hp2-texup output line: true when it was a plan or work line (the caller keeps it out of its error message and its log).
  bool Feed(std::string_view line, double now) {
    hdprogress::Plan p;
    hdprogress::Work w;
    if (hdprogress::ParsePlan(line, p)) {
      SetPlan(p, now);
      return true;
    }
    if (hdprogress::ParseWork(line, w)) {
      Update(w, now);
      return true;
    }
    return false;
  }

  // Seconds left, -1 when there is no plan or the plan has nothing to make.
  double Remaining(double now) const {
    if (!hasPlan_ || (plan_.fastPx == 0 && plan_.toolPx == 0)) return -1.0;
    if (RemainingPx(true) + RemainingPx(false) <= 0.0) return 0.0;
    const double v = shown_ - rate_ * std::max(0.0, now - shownAt_);
    return std::max(v, kFloor);
  }

  double FastRate() const { return fastRate_; }
  double ToolRate() const { return toolRate_; }

 private:
  static constexpr double kFloor = 1.0;    // never 0 while work remains
  static constexpr double kAlpha = 0.3;
  static constexpr double kClamp = 20.0;   // one sample is kept within [prior/20, prior*20]

  double RemainingPx(bool fast) const {
    const std::uint64_t total = fast ? plan_.fastPx : plan_.toolPx, done = fast ? work_.fastPxDone : work_.toolPxDone;
    return total > done ? static_cast<double>(total - done) : 0.0;
  }
  // Each class is timed from its own last advance: a burst after a quiet stretch is that many pixels over the whole stretch.
  static void Sample(std::uint64_t done, std::uint64_t before, double& at, double now, double prior, double& rate) {
    if (done <= before) return;
    const double dt = now - at;
    at = now;
    if (dt <= 1e-3 || prior <= 0.0) return;
    const double r = std::clamp(static_cast<double>(done - before) / dt, prior / kClamp, prior * kClamp);
    rate = kAlpha * r + (1.0 - kAlpha) * rate;
  }
  void Recompute(double now, bool jump) {
    const double fastPx = RemainingPx(true), toolPx = RemainingPx(false);
    const double raw = (fastPx > 0 && fastRate_ > 0 ? fastPx / fastRate_ : 0.0) + (toolPx > 0 && toolRate_ > 0 ? toolPx / toolRate_ : 0.0);
    const bool first = !haveShown_;
    const double cur = haveShown_ ? std::max(shown_ - rate_ * std::max(0.0, now - shownAt_), kFloor) : raw;
    if (first || jump) {
      shown_ = raw;
      rate_ = 1.0;
    } else if (raw <= cur) {
      shown_ = cur - 0.5 * (cur - raw);
      rate_ = 1.0;
    } else {
      shown_ = cur;  // higher estimate: count down slower instead of going up
      rate_ = std::clamp(cur / raw, 0.25, 1.0);
    }
    shownAt_ = now;
    haveShown_ = true;
  }

  Priors priors_;
  hdprogress::Plan plan_;
  hdprogress::Work work_;
  bool hasPlan_ = false, haveShown_ = false;
  double fastRate_ = 0, toolRate_ = 0, fastAt_ = 0, toolAt_ = 0, lastNow_ = 0;
  double shown_ = 0, shownAt_ = 0, rate_ = 1.0;
};

}  // namespace hdeta
