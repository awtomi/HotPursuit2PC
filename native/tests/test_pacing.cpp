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
    in.refreshHz = 144;
    CHECK(Decide(in).presentsPerTick == 1);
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

  // UseTearingPresent
  CHECK(UseTearingPresent(360, true, true) && UseTearingPresent(359.64, true, true) && UseTearingPresent(240, true, true));
  CHECK(UseTearingPresent(239.76, true, true));
  CHECK(!UseTearingPresent(165, true, true) && !UseTearingPresent(144, true, true));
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
    for (int i = 0; i < 40; ++i) q.Tick(120, 120, 1, i % 3 == 0 ? 8.0 : 3.0);
    CHECK(!q.Latched());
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
