// pacing.h: exact tick deadlines, resync, present plan matrix, sync interval, fallback guard, percentiles, phases, margin.
#include "pacing.h"

#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      ++g_fail;                                                        \
    }                                                                  \
  } while (0)

using namespace pacing;

int main() {
  // TickDeadline exact: 60000 ticks = 1001 s
  CHECK(TickDeadline(0, 60000, 10000000) == 1001ull * 10000000);
  CHECK(TickDeadline(5, 1000000, 10000000) == 5 + 1000000ull * 10000000 * 1001 / 60000);
  CHECK(TickDeadline(0, 1000000, 3000000) == 1000000ull * 3000000 * 1001 / 60000);
  CHECK(TickDeadline(7, 0, 3000000) == 7);
  for (std::uint64_t n : {1ull, 59999ull, 123457ull}) CHECK(TickDeadline(0, n, 3000000) == n * 3000000ull * 1001 / 60000);

  // NextDeadline
  {
    const std::uint64_t qpf = 10000000, tick = qpf * 1001 / 60000;  // 166833
    std::uint64_t n = 10;
    Next x = NextDeadline(100, n, TickDeadline(100, 10, qpf) + tick, qpf);  // 1 tick late
    CHECK(x.ticksLost == 0 && n == 11 && x.deadline == TickDeadline(100, 10, qpf));
    n = 10;
    x = NextDeadline(100, n, TickDeadline(100, 10, qpf) + 3 * tick, qpf);  // 3 ticks late: within debt
    CHECK(x.ticksLost == 0 && n == 11);
    n = 10;
    const std::uint64_t now = TickDeadline(100, 10, qpf) + 10 * tick;  // 10 ticks late: resync
    x = NextDeadline(100, n, now, qpf);
    CHECK(x.ticksLost >= 9 && x.ticksLost <= 10 && x.deadline <= now && now - x.deadline <= tick && n == 10 + x.ticksLost + 1);
    CHECK(x.deadline == TickDeadline(100, n - 1, qpf));
    n = 10;
    x = NextDeadline(100, n, 0, qpf);  // early
    CHECK(x.ticksLost == 0 && n == 11);
  }

  // SyncIntervalFor
  CHECK(SyncIntervalFor(60, 119.88) == 0);
  CHECK(SyncIntervalFor(119.88, 119.88) == 1);
  CHECK(SyncIntervalFor(239.76, 119.88) == 2);
  CHECK(SyncIntervalFor(144, 119.88) == 0);
  CHECK(SyncIntervalFor(60, 59.94) == 1);
  CHECK(SyncIntervalFor(120, 59.94) == 2);
  CHECK(SyncIntervalFor(0, 59.94) == 0);

  // Decide
  {
    Inputs in;
    in.fpsMode = 2, in.vsync = true, in.refreshHz = 119.88;
    Plan p = Decide(in);
    CHECK(p.presentsPerTick == 2 && p.syncInterval == 1 && !p.allowTearing && *p.reason == 0);
    in.refreshHz = 239.76;
    CHECK(Decide(in).syncInterval == 2 && Decide(in).presentsPerTick == 2);
    in.refreshHz = 60;
    p = Decide(in);
    CHECK(p.presentsPerTick == 1 && p.syncInterval == 1 && *p.reason != 0);
    in.refreshHz = 144;  // tearing unsupported: vsync cadence, 120 falls to 60
    CHECK(Decide(in).presentsPerTick == 1 && !Decide(in).tearingPresent && *Decide(in).reason != 0);
    in.vsync = false, in.tearing = false, in.refreshHz = 144;
    CHECK(Decide(in).presentsPerTick == 1 && *Decide(in).reason != 0);
    in.tearing = true;
    p = Decide(in);
    CHECK(p.presentsPerTick == 2 && p.syncInterval == 0 && p.allowTearing);
    for (int i = 0; i < 5; ++i) {
      Inputs j = in;
      (i == 0 ? j.movie : i == 1 ? j.turbo : i == 2 ? j.reduceMotion : i == 3 ? j.hook : j.latchedFallback) = true;
      CHECK(Decide(j).presentsPerTick == 1 && *Decide(j).reason != 0);
    }
    {
      Inputs h = in;
      h.hook = true;
      CHECK(std::string(Decide(h).reason) == "present hook");
      h.fpsMode = 1;  // 60 mode with a hook: unchanged
      CHECK(Decide(h).presentsPerTick == 1 && *Decide(h).reason == 0);
    }
    Inputs s;  // 60 mode: no fallback reason ever
    s.fpsMode = 1, s.movie = true;
    CHECK(Decide(s).presentsPerTick == 1 && *Decide(s).reason == 0);
    s.fpsMode = 0;
    CHECK(Decide(s).presentsPerTick == 1);
  }

  // Policy matrix (vsync on): refresh x tearing support x framerate mode
  {
    const auto plan = [](double hz, bool tearing, int fps, PresentMode m = PresentMode::Auto) {
      Inputs in;
      in.fpsMode = fps, in.vsync = true, in.refreshHz = hz, in.tearing = tearing, in.presentMode = m;
      return Decide(in);
    };
    // 144 Hz VRR TV, tearing supported: tearing present on our grid, 120 allowed (2 presents per tick)
    Plan p = plan(144, true, 1);
    CHECK(p.tearingPresent && p.syncInterval == 0 && p.allowTearing && p.presentsPerTick == 1);
    p = plan(144, true, 2);
    CHECK(p.tearingPresent && p.presentsPerTick == 2 && *p.reason == 0);
    // 144 Hz, tearing unsupported: vsync cadence, 120 falls to 60 with a reason
    p = plan(144, false, 1);
    CHECK(!p.tearingPresent && p.syncInterval == 1 && !p.allowTearing);
    p = plan(144, false, 2);
    CHECK(!p.tearingPresent && p.presentsPerTick == 1 && std::string(p.reason) == "refresh rate is not a multiple of 119.88 Hz");
    // 144 Hz with HP2_PRESENT_MODE=vsync: the old behaviour even with tearing support
    p = plan(144, true, 2, PresentMode::Vsync);
    CHECK(!p.tearingPresent && p.presentsPerTick == 1 && *p.reason != 0);
    CHECK(!plan(144, true, 1, PresentMode::Vsync).tearingPresent);
    // 165 Hz: tearing present, 120 allowed
    p = plan(165, true, 2);
    CHECK(p.tearingPresent && p.presentsPerTick == 2);
    CHECK(!plan(165, false, 1).tearingPresent && plan(165, false, 2).presentsPerTick == 1);
    // 240 / 360 Hz (accepted multiples, but >= 239 Hz uses the tearing present): both modes
    p = plan(240, true, 2);
    CHECK(p.tearingPresent && p.presentsPerTick == 2);
    p = plan(360, true, 1);
    CHECK(p.tearingPresent && p.presentsPerTick == 1);
    p = plan(360, true, 2);
    CHECK(p.tearingPresent && p.presentsPerTick == 2);
    p = plan(240, false, 2);  // no tearing support: vsync interval 2 of the 119.88 grid
    CHECK(!p.tearingPresent && p.presentsPerTick == 2 && p.syncInterval == 2);
    // 100 Hz: 120 not allowed (below 125 Hz) even with tearing; 60 mode uses the tearing present
    p = plan(100, true, 2);
    CHECK(p.presentsPerTick == 1 && std::string(p.reason) == "refresh rate too low for 2x" && p.tearingPresent);
    p = plan(100, false, 2);
    CHECK(p.presentsPerTick == 1 && *p.reason != 0 && !p.tearingPresent);
    // 60 Hz and 120 Hz: accepted multiples, plain vsync
    p = plan(60, true, 1);
    CHECK(!p.tearingPresent && p.syncInterval == 1 && p.presentsPerTick == 1);
    p = plan(60, true, 2);
    CHECK(!p.tearingPresent && p.presentsPerTick == 1 && *p.reason != 0);
    p = plan(120, true, 2);
    CHECK(!p.tearingPresent && p.presentsPerTick == 2 && p.syncInterval == 1);
    // 30 mode on 60 Hz: interval 2 of the 29.97 grid, no tearing present
    p = plan(60, true, 0);
    CHECK(!p.tearingPresent && p.syncInterval == 2);
    // fallback reasons still win on the tearing path (movie, turbo, reduce motion, hook, latch)
    for (int i = 0; i < 5; ++i) {
      Inputs j;
      j.fpsMode = 2, j.vsync = true, j.refreshHz = 144, j.tearing = true;
      (i == 0 ? j.movie : i == 1 ? j.turbo : i == 2 ? j.reduceMotion : i == 3 ? j.hook : j.latchedFallback) = true;
      CHECK(Decide(j).presentsPerTick == 1 && *Decide(j).reason != 0 && Decide(j).tearingPresent);
    }
  }

  // Presentation multiples (ADR 0038 addendum 3): refresh x tearing support x mode {60, 120, 180, 240, 360, auto}; expected n as {no tearing, tearing}
  {
    struct Row {
      double hz;
      int n[6][2];
    };
    static const Row kRows[] = {
        {60, {{1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}}},
        {100, {{1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}}},
        {120, {{1, 1}, {2, 2}, {1, 1}, {1, 1}, {1, 1}, {2, 2}}},
        {144, {{1, 1}, {1, 2}, {1, 1}, {1, 1}, {1, 1}, {1, 2}}},
        {165, {{1, 1}, {1, 2}, {1, 1}, {1, 1}, {1, 1}, {1, 2}}},
        {240, {{1, 1}, {2, 2}, {1, 3}, {4, 4}, {1, 1}, {4, 4}}},
        {359.64, {{1, 1}, {2, 2}, {3, 3}, {1, 4}, {6, 6}, {1, 4}}},
        {360, {{1, 1}, {2, 2}, {3, 3}, {1, 4}, {6, 6}, {1, 4}}},
    };
    const int kModes[6] = {1, 2, 3, 4, 5, 6};  // fpsMode of "60", "120", "180", "240", "360", "auto"
    for (const Row& r : kRows)
      for (int m = 0; m < 6; ++m)
        for (int t = 0; t < 2; ++t) {
          Inputs in;
          in.fpsMode = kModes[m], in.vsync = true, in.refreshHz = r.hz, in.tearing = t != 0;
          const Plan p = Decide(in);
          if (p.presentsPerTick != r.n[m][t]) std::printf("matrix: %.2f Hz mode %d tearing %d: got %d want %d (%s)\n", r.hz, kModes[m], t, p.presentsPerTick, r.n[m][t], p.reason);
          CHECK(p.presentsPerTick == r.n[m][t]);
          // a plan that kept n >= 2 has no reason; a requested multiple that fell to 1 always says why (Auto choosing 1 is not a fallback)
          CHECK(p.presentsPerTick < 2 ? (p.requestedN < 2 ? *p.reason == 0 : *p.reason != 0) : *p.reason == 0);
          CHECK(p.requestedN == (m == 5 ? AutoMultiple(r.hz, 4) : ModeMultiple(kModes[m])));
        }
    // reasons per n
    {
      Inputs in;
      in.vsync = true, in.refreshHz = 144, in.tearing = true;
      in.fpsMode = 3;
      CHECK(std::string(Decide(in).reason) == "refresh rate too low for 3x");
      in.fpsMode = 5, in.refreshHz = 240;
      CHECK(std::string(Decide(in).reason) == "refresh rate too low for 6x");
      in.fpsMode = 4, in.refreshHz = 360, in.tearing = false;
      CHECK(std::string(Decide(in).reason) == "refresh rate is not a multiple of 239.76 Hz");
      in.fpsMode = 5, in.vsync = false, in.refreshHz = 360;
      CHECK(std::string(Decide(in).reason) == "vsync off without tearing support");
      in.tearing = true;  // vsync off + tearing: any n (no refresh rule: immediate presents)
      CHECK(Decide(in).presentsPerTick == 6 && Decide(in).allowTearing);
      in.fpsMode = 4, in.vsync = true, in.refreshHz = 360, in.tearing = true;
      for (int i = 0; i < 5; ++i) {  // fallbacks win for every n >= 2, hook included (HP2_ALLOW_HOOK_120 only clears Inputs::hook)
        Inputs j = in;
        (i == 0 ? j.movie : i == 1 ? j.turbo : i == 2 ? j.reduceMotion : i == 3 ? j.hook : j.latchedFallback) = true;
        CHECK(Decide(j).presentsPerTick == 1 && *Decide(j).reason != 0);
        j.fpsMode = 6;  // Auto chose 4 here: same fallbacks
        CHECK(Decide(j).presentsPerTick == 1 && Decide(j).requestedN == 4 && *Decide(j).reason != 0);
        j.refreshHz = 60;  // Auto chose 1: no fallback to report
        CHECK(Decide(j).presentsPerTick == 1 && *Decide(j).reason == 0);
      }
    }
    // Auto-match and its cap; the integer-truncated refresh (119.88 reads 119, 359.64 reads 359) still reaches 2x / 6x
    CHECK(AutoMultiple(360, 6) == 6 && AutoMultiple(360, 4) == 4 && AutoMultiple(360, 3) == 3 && AutoMultiple(360, 2) == 2 && AutoMultiple(360, 1) == 1);
    CHECK(AutoMultiple(300, 6) == 5 && AutoMultiple(240, 6) == 4 && AutoMultiple(144, 6) == 2 && AutoMultiple(165, 6) == 2);
    CHECK(AutoMultiple(119.88, 6) == 2 && AutoMultiple(119, 6) == 2 && AutoMultiple(359, 6) == 6 && AutoMultiple(239, 6) == 4);
    CHECK(AutoMultiple(100, 6) == 1 && AutoMultiple(60, 6) == 1 && AutoMultiple(0, 6) == 1 && AutoMultiple(360, 9) == 6);
    {
      Inputs in;  // the default cap is 4; a changed refresh (monitor move) is re-decided by the next Decide
      in.fpsMode = 6, in.vsync = true, in.refreshHz = 359.64, in.tearing = true;
      CHECK(Decide(in).presentsPerTick == 4);
      in.presentCap = 6;
      CHECK(Decide(in).presentsPerTick == 6 && Decide(in).tearingPresent);
      in.refreshHz = 144;
      CHECK(Decide(in).presentsPerTick == 2);
      in.refreshHz = 60;
      CHECK(Decide(in).presentsPerTick == 1 && !Decide(in).tearingPresent);
    }
    // ModeMultiple, old ini values keep their meaning (0 = 30, 1 = 60, 2 = 120)
    CHECK(ModeMultiple(0) == 1 && ModeMultiple(1) == 1 && ModeMultiple(2) == 2 && ModeMultiple(3) == 3 && ModeMultiple(4) == 4 && ModeMultiple(5) == 6 &&
          ModeMultiple(6) == 0);
    // SubDeadline spacing for every n: i / n of the tick, strictly increasing, inside the tick
    for (std::uint64_t n = 2; n <= 6; ++n) {
      std::uint64_t prev = 1000;
      for (std::uint64_t i = 1; i < n; ++i) {
        const std::uint64_t d = SubDeadline(1000, 600, i, n);
        CHECK(d == 1000 + 600 * i / n && d > prev && d < 1600);
        prev = d;
      }
    }
    CHECK(SubDeadline(1000, 600, 1, 6) == 1100 && SubDeadline(1000, 600, 5, 6) == 1500 && SubDeadline(1000, 600, 2, 3) == 1400);
    // Guard with expected = n * 59.94: healthy never latches, overloaded latches; GPU work per tick = gs + n * present pass
    for (int n = 2; n <= 6; ++n) {
      const double expected = kTickHz * n;
      FallbackGuard ok;
      for (int i = 0; i < 100; ++i) CHECK(!ok.Tick(expected * 1.001, expected, 0.2, 6.0 + n * 0.5, 0));
      FallbackGuard slow;  // presents/s at 50 % of n * 59.94
      bool l = false;
      for (int i = 0; i < 5; ++i) l = slow.Tick(expected * 0.5, expected, 0.2, 6.0, 0);
      CHECK(l);
      FallbackGuard lost;
      for (int i = 0; i < 5; ++i) lost.Tick(expected, expected, 0.2, 6.0, 3);
      CHECK(lost.Latched());
    }
    {  // present cost scales with n: 6 ms GS + n * 2.5 ms fits the tick at 3x (13.5 ms), not at 4x (16 ms)
      FallbackGuard g3, g4;
      for (int i = 0; i < 20; ++i) g3.Tick(kTickHz * 3, kTickHz * 3, 0.2, 6.0 + 3 * 2.5, 0);
      for (int i = 0; i < 5; ++i) g4.Tick(kTickHz * 4 * 0.95, kTickHz * 4, 0.2, 6.0 + 4 * 2.5, 0);  // (the span is a miss only with presents/s < 97 %)
      CHECK(!g3.Latched() && g4.Latched());
    }
  }

  // UseTearingPresent
  CHECK(UseTearingPresent(360, true, true) && UseTearingPresent(359.64, true, true) && UseTearingPresent(240, true, true));
  CHECK(UseTearingPresent(239.76, true, true));
  CHECK(UseTearingPresent(165, true, true) && UseTearingPresent(144, true, true) && UseTearingPresent(100, true, true));
  CHECK(!UseTearingPresent(60, true, true) && !UseTearingPresent(120, true, true) && !UseTearingPresent(0, true, true));
  CHECK(!UseTearingPresent(144, false, true));
  CHECK(!UseTearingPresent(360, false, true));  // no tearing support
  CHECK(!UseTearingPresent(360, true, false));  // vsync off: the vsync-off path presents with tearing by itself
  CHECK(!UseTearingPresent(360, true, true, PresentMode::Vsync));
  CHECK(UseTearingPresent(60, true, true, PresentMode::Tearing) && !UseTearingPresent(60, false, true, PresentMode::Tearing));

  // SubDeadline
  CHECK(SubDeadline(1000, 100, 0, 2) == 1000 && SubDeadline(1000, 100, 1, 2) == 1050);
  // SubIsLate: on time or up to one slot (period / n) late is presented, later is skipped
  CHECK(!SubIsLate(1050, 1050, 100, 2) && !SubIsLate(1100, 1050, 100, 2) && SubIsLate(1101, 1050, 100, 2));
  CHECK(!SubIsLate(1000, 1033, 100, 3) && SubIsLate(1100, 1033, 100, 3) && !SubIsLate(5, 1, 100, 0));

  // FallbackGuard
  {
    FallbackGuard g;
    for (int i = 0; i < 20; ++i) CHECK(!g.Tick(120, 120, 1, 3));
    FallbackGuard h;
    bool l = false;
    for (int i = 0; i < 4; ++i) l = h.Tick(50, 120, 1, 3);
    CHECK(!l);
    l = h.Tick(120, 120, 5, 3);  // 5th bad
    CHECK(l && h.Latched());
    for (int i = 0; i < 30; ++i) l = h.Tick(120, 120, 1, 3);
    CHECK(l);  // stays latched
    FallbackGuard q;
    for (int i = 0; i < 40; ++i) q.Tick(120, 120, 1, i % 3 == 0 ? 15.0 : 3.0);
    CHECK(!q.Latched());
    // healthy menu at 8x measured on the dev PC: gpu 11.07 ms per tick, swap 0.16 ms, 120 presents/s: never latches
    FallbackGuard m;
    for (int i = 0; i < 100; ++i) CHECK(!m.Tick(120.0, 119.88, 0.16, 11.07, 0));
    // GPU span above 85 % of the tick (14.2 ms) alone is NOT a miss (begin-to-end span includes idle gaps)
    FallbackGuard s0;
    for (int i = 0; i < 100; ++i) CHECK(!s0.Tick(119.9, 119.88, 0.2, 16.4, 0));
    CHECK(!FallbackGuard::IsBad(119.9, 119.88, 0.2, 16.4, 0));
    // ... but with presents/s < 97 % of the target it is a real miss
    FallbackGuard s;
    bool ls = false;
    for (int i = 0; i < 5; ++i) ls = s.Tick(119.88 * 0.95, 119.88, 0.2, 15.0, 0);
    CHECK(ls);
    CHECK(FallbackGuard::IsBad(119.88 * 0.96, 119.88, 0.2, 15.0, 0) && !FallbackGuard::IsBad(119.88 * 0.98, 119.88, 0.2, 15.0, 0));
    // ... or with one lost tick
    FallbackGuard sl;
    for (int i = 0; i < 5; ++i) sl.Tick(119.9, 119.88, 0.2, 15.0, 1);
    CHECK(sl.Latched());
    CHECK(!FallbackGuard::IsBad(119.9, 119.88, 0.2, 5.0, 1));  // a lost tick with a low span stays tolerated
    // lost ticks: 1 per second is tolerated, 2 are bad
    FallbackGuard t1, t2;
    for (int i = 0; i < 40; ++i) t1.Tick(119.9, 119.88, 0.2, 5.0, 1);
    CHECK(!t1.Latched());
    for (int i = 0; i < 5; ++i) t2.Tick(119.9, 119.88, 0.2, 5.0, 2);
    CHECK(t2.Latched());
    // latch release: after 60 calm seconds, then 120 s after the next latch (doubling, cap 600)
    FallbackGuard r;
    for (int i = 0; i < 5; ++i) r.Tick(50, 120, 1, 3);
    CHECK(r.Latched() && r.RetryAfter() == 60);
    bool lifted = false;
    for (int i = 0; i < 59; ++i) lifted = lifted || r.Wait();
    CHECK(!lifted && r.Latched());
    CHECK(r.Wait() && !r.Latched() && r.RetryAfter() == 120);
    for (int i = 0; i < 4; ++i) CHECK(!r.Tick(50, 120, 1, 3));  // history was cleared: 4 bad seconds are not enough
    CHECK(r.Tick(50, 120, 1, 3));
    for (int i = 0; i < 119; ++i) CHECK(!r.Wait());
    CHECK(r.Wait() && r.RetryAfter() == 240);
    FallbackGuard cap;
    for (int k = 0; k < 8; ++k) {
      for (int i = 0; i < 5; ++i) cap.Tick(50, 120, 1, 3);
      for (int i = 0; i < 700 && cap.Latched(); ++i) cap.Wait();
    }
    CHECK(cap.RetryAfter() == 600);
  }

  // StepGuard: stepwise ladder (ADR 0038 addendum 4)
  {
    // one second at multiple n: gs 6 ms + n * pr; "bad" = GPU work over the 85 % share corroborated by presents/s at 95 % of the target
    const auto sec = [](StepGuard& g, int n, double pr, int ceiling, bool bad = false) {
      const double gs = 6.0, gpu = bad ? 15.0 : gs + n * pr;
      return g.Tick(n, kTickHz * n * (bad ? 0.95 : 1.0), kTickHz * n, 0.2, gpu, 0, gs, pr, ceiling);
    };
    // a high span with presents/s and ticks lost fine is not bad: no step down; with a lost tick it is
    {
      StepGuard g;
      for (int i = 0; i < 50; ++i) CHECK(g.Tick(4, kTickHz * 4, kTickHz * 4, 0.2, 16.0, 0, 6.0, 2.5, 6).kind == GuardEvent::None);
      CHECK(g.Cap() == 4 && !g.Latched());
      GuardEvent ev;
      for (int i = 0; i < 5; ++i) ev = g.Tick(4, kTickHz * 4, kTickHz * 4, 0.2, 16.0, 1, 6.0, 2.5, 6);
      CHECK(ev.kind == GuardEvent::StepDown && ev.from == 4 && ev.to == 3);
    }
    CHECK(LadderDown(6, 6) == 4 && LadderDown(4, 6) == 3 && LadderDown(3, 6) == 2 && LadderDown(6, 5) == 5 && LadderDown(2, 6) == 1);
    CHECK(LadderUp(4, 6) == 6 && LadderUp(2, 6) == 3 && LadderUp(4, 5) == 5);
    CHECK(PredictFits(6.0, 1.5, 4) && !PredictFits(6.0, 2.5, 4) && !PredictFits(0, 0, 2));
    // ladder from 6: 6 -> 4 -> 3 -> 2 -> latch 60
    {
      StepGuard g;
      CHECK(g.Cap() == kMaxPresents && !g.Latched());
      int n = 6;
      const int want[] = {4, 3, 2};
      for (int w : want) {
        GuardEvent ev;
        for (int i = 0; i < 5; ++i) ev = sec(g, n, 3.0, 6, true);
        CHECK(ev.kind == GuardEvent::StepDown && ev.from == n && ev.to == w && g.Cap() == w && !g.Latched());
        n = w;
      }
      GuardEvent ev;
      for (int i = 0; i < 5; ++i) ev = sec(g, 2, 3.0, 6, true);
      CHECK(ev.kind == GuardEvent::Latch && g.Latched() && g.Cap() == 1);
    }
    // the history is reset on a step: 4 more bad seconds at the new level do not trip
    {
      StepGuard g;
      for (int i = 0; i < 5; ++i) sec(g, 4, 3.0, 4, true);
      GuardEvent ev;
      for (int i = 0; i < 4; ++i) ev = sec(g, 3, 3.0, 4, true);
      CHECK(ev.kind == GuardEvent::None && g.Cap() == 3);
    }
    // no climb before 60 calm seconds; predicted-cost veto; then one probe
    {
      StepGuard g;
      for (int i = 0; i < 5; ++i) sec(g, 4, 3.0, 4, true);  // 4 -> 3
      bool early = false;
      for (int i = 0; i < 59; ++i) early = early || sec(g, 3, 1.0, 4).kind == GuardEvent::Climb;
      CHECK(!early && g.Calm() == 59);
      for (int i = 0; i < 20; ++i) CHECK(sec(g, 3, 2.2, 4).kind == GuardEvent::None);  // 6 + 4 * 2.2 = 14.8 ms >= 14.2: vetoed, no flap
      CHECK(g.Cap() == 3);
      GuardEvent ev = sec(g, 3, 1.0, 4);  // 6 + 4 * 1 = 10 ms < 14.2
      CHECK(ev.kind == GuardEvent::Climb && ev.from == 3 && ev.to == 4 && g.Cap() == 4);
      // a failed probe doubles the wait for 4x only
      for (int i = 0; i < 4; ++i) CHECK(sec(g, 4, 3.0, 4, true).kind == GuardEvent::None);
      ev = sec(g, 4, 3.0, 4, true);
      CHECK(ev.kind == GuardEvent::StepDown && ev.to == 3 && ev.retryAfter == 120 && g.RetryAfter(4) == 120 && g.RetryAfter(3) == 60);
      for (int i = 0; i < 119; ++i) CHECK(sec(g, 3, 1.0, 4).kind == GuardEvent::None);
      CHECK(sec(g, 3, 1.0, 4).kind == GuardEvent::Climb);
      for (int i = 0; i < 5; ++i) ev = sec(g, 4, 3.0, 4, true);
      CHECK(ev.retryAfter == 240);
      for (int k = 0; k < 6; ++k) {  // cap 600
        for (int i = 0; i < 700; ++i) if (sec(g, 3, 1.0, 4).kind == GuardEvent::Climb) break;
        for (int i = 0; i < 5; ++i) sec(g, 4, 3.0, 4, true);
      }
      CHECK(g.RetryAfter(4) == 600);
    }
    // a surviving probe is not penalised and the climb continues one step at a time up to the ceiling only
    {
      StepGuard g;
      for (int i = 0; i < 5; ++i) sec(g, 6, 1.0, 6, true);  // 6 -> 4
      GuardEvent ev;
      int climbs = 0, at = 4;
      for (int i = 0; i < 400; ++i) {
        ev = sec(g, at, 0.8, 6);
        if (ev.kind == GuardEvent::Climb) { ++climbs; at = ev.to; }
      }
      CHECK(climbs == 1 && at == 6 && g.Cap() == 6);  // 4 -> 6 (5x skipped), then the ceiling stops it
      for (int i = 0; i < 400; ++i) CHECK(sec(g, 6, 0.8, 6).kind == GuardEvent::None);
      // the ceiling is respected: a user mode of 4x never probes 6x
      StepGuard u;
      for (int i = 0; i < 5; ++i) sec(u, 4, 3.0, 4, true);
      int at2 = 3;
      for (int i = 0; i < 1000; ++i) {
        ev = sec(u, at2, 0.5, 4);
        if (ev.kind == GuardEvent::Climb) at2 = ev.to;
      }
      CHECK(at2 == 4);
    }
    // Auto cap: Decide never exceeds the guard's cap, the ceiling stays the display / user value
    {
      Inputs in;
      in.fpsMode = kAutoMode;
      in.refreshHz = 360.0;
      in.tearing = true;
      in.presentCap = 6;
      Plan p = Decide(in);
      CHECK(p.presentsPerTick == 6 && p.ceilingN == 6 && p.steppedFrom == 0);
      in.capN = 3;
      p = Decide(in);
      CHECK(p.presentsPerTick == 3 && p.ceilingN == 6 && p.steppedFrom == 6 && p.requestedN == 3 && *p.reason == 0);
      in.presentCap = 2;  // user cap below the guard's: user wins
      p = Decide(in);
      CHECK(p.presentsPerTick == 2 && p.steppedFrom == 0);
      in.presentCap = 6;
      in.fpsMode = 5;  // explicit 360 = ceiling 6, stepped to the guard's cap
      p = Decide(in);
      CHECK(p.presentsPerTick == 3 && p.steppedFrom == 6);
      in.capN = 1;  // (latched guard reports 1: no cap; the latch flag handles it)
      in.latchedFallback = true;
      p = Decide(in);
      CHECK(p.presentsPerTick == 1 && p.requestedN == 6);
    }
    // movie / turbo / reduce motion / hook still win over a stepped plan and are not guard events
    {
      for (int k = 0; k < 4; ++k) {
        Inputs in;
        in.fpsMode = 4;
        in.refreshHz = 240.0;
        in.tearing = true;
        in.capN = 3;
        in.movie = k == 0;
        in.turbo = k == 1;
        in.reduceMotion = k == 2;
        in.hook = k == 3;
        const Plan p = Decide(in);
        CHECK(p.presentsPerTick == 1 && *p.reason != 0 && p.requestedN == 3);
      }
      StepGuard g;  // Tick with n < 2 (plan at 60 for those reasons) changes nothing
      for (int i = 0; i < 20; ++i) CHECK(g.Tick(1, 60, 120, 9.0, 99.0, 9, 6.0, 3.0, 4).kind == GuardEvent::None);
      CHECK(g.Cap() == kMaxPresents && !g.Latched());
    }
    // latch at 2x: lifted after 60 s, a failed probe doubles to 120
    {
      StepGuard g;
      for (int i = 0; i < 5; ++i) sec(g, 2, 3.0, 2, true);
      CHECK(g.Latched() && g.RetryAfter(2) == 60);
      GuardEvent ev;
      for (int i = 0; i < 59; ++i) CHECK(g.Wait().kind == GuardEvent::None);
      ev = g.Wait();
      CHECK(ev.kind == GuardEvent::Unlatch && !g.Latched() && g.Cap() == 2);
      for (int i = 0; i < 5; ++i) ev = sec(g, 2, 3.0, 2, true);
      CHECK(ev.kind == GuardEvent::Latch && ev.retryAfter == 120);
    }
    // hysteresis: a bad second inside the calm period restarts it
    {
      StepGuard g;
      for (int i = 0; i < 5; ++i) sec(g, 4, 3.0, 4, true);
      for (int i = 0; i < 50; ++i) sec(g, 3, 1.0, 4);
      sec(g, 3, 1.0, 4, true);
      CHECK(g.Calm() == 0);
      for (int i = 0; i < 59; ++i) CHECK(sec(g, 3, 1.0, 4).kind == GuardEvent::None);
      CHECK(sec(g, 3, 1.0, 4).kind == GuardEvent::Climb);
    }
  }

  // Percentiles (nearest-rank)
  {
    std::vector<float> v;
    for (int i = 100; i >= 1; --i) v.push_back(static_cast<float>(i));
    const Pct p = Percentiles(v);
    CHECK(p.p50 == 50 && p.p95 == 95 && p.p99 == 99 && p.max == 100);
    std::vector<float> e;
    CHECK(Percentiles(e).max == 0);
    std::vector<float> one{7};
    CHECK(Percentiles(one).p99 == 7);
  }

  // Classify
  CHECK(Classify(false, false, 0) == Phase::Boot && Classify(true, false, 0) == Phase::Menu);
  CHECK(Classify(true, true, -1) == Phase::PreRace && Classify(true, true, 0) == Phase::RaceStart);
  CHECK(Classify(true, true, 9.9) == Phase::RaceStart && Classify(true, true, 10) == Phase::MidRace);

  // AdaptiveMarginUs
  {
    CHECK(AdaptiveMarginUs(nullptr, 0) == 300);
    std::vector<float> lo(100, 10.0f), hi(100, 5000.0f), mid(100, 400.0f);
    CHECK(AdaptiveMarginUs(lo.data(), 100) == 100);
    CHECK(AdaptiveMarginUs(hi.data(), 100) == 1000);
    CHECK(AdaptiveMarginUs(mid.data(), 100) == 450);
  }

  if (g_fail == 0) std::printf("test_pacing: all passed\n");
  return g_fail == 0 ? 0 : 1;
}
