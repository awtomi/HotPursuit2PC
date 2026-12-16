// Frame pacing core (pure, header only, no windows.h): exact NTSC tick deadlines, present plan, fallback guard, percentiles.
// One game tick = 1001/60000 s (59.94 Hz). Deadlines are computed from the start stamp and the tick index, never accumulated,
// so they cannot drift.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pacing {

// start + floor(n * qpf * 1001 / 60000), exact: n = q * 60000 + r, so the quotient part is an integer product.
inline std::uint64_t TickDeadline(std::uint64_t start, std::uint64_t n, std::uint64_t qpf) {
  const std::uint64_t q = n / 60000u, r = n % 60000u;
  return start + q * qpf * 1001u + r * qpf * 1001u / 60000u;
}

struct Next {
  std::uint64_t deadline = 0;   // stamp to wait for (<= now when the loop is behind)
  std::uint64_t ticksLost = 0;  // whole ticks skipped by a resync (0 when within the allowed debt)
};

// Returns the deadline of tick n, then advances n by one. When now is more than maxDebtTicks past that deadline the grid
// is kept (same start) but n jumps over the late ticks: n += ticksLost, the returned deadline is the one of the resynced tick
// (at most one tick before now), and the following call continues from there.
inline Next NextDeadline(std::uint64_t start, std::uint64_t& n, std::uint64_t now, std::uint64_t qpf, std::uint64_t maxDebtTicks = 4) {
  Next out;
  out.deadline = TickDeadline(start, n, qpf);
  const std::uint64_t tick = std::max<std::uint64_t>(qpf * 1001u / 60000u, 1u);
  if (now > out.deadline && (now - out.deadline) > maxDebtTicks * tick) {
    out.ticksLost = (now - out.deadline) / tick;
    n += out.ticksLost;
    out.deadline = TickDeadline(start, n, qpf);
    while (out.deadline > now && n > 0) {  // rounding guard: never return a deadline in the future after a resync
      --n;
      --out.ticksLost;
      out.deadline = TickDeadline(start, n, qpf);
    }
  }
  ++n;
  return out;
}

// Integer k >= 1 with refresh = k * presentHz within 0.5 %, else 0.
inline int SyncIntervalFor(double refreshHz, double presentHz) {
  if (refreshHz <= 0.0 || presentHz <= 0.0) return 0;
  for (int k = 1; k <= 8; ++k)
    if (std::fabs(refreshHz / (static_cast<double>(k) * presentHz) - 1.0) <= 0.005) return k;
  return 0;
}

// Present mode override (HP2_PRESENT_MODE): auto decides by refresh rate, vsync / tearing force one for diagnosis.
enum class PresentMode { Auto, Vsync, Tearing };

// Vsync on: use Present(0, ALLOW_TEARING) paced by the deadline grid instead of Present(n, 0)? Yes (ADR 0038 addendum 2) when
//  - the display is very fast (>= 240 Hz; EnumDisplaySettings reports the refresh as an integer, so 239.76 reads as 239), where a
//    vsync interval of the 59.94 / 119.88 Hz grid slips a slot every few seconds, or
//  - the refresh is NOT an accepted multiple of presentHz (144, 165, 100, 75 Hz ...): a vsync interval would beat 144 against 59.94
//    unevenly; with a variable-refresh display (ALLOW_TEARING implies the flip model that VRR needs) our own grid is the cadence.
// Never without swap chain support; vsync off already presents with tearing. presentHz = the rate the plan presents at.
inline bool UseTearingPresent(double refreshHz, bool tearingSupported, bool vsync, PresentMode mode = PresentMode::Auto,
                              double presentHz = 60000.0 / 1001.0) {
  if (!tearingSupported || !vsync) return false;
  if (mode == PresentMode::Vsync) return false;
  if (mode == PresentMode::Tearing) return true;
  if (refreshHz >= 239.0) return true;
  return refreshHz > 0.0 && SyncIntervalFor(refreshHz, presentHz) == 0;
}

