// smoothness.h: rolling frame-time statistics and a 0-100 smoothness score for the dev HUD (ADR 0042). Header only, no allocation:
// a fixed ring of present intervals, percentiles by nth_element on a member scratch array. Also the "is this a debug run" test over
// environment variable names (pure, so it is unit tested).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace smooth {

constexpr double kWindowS = 5.0;    // rolling window
constexpr int kCap = 2048;          // >= 240 Hz * 5 s with room to spare

struct Stats {
  int n = 0;                  // intervals in the window
  double fps = 0, simHz = 0;  // presents / sim ticks per second
  double avgMs = 0, p50Ms = 0, p99Ms = 0, maxMs = 0, low1Ms = 0;  // low1: mean of the worst 1 % intervals
  int over15 = 0, over20 = 0;  // intervals > 1.5x / 2x the target interval
  int lost = 0;                // sim ticks the pacer skipped in the window
  double jitter = 0;           // mean |interval - previous interval| / target
  int score = 100;             // 0..100
  char grade = 'A';
};

inline char GradeOf(int score) { return score >= 90 ? 'A' : score >= 80 ? 'B' : score >= 65 ? 'C' : score >= 50 ? 'D' : 'F'; }

// Opaque ARGB for a score: green (good) -> amber -> red (bad).
inline std::uint32_t GradeColor(int score) {
  const double t = std::clamp(score, 0, 100) / 100.0;  // 0 red .. 1 green
  const auto mix = [](int a, int b, double f) { return static_cast<std::uint32_t>(a + (b - a) * f + 0.5); };
  std::uint32_t r, g, b;
  if (t < 0.5) {  // red -> amber
    const double f = t / 0.5;
    r = mix(0xE0, 0xFF, f), g = mix(0x30, 0xB0, f), b = mix(0x30, 0x20, f);
  } else {  // amber -> green
    const double f = (t - 0.5) / 0.5;
    r = mix(0xFF, 0x4C, f), g = mix(0xB0, 0xD9, f), b = mix(0x20, 0x64, f);
  }
  return 0xFF000000u | (r << 16) | (g << 8) | b;
}

// The score from the figures already in `s` (n, p50/p99, low1, avg, over15/over20, lost, jitter) and the target interval.
inline int Score(const Stats& s, double targetMs) {
  if (s.n < 2 || s.p50Ms <= 0 || targetMs <= 0) return 100;
  double pen = 0;
  pen += std::clamp((s.p99Ms / s.p50Ms - 1.15) * 60.0, 0.0, 30.0);          // spread of the tail
  pen += std::clamp((s.avgMs / targetMs - 1.05) * 100.0, 0.0, 25.0);        // slower than the target rate
  // Spike-related penalties share one budget so a single hitch is not counted six times; several spikes still saturate it.
  // Lost ticks and over20 describe the same event, so only the larger of the two counts.
  double spike = 0;
  spike += std::clamp((s.low1Ms / std::max(s.avgMs, 1e-6) - 1.3) * 25.0, 0.0, 20.0);  // 1 % lows against the average
  spike += std::clamp((s.jitter - 0.05) * 60.0, 0.0, 25.0);                 // frame-to-frame alternation (uneven pacing)
  spike += std::min(20.0, s.over15 * 2.0);
  spike += std::max(std::min(25.0, s.over20 * 5.0), std::min(15.0, s.lost * 3.0));
  pen += std::min(40.0, spike);
  return std::clamp(static_cast<int>(std::lround(100.0 - pen)), 0, 100);
}

class Tracker {
 public:
  // One finished present at `nowS` (seconds, monotonic). tick: a new sim frame went out with it; lost: sim ticks skipped since the last call.
  void Push(double nowS, bool tick, unsigned lost = 0) {
    if (haveLast_) {
      const int i = head_ % kCap;
      t_[i] = nowS;
      ms_[i] = static_cast<float>((nowS - lastS_) * 1000.0);
      flags_[i] = static_cast<std::uint8_t>((tick ? 1 : 0));
      lost_[i] = static_cast<std::uint16_t>(std::min(lost, 65535u));
      ++head_;
    }
    lastS_ = nowS;
    haveLast_ = true;
  }

