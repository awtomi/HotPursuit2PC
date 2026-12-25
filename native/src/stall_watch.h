// What the watcher of test builds does with the GS thread's step mark (report 53): it wakes every kWatchPeriodMs and tells when
// that mark has stood still for kGsHeldMs or more, or when the watcher itself woke that late. One record per stall, made when it
// ends. Pure (tests/test_stall_record.cpp): the thread and its Windows calls are in main.cpp.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "stall_record.h"

namespace stall {

inline constexpr double kWatchPeriodMs = 10.0;
inline constexpr double kGsHeldMs = 50.0;
inline constexpr std::size_t kThreadCount = static_cast<std::size_t>(Thread::Count);

struct Sample {  // one wake-up
  std::uint64_t mark = 0;
  double ms = 0;                              // wall clock
  std::uint64_t cpu[kThreadCount] = {};       // cycles each thread has run so far (by Thread)
  std::uint32_t faults = 0;                   // page faults of the process so far
  Site game = Site::Count, window = Site::Count;  // the waits the other two threads are in now
};

struct Held {
  bool still = false;  // the mark was seen standing still; false: it had moved by the time the late watcher woke
  Site step = Site::Count, game = Site::Count, window = Site::Count;
  double ms = 0, lateMs = 0;  // from the first sight of the mark to the first sight of the next one; the watcher's longest oversleep
  std::uint64_t moves = 0;    // marks made between those two sights
  std::uint64_t cpu[kThreadCount] = {};
  std::uint32_t faults = 0;
};

class Watch {
 public:
  // True: a stall has just ended and `out` holds it. Times are good to about one period.
  bool Wake(const Sample& s, Held* out) {
    if (!have_) {
      have_ = true;
      base_ = s;
      lastMs_ = s.ms;
      return false;
    }
    lateMs_ = std::max(lateMs_, s.ms - lastMs_ - kWatchPeriodMs);
    lastMs_ = s.ms;
    if (s.mark == base_.mark) {
      if (!still_ && s.ms - base_.ms >= kGsHeldMs) {
        still_ = true;
        game_ = s.game;  // (what the others are in while it goes on)
        window_ = s.window;
      }
      return false;
    }
    const bool report = still_ || lateMs_ >= kGsHeldMs;
    if (report) {
      out->still = still_;
      out->step = MarkSite(base_.mark);
      out->game = still_ ? game_ : s.game;
      out->window = still_ ? window_ : s.window;
      out->ms = s.ms - base_.ms;
      out->lateMs = lateMs_;
      out->moves = MarkMoves(s.mark) - MarkMoves(base_.mark);
      for (std::size_t i = 0; i < kThreadCount; ++i) out->cpu[i] = s.cpu[i] - base_.cpu[i];
      out->faults = s.faults - base_.faults;
    }
    base_ = s;
    still_ = false;
    lateMs_ = 0;
    return report;
  }

 private:
  Sample base_;  // the first sight of the mark that stands now
  double lastMs_ = 0, lateMs_ = 0;
  bool have_ = false, still_ = false;
  Site game_ = Site::Count, window_ = Site::Count;
};

// "GSHOLD ..." (not "STALL": tools/selftest_stats.py counts those lines).
inline std::string Describe(const Held& h, double msPerCycle) {
  char text[400];
  std::snprintf(text, sizeof text,
                "GSHOLD %.0f ms, %s '%s' (%llu marks on) | CPU ms: gs %.1f, window %.1f, game %.1f | page faults %u (whole process, soft and hard)"
                " | watcher late %.0f ms | game in: %s; window in: %s%s",
                h.ms, h.still ? "GS thread stood at" : "watcher woke late, GS step last seen", NameOf(h.step),
                static_cast<unsigned long long>(h.moves), static_cast<double>(h.cpu[static_cast<std::size_t>(Thread::Gs)]) * msPerCycle,
                static_cast<double>(h.cpu[static_cast<std::size_t>(Thread::Window)]) * msPerCycle,
                static_cast<double>(h.cpu[static_cast<std::size_t>(Thread::Game)]) * msPerCycle, static_cast<unsigned>(h.faults), h.lateMs,
                NameOf(h.game), NameOf(h.window), h.still ? "" : " (both read after it)");
  return text;
}

}  // namespace stall