// Presentation multiples (ADR 0038 addendum 3): the same GS frame is presented n = 1..6 times per 59.94 Hz tick; the game speed stays 60.
constexpr double kTickHz = 60000.0 / 1001.0;
constexpr int kMaxPresents = 6;
constexpr int kAutoMode = 6;    // fpsMode 6 = Auto-match
constexpr int kDefaultCapN = 4;  // [graphics] present_cap_n
// EnumDisplaySettings reports the refresh truncated to an integer (119.88 -> 119, 359.64 -> 359): the rules below allow for one Hz.
constexpr double kRefreshSlackHz = 1.0;

// fpsMode (0 = 30, 1 = 60, 2 = 120, 3 = 180, 4 = 240, 5 = 360, 6 = Auto) -> n; 0 for Auto (chosen by AutoMultiple).
inline int ModeMultiple(int mode) {
  static const int kN[] = {1, 1, 2, 3, 4, 6};
  return mode < 0 ? 1 : mode >= kAutoMode ? 0 : kN[mode];
}
// Feasible by refresh alone: n presents per tick need a refresh of at least n * 59.94 Hz (0.5 % margin).
inline bool RefreshFits(double refreshHz, int n) { return refreshHz > 0.0 && refreshHz + kRefreshSlackHz >= n * kTickHz * 0.995; }
// Auto-match: the largest n in 2..min(cap, 6) with n * 59.94 <= refresh * 1.005, else 1 (the plain 60 plan).
inline int AutoMultiple(double refreshHz, int cap) {
  int best = 1;
  for (int n = 2; n <= std::min(cap, kMaxPresents); ++n)
    if (refreshHz > 0.0 && n * kTickHz <= (refreshHz + kRefreshSlackHz) * 1.005) best = n;
  return best;
}
inline const char* RefreshTooLowReason(int n) {
  static const char* const kText[] = {"", "", "refresh rate too low for 2x", "refresh rate too low for 3x", "refresh rate too low for 4x",
                                      "refresh rate too low for 5x", "refresh rate too low for 6x"};
  return kText[std::clamp(n, 0, kMaxPresents)];
}
inline const char* NotMultipleReason(int n) {
  static const char* const kText[] = {"", "", "refresh rate is not a multiple of 119.88 Hz", "refresh rate is not a multiple of 179.82 Hz",
                                      "refresh rate is not a multiple of 239.76 Hz", "refresh rate is not a multiple of 299.70 Hz",
                                      "refresh rate is not a multiple of 359.64 Hz"};
  return kText[std::clamp(n, 0, kMaxPresents)];
}

struct Inputs {
  int fpsMode = 1;  // 0 = 30, 1 = 60, 2 = 120, 3 = 180, 4 = 240, 5 = 360 (experimental multiples), 6 = Auto-match
  int presentCap = kDefaultCapN;  // Auto-match never picks more than this (1..6)
  bool vsync = true;
  double refreshHz = 60.0;
  bool tearing = false;  // the swap chain supports ALLOW_TEARING
  bool movie = false;
  bool turbo = false;
  bool reduceMotion = false;
  bool hook = false;  // a Present hook (overlay) was seen: 120 falls back to 60 (ADR 0038)
  bool latchedFallback = false;
  int capN = 0;  // StepGuard::Cap(): best known sustainable multiple (< 2 = none); the plan never exceeds it (ADR 0038 addendum 4)
  PresentMode presentMode = PresentMode::Auto;  // HP2_PRESENT_MODE
};

struct Plan {
  int presentsPerTick = 1;  // presents per 59.94 Hz game tick (1..6, the same frame); 30 mode: the caller runs every second tick
  int requestedN = 1;       // the multiple asked for (Auto: the one it chose, after the guard's step-down cap) before any fallback
  int ceilingN = 1;         // the multiple the mode / display allow before the guard's cap (the user's ceiling)
  int steppedFrom = 0;      // > 0: the guard's cap lowered the plan from this multiple
  int syncInterval = 0;     // IDXGISwapChain::Present interval (0 = no vsync)
  bool allowTearing = false;
  bool tearingPresent = false;  // vsync on, but Present(0, ALLOW_TEARING) paced by our own grid (UseTearingPresent)
  const char* reason = "";  // why the multiple fell back to 60, or "" when nothing changed
};

