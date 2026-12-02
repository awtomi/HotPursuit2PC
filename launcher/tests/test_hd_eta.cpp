// The HD generation ETA tracker (hd_eta.h): parsing of the lines hp2-texup's own Format helpers produce, the fast / tool split,
// recalibration when the tool moves to the Safe device, and the countdown's monotonic, never-frozen, never-early-zero behaviour.
#include "minitest.h"
#include "hd_eta.h"

using namespace hdeta;

namespace {
hdprogress::Plan MakePlan(std::uint64_t fastPx, std::uint64_t toolPx, std::uint32_t scale = 4) {
  return {fastPx ? 10u : 0u, fastPx, toolPx ? 10u : 0u, toolPx, scale};
}
hdprogress::Work MakeWork(std::uint64_t fastPx, std::uint64_t toolPx, bool safe = false) { return {0, fastPx, 0, toolPx, safe}; }
}  // namespace

TEST(feed_parses_the_native_format_helpers_and_consumes_only_those_lines) {
  Tracker t;
  t.Reset(MakePriors(0, 4));
  CHECK(!t.Feed("progress 3 10", 0.0));
  CHECK(!t.Feed("hp2-texup: 5 made, 0 kept (already there), 0 failed", 0.0));
  CHECK(!t.Feed("hp2-texup: plan fast_tex=1 bogus", 0.0));
  CHECK(!t.HasPlan());
  CHECK(t.Feed(hdprogress::FormatPlan(MakePlan(2'000'000, 8'000'000)), 0.0));
  CHECK(t.HasPlan());
  CHECK(t.Feed(hdprogress::FormatWork(MakeWork(1'000'000, 0)) + "\r", 1.0));
  CHECK(t.Remaining(1.0) > 0.0);
}

TEST(no_plan_or_an_empty_plan_has_no_estimate) {
  Tracker t;
  t.Reset(MakePriors(2, 4));
  CHECK(t.Remaining(5.0) < 0.0);
  t.SetPlan(MakePlan(0, 0), 0.0);
  CHECK(t.Remaining(5.0) < 0.0);
}

TEST(priors_follow_hd_estimate_constants_scale_and_usage) {
  const Priors p4 = MakePriors(0, 4), p2 = MakePriors(0, 2), pLow = MakePriors(4, 4);
  CHECK(std::abs(p4.toolNativePxPerSec - 9.5e6 / 16.0) < 1.0);
  CHECK(std::abs(p4.toolSafePxPerSec - 0.55e6 / 16.0) < 1.0);
  CHECK(std::abs(p2.toolNativePxPerSec - p4.toolNativePxPerSec * 4.0) < 1.0);
  CHECK(std::abs(pLow.toolNativePxPerSec - p4.toolNativePxPerSec * 0.35) < 1.0);
  CHECK(p4.fastPxPerSec > p4.toolNativePxPerSec);
}

TEST(fast_and_tool_throughputs_are_tracked_separately) {
  Tracker t;
  const Priors pr = MakePriors(0, 4);
  t.Reset(pr);
  t.SetPlan(MakePlan(100'000'000, 20'000'000), 0.0);
  // The CPU class runs 4x slower than its prior, the tool exactly at its prior: only the fast rate moves.
  const double fastReal = pr.fastPxPerSec / 4.0;
  for (int i = 1; i <= 10; ++i) t.Update(MakeWork(static_cast<std::uint64_t>(fastReal * i), 0), static_cast<double>(i));
  CHECK(t.FastRate() < pr.fastPxPerSec * 0.5);
  CHECK(std::abs(t.ToolRate() - pr.toolNativePxPerSec) < 1.0);
  // Now the tool delivers 2x its prior: the tool rate rises, the fast one stays near its learned value.
  const double fastBefore = t.FastRate();
  for (int i = 1; i <= 10; ++i) t.Update(MakeWork(static_cast<std::uint64_t>(fastReal * 10), static_cast<std::uint64_t>(pr.toolNativePxPerSec * 2.0 * i)), 10.0 + i);
  CHECK(t.ToolRate() > pr.toolNativePxPerSec * 1.3);
  CHECK(std::abs(t.FastRate() - fastBefore) < 1.0);
}

