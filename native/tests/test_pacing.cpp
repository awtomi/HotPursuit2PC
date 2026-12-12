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
    CHECK(p.presentsPerTick == 1 && std::string(p.reason) == "refresh rate below 125 Hz" && p.tearingPresent);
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
    // GPU work above 85 % of the tick (14.2 ms) is a real miss
    FallbackGuard s;
    bool ls = false;
    for (int i = 0; i < 5; ++i) ls = s.Tick(119.9, 119.88, 0.2, 15.0, 0);
    CHECK(ls);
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