inline Plan Decide(const Inputs& in) {
  Plan p;
  const int mode = in.fpsMode < 0 ? 1 : in.fpsMode > kAutoMode ? kAutoMode : in.fpsMode;
  int n = mode == kAutoMode ? AutoMultiple(in.refreshHz, in.presentCap) : ModeMultiple(mode);
  p.ceilingN = n;
  if (n >= 2 && in.capN >= 2 && in.capN < n) {
    p.steppedFrom = n;
    n = in.capN;
  }
  p.requestedN = n;
  double hz = mode == 0 ? kTickHz / 2.0 : kTickHz * n;
  const bool tearingPath = in.tearing && in.presentMode != PresentMode::Vsync;  // the swap chain can present with tearing (VRR flip model)
  if (n >= 2) {
    const char* why = in.latchedFallback ? "fallback latched (frame pacing was bad)"
                      : in.movie         ? "movie playing"
                      : in.turbo         ? "turbo"
                      : in.reduceMotion  ? "reduce motion"
                      : in.hook          ? "present hook"
                      : (in.vsync && !RefreshFits(in.refreshHz, n)) ? RefreshTooLowReason(n)
                      : (in.vsync && SyncIntervalFor(in.refreshHz, hz) == 0 && !tearingPath) ? NotMultipleReason(n)
                      : (!in.vsync && !in.tearing) ? "vsync off without tearing support"
                                                   : nullptr;
    if (why) {
      n = 1;
      hz = kTickHz;
      p.reason = why;
    }
  }
  p.presentsPerTick = n;
  if (in.vsync && UseTearingPresent(in.refreshHz, in.tearing, true, in.presentMode, hz)) {
    p.tearingPresent = true;
    p.syncInterval = 0;
    p.allowTearing = true;
  } else if (in.vsync) {
    const int k = SyncIntervalFor(in.refreshHz, hz);
    p.syncInterval = k > 0 ? k : 1;
    p.allowTearing = false;
  } else {
    p.syncInterval = 0;
    p.allowTearing = in.tearing;
  }
  return p;
}

// start + period * i / n: the i-th of n evenly spaced presents inside a tick.
inline std::uint64_t SubDeadline(std::uint64_t tickStart, std::uint64_t period, std::uint64_t i, std::uint64_t n) {
  return n == 0 ? tickStart : tickStart + period * i / n;
}

// An intermediate (duplicate) present is late by more than one slot (period / n) when `now` is past its deadline plus that slot: its
// picture is already followed by the next present's, so showing it would only queue an extra frame. Only intermediates are skipped,
// never the tick's real frame (the caller presents that one whenever a new game frame arrives).
inline bool SubIsLate(std::uint64_t now, std::uint64_t due, std::uint64_t period, std::uint64_t n) {
  return n != 0 && now > due + period / n;
}