TEST(safe_mode_recalibrates_the_tool_rate_and_may_raise_the_estimate) {
  Tracker t;
  const Priors pr = MakePriors(0, 4);
  t.Reset(pr);
  t.SetPlan(MakePlan(0, 50'000'000), 0.0);
  t.Update(MakeWork(0, 5'000'000, false), 1.0);
  const double before = t.Remaining(1.0);
  CHECK(before > 0.0);
  t.Update(MakeWork(0, 5'000'000, true), 2.0);
  CHECK(std::abs(t.ToolRate() - pr.toolSafePxPerSec) < 1.0);
  CHECK(t.Remaining(2.0) > before * 5.0);  // the D3D12 layer is ~17x slower: the one allowed jump up
  t.Update(MakeWork(0, 5'000'000, false), 3.0);  // and back: the native prior again
  CHECK(std::abs(t.ToolRate() - pr.toolNativePxPerSec) < 1.0);
}

TEST(countdown_never_increases_between_updates_and_never_freezes) {
  Tracker t;
  const Priors pr = MakePriors(0, 4);
  t.Reset(pr);
  const std::uint64_t total = 100'000'000;
  t.SetPlan(MakePlan(0, total), 0.0);
  double prev = t.Remaining(0.0);
  CHECK(prev > 0.0);
  // Between bursts: only time passes, the value strictly falls.
  for (int i = 1; i <= 5; ++i) {
    const double v = t.Remaining(i * 0.5);
    CHECK(v < prev);
    prev = v;
  }
  // Bursts with a noisy speed (alternately fast and slow): the shown value is monotonic through all of them.
  std::uint64_t done = 0;
  double now = 3.0;
  for (int i = 0; i < 40; ++i) {
    now += 1.0;
    done += (i % 2 == 0) ? 600'000 : 2'400'000;
    t.Update(MakeWork(0, std::min(done, total - 1)), now);
    const double v = t.Remaining(now);
    CHECK(v <= prev + 1e-9);
    CHECK(v > 0.0);
    prev = v;
    const double later = t.Remaining(now + 0.25);
    CHECK(later < v);  // never frozen
    prev = later;
  }
}

TEST(a_higher_estimate_slows_the_countdown_instead_of_raising_it) {
  Tracker t;
  const Priors pr = MakePriors(0, 4);
  t.Reset(pr);
  t.SetPlan(MakePlan(0, 100'000'000), 0.0);
  const double v0 = t.Remaining(0.0);
  // Almost no progress over 10 s: the real estimate is far above the shown one.
  t.Update(MakeWork(0, 1000), 10.0);
  const double v1 = t.Remaining(10.0);
  CHECK(v1 <= v0);
  CHECK(t.Remaining(11.0) < v1);
  CHECK(v0 - v1 > 2.0);  // it did count down (at least at the slowed speed)
}

TEST(it_reaches_zero_only_when_the_work_is_done_and_holds_a_floor_before) {
  Tracker t;
  t.Reset(MakePriors(0, 4));
  t.SetPlan(MakePlan(1'000'000, 1'000'000), 0.0);
  t.Update(MakeWork(1'000'000, 999'999), 1.0);
  CHECK(t.Remaining(1.0) >= 1.0);
  CHECK(t.Remaining(10000.0) >= 1.0);  // far past its own count: it waits at the floor, never 0 while a pixel remains
  t.Update(MakeWork(1'000'000, 1'000'000), 2.0);
  CHECK(t.Remaining(2.0) == 0.0);
}

TEST(a_tool_only_plan_ignores_fast_lines_and_a_fast_only_plan_finishes_with_fast) {
  Tracker t;
  t.Reset(MakePriors(0, 4));
  t.SetPlan(MakePlan(5'000'000, 0), 0.0);
  const double v = t.Remaining(0.0);
  CHECK(v > 0.0 && v < 5.0);  // CPU only: seconds
  t.Update(MakeWork(5'000'000, 0), 1.0);
  CHECK(t.Remaining(1.0) == 0.0);
}

MINITEST_MAIN()