  // Statistics over the last kWindowS seconds before nowS; targetMs = ideal present interval (e.g. 8.34 at 120 fps).
  Stats Evaluate(double nowS, double targetMs) {
    Stats s;
    const int total = std::min(head_, kCap);
    int n = 0;
    double sum = 0;
    while (n < total) {  // newest first
      const int i = (head_ - 1 - n) % kCap;
      if (t_[i] < nowS - kWindowS) break;
      scratch_[n++] = ms_[i];
      sum += ms_[i];
      s.lost += lost_[i];
    }
    s.n = n;
    if (n == 0 || sum <= 0) return s;
    int ticks = 0;
    for (int k = 0; k < n; ++k) ticks += flags_[(head_ - 1 - k) % kCap];
    double dsum = 0;
    for (int k = 0; k + 1 < n; ++k) dsum += std::min(std::fabs(static_cast<double>(scratch_[k] - scratch_[k + 1])), 2.0 * targetMs);  // a hitch is not jitter
    s.jitter = n > 1 && targetMs > 0 ? dsum / (n - 1) / targetMs : 0;
    s.fps = 1000.0 * n / sum;
    s.simHz = 1000.0 * ticks / sum;
    s.avgMs = sum / n;
    for (int k = 0; k < n; ++k) {
      if (targetMs > 0 && scratch_[k] > 1.5 * targetMs) ++s.over15;  // (over15 includes the over20 ones)
      if (targetMs > 0 && scratch_[k] > 2.0 * targetMs) ++s.over20;
    }
    const auto nth = [&](double p) {  // nearest rank
      const int rank = std::clamp(static_cast<int>(std::ceil(p * n)), 1, n) - 1;
      std::nth_element(scratch_, scratch_ + rank, scratch_ + n);
      return static_cast<double>(scratch_[rank]);
    };
    s.p50Ms = nth(0.50);
    s.p99Ms = nth(0.99);
    // the worst 1 % (at least one interval): everything from the p99 rank up sits at the top of the array after nth_element
    const int worstFrom = std::clamp(static_cast<int>(std::ceil(0.99 * n)) - 1, 0, n - 1);
    double wsum = 0;
    for (int k = worstFrom; k < n; ++k) wsum += scratch_[k];
    s.low1Ms = wsum / (n - worstFrom);
    float mx = 0;
    for (int k = 0; k < n; ++k) mx = std::max(mx, scratch_[k]);
    s.maxMs = mx;
    s.score = Score(s, targetMs);
    s.grade = GradeOf(s.score);
    return s;
  }

 private:
  int head_ = 0;
  bool haveLast_ = false;
  double lastS_ = 0;
  double t_[kCap] = {};
  float ms_[kCap] = {};
  std::uint8_t flags_[kCap] = {};
  std::uint16_t lost_[kCap] = {};
  float scratch_[kCap] = {};
};

// Debug run = the game was started to write data in the background. True for HP2_TEST_*, the test-run harness's own marker, the
// frame-time / screenshot / dump / trace switches and every HP2_*_LOG switch.
inline bool IsDebugEnvName(std::string_view n) {
  if (n.substr(0, 4) != "HP2_") return false;
  if (n.substr(0, 9) == "HP2_TEST_") return true;
  if (n.size() > 8 && n.substr(n.size() - 4) == "_LOG") return true;
  static constexpr std::string_view kNames[] = {"HP2_DEV_RUN",     "HP2_FRAMETIMES", "HP2_PRESENT_SHOT", "HP2_SHOT_AT",   "HP2_DUMP_AT",
                                                 "HP2_DUMP_EVERY",  "HP2_TRACE_ENTRIES", "HP2_TEX_TRACE", "HP2_TEX_PROBE", "HP2_AUDIO_DUMP",
                                                 "HP2_SPU_DUMP",    "HP2_PAGE_HASH",  "HP2_SAMPLE"};
  for (std::string_view k : kNames)
    if (n == k) return true;
  return false;
}

// Scans a block of "NAME=value\0NAME=value\0\0" (GetEnvironmentStringsA layout).
inline bool AnyDebugEnv(const char* block) {
  for (const char* p = block; p && *p; p += std::strlen(p) + 1) {
    const char* eq = std::strchr(p + 1, '=');  // (+1: hidden "=C:" entries start with '=')
    if (eq && IsDebugEnvName(std::string_view(p, static_cast<std::size_t>(eq - p)))) return true;
  }
  return false;
}

}  // namespace smooth