// Fallback guard for the multiple plans (n >= 2; expected = n * 59.94 presents/s), fed once per second. Invariant (ADR 0038): the GS frame is drawn ONCE per 59.94 Hz tick and only the
// presenter pass is repeated, so the GPU work per tick is gsMs + presentsPerTick * prMs and must fit the TICK (16.68 ms) with margin
// (kGpuTickShare); it is NOT required to fit half a tick. A second is bad when a real miss is seen: presents/s below 90 % of the
// target, a slow Present call, >= 2 ticks lost by the pacing grid, or GPU work above the tick share corroborated by presents/s < 97 % of
// the target or >= 1 tick lost (the span is a begin-to-end timestamp interval with idle gaps: alone it is not a miss). Latches when 5 of the last 10
// seconds were bad. A latch is lifted after `retryAfterSec` calm seconds at 60 (doubled at every new latch, up to 600 s), so a GPU
// that truly cannot keep up is retried rarely and a one-off hiccup does not cost the whole session.
constexpr double kGpuTickShare = 0.85;
constexpr double kTickMs = 1001.0 / 60.0;
class FallbackGuard {
 public:
  static bool IsBad(double presentsPerSec, double expected, double swapMs, double gpuTickMs, std::uint64_t ticksLost) {
    return presentsPerSec < 0.9 * expected || swapMs >= 4.0 || ticksLost >= 2 || GpuSpanMiss(presentsPerSec, expected, gpuTickMs, ticksLost);
  }
  // The GPU timestamp span (begin to end, idle gaps included) is only a miss when corroborated by a real one: presents/s < 97 % of the target or a lost tick.
  static bool GpuSpanMiss(double presentsPerSec, double expected, double gpuTickMs, std::uint64_t ticksLost) {
    return gpuTickMs >= kGpuTickShare * kTickMs && (presentsPerSec < 0.97 * expected || ticksLost >= 1);
  }
  bool Tick(double presentsPerSec, double expected, double swapMs, double gpuTickMs, std::uint64_t ticksLost = 0) {
    const bool bad = IsBad(presentsPerSec, expected, swapMs, gpuTickMs, ticksLost);
    m_ring[m_pos] = bad;
    m_pos = (m_pos + 1) % 10;
    if (m_filled < 10) ++m_filled;
    int n = 0;
    for (int i = 0; i < m_filled; ++i) n += m_ring[i] ? 1 : 0;
    if (n >= 5 && !m_latched) {
      m_latched = true;
      m_waited = 0;
    }
    return m_latched;
  }
  // Call once per second while the plan is at 60 because of the latch; true when the latch was just lifted (history cleared).
  bool Wait() {
    if (!m_latched) return false;
    if (++m_waited < m_retry) return false;
    m_latched = false;
    for (bool& b : m_ring) b = false;
    m_pos = m_filled = 0;
    m_retry = std::min(m_retry * 2, 600);
    return true;
  }
  bool Latched() const { return m_latched; }
  int RetryAfter() const { return m_retry; }

 private:
  bool m_ring[10] = {};
  int m_pos = 0, m_filled = 0;
  bool m_latched = false;
  int m_waited = 0, m_retry = 60;
};

// Stepwise ladder (ADR 0038 addendum 4). 5x is skipped unless the user ceiling itself is 5 (Auto on a ~300 Hz panel).
inline int LadderDown(int n, int ceiling) { return std::max(n - 1 == 5 && ceiling != 5 ? 4 : n - 1, 1); }
inline int LadderUp(int n, int ceiling) { return n + 1 == 5 && ceiling != 5 ? 6 : n + 1; }
// Predicted GPU work per tick at multiple n from one calm window (one GS frame + n presenter passes) must keep the 85 % margin.
inline bool PredictFits(double gsMs, double prMs, int n) { return gsMs + prMs > 0.0 && gsMs + n * prMs < kGpuTickShare * kTickMs; }

struct GuardEvent {
  enum Kind { None, StepDown, Latch, Climb, Unlatch } kind = None;
  int from = 1, to = 1;
  int retryAfter = 0;  // StepDown / Latch: calm seconds before `from` is probed again (doubles per failed probe, cap 600)
};

// Per-multiple guard, fed once per second while the plan is n >= 2 (Tick) or latched at 60 (Wait). A bad-second window (5 of the last
// 10, same criteria as FallbackGuard) at n >= 3 steps down to the next lower multiple (6 -> 4 -> 3 -> 2), clears the window and starts
// a cool-down; at n == 2 it latches to 60. Cap() is the best known sustainable multiple (starts unbounded, lowered by trips). Climb
// back: after `retry[n+1]` consecutive calm seconds (60 s at first) AND a predicted gsMs + (n+1) * prMs under 85 % of the tick, probe
// n+1 once (never above the ceiling = the user's mode / the display). A probe that trips again doubles that multiple's wait (cap 600 s).
class StepGuard {
 public:
  GuardEvent Tick(int n, double presentsPerSec, double expected, double swapMs, double gpuTickMs, std::uint64_t ticksLost, double gsMs, double prMs,
                  int ceiling) {
    GuardEvent ev;
    if (n < 2 || n > kMaxPresents || m_latched) return ev;
    m_cur = n;
    const bool bad = FallbackGuard::IsBad(presentsPerSec, expected, swapMs, gpuTickMs, ticksLost);
    m_ring[m_pos] = bad;
    m_pos = (m_pos + 1) % 10;
    if (m_filled < 10) ++m_filled;
    int count = 0;
    for (int i = 0; i < m_filled; ++i) count += m_ring[i] ? 1 : 0;
    if (count >= 5) {
      if (m_probing[n]) m_retry[n] = std::min(m_retry[n] * 2, 600);
      m_probing[n] = false;
      ClearWindow();
      ev.from = n;
      ev.retryAfter = m_retry[n];
      if (n >= 3) {
        m_cur = LadderDown(n, ceiling);
        ev.kind = GuardEvent::StepDown;
      } else {
        m_cur = 1;
        m_latched = true;
        ev.kind = GuardEvent::Latch;
      }
      ev.to = m_cur;
      return ev;
    }
    if (bad) {
      m_calm = 0;
      return ev;
    }
    ++m_calm;
    if (m_calm >= 10) m_probing[n] = false;  // the probe survived a whole window
    const int nxt = LadderUp(n, ceiling);
    if (n < ceiling && nxt <= ceiling && m_calm >= m_retry[nxt] && PredictFits(gsMs, prMs, nxt)) {
      m_cur = nxt;
      m_probing[nxt] = true;
      ClearWindow();
      ev.kind = GuardEvent::Climb;
      ev.from = n;
      ev.to = nxt;
      ev.retryAfter = m_retry[nxt];
    }
    return ev;
  }
  // Once per second while latched at 60 (plan 60 because of the latch).
  GuardEvent Wait() {
    GuardEvent ev;
    if (!m_latched || ++m_calm < m_retry[2]) return ev;
    m_latched = false;
    m_cur = 2;
    m_probing[2] = true;
    ClearWindow();
    ev.kind = GuardEvent::Unlatch;
    ev.from = 1;
    ev.to = 2;
    ev.retryAfter = m_retry[2];
    return ev;
  }
  bool Latched() const { return m_latched; }
  int Cap() const { return m_latched ? 1 : m_cur; }  // best known sustainable multiple (kMaxPresents = unbounded)
  int RetryAfter(int n) const { return m_retry[std::clamp(n, 0, kMaxPresents)]; }
  int Calm() const { return m_calm; }

 private:
  void ClearWindow() {
    for (bool& b : m_ring) b = false;
    m_pos = m_filled = 0;
    m_calm = 0;
  }
  bool m_ring[10] = {};
  int m_pos = 0, m_filled = 0, m_calm = 0, m_cur = kMaxPresents;
  bool m_latched = false;
  bool m_probing[kMaxPresents + 1] = {};
  int m_retry[kMaxPresents + 1] = {60, 60, 60, 60, 60, 60, 60};
};

enum class Phase { Boot, Menu, PreRace, RaceStart, MidRace };

// secondsInRace < 0 = in a race but still loading / counting down (PreRace); RaceStart = first 10 s of racing.
inline Phase Classify(bool menuSeen, bool inRace, double secondsInRace) {
  if (!inRace) return menuSeen ? Phase::Menu : Phase::Boot;
  if (secondsInRace < 0.0) return Phase::PreRace;
  return secondsInRace < 10.0 ? Phase::RaceStart : Phase::MidRace;
}

struct Pct {
  float p50 = 0, p95 = 0, p99 = 0, max = 0;
};

// Nearest-rank percentiles; sorts v in place.
inline Pct Percentiles(std::vector<float>& v) {
  Pct r;
  if (v.empty()) return r;
  std::sort(v.begin(), v.end());
  const auto at = [&](double p) {
    const std::size_t rank = static_cast<std::size_t>(std::ceil(p * static_cast<double>(v.size())));
    return v[std::min(std::max<std::size_t>(rank, 1), v.size()) - 1];
  };
  r.p50 = at(0.50);
  r.p95 = at(0.95);
  r.p99 = at(0.99);
  r.max = v.back();
  return r;
}

// Wake-up margin (microseconds) from observed lateness: clamp(p99 + 50, 100, 1000); 300 without samples.
inline std::int64_t AdaptiveMarginUs(const float* lateUs, int n) {
  if (!lateUs || n <= 0) return 300;
  std::vector<float> v(lateUs, lateUs + n);
  const Pct p = Percentiles(v);
  return std::clamp<std::int64_t>(static_cast<std::int64_t>(p.p99) + 50, 100, 1000);
}

}  // namespace pacing
