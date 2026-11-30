// Perf round 3: the idle-loop detector (L1), the sleep length before a deadline, the HD wrap's shift path and the dynamic
// resolution guard (L12).
#include <cstdint>
#include <cstring>

#include "minitest.h"
#include "perf_guard.h"

namespace {
struct Regs {
  std::uint64_t gpr[32][2] = {};
};
}  // namespace

TEST(identical_quiet_passes_count_as_an_idle_loop) {
  idle::SpinDetector d;
  Regs r;
  int owner = 0;
  r.gpr[2][0] = 7;
  CHECK(d.Pass(&owner, 0x1000, &r, sizeof r, true) == 0);  // (the first pass only takes the snapshot)
  CHECK(d.Pass(&owner, 0x1000, &r, sizeof r, true) == 1);
  CHECK(d.Pass(&owner, 0x1000, &r, sizeof r, true) == 2);
}

TEST(a_changed_register_an_event_another_pc_or_thread_starts_again) {
  idle::SpinDetector d;
  Regs r;
  int a = 0, b = 0;
  d.Pass(&a, 0x1000, &r, sizeof r, true);
  CHECK(d.Pass(&a, 0x1000, &r, sizeof r, true) == 1);
  r.gpr[8][0] = 1;  // a counting loop: never idle
  CHECK(d.Pass(&a, 0x1000, &r, sizeof r, true) == 0);
  CHECK(d.Pass(&a, 0x1000, &r, sizeof r, true) == 1);
  CHECK(d.Pass(&a, 0x1000, &r, sizeof r, false) == 0);  // a hardware write / timer read during the pass
  CHECK(d.Pass(&a, 0x1004, &r, sizeof r, true) == 0);   // another loop
  CHECK(d.Pass(&b, 0x1004, &r, sizeof r, true) == 0);   // another thread
  CHECK(d.Pass(&b, 0x1004, &r, sizeof r, true) == 1);
  for (std::uint64_t i = 1; i < 100; ++i) {  // a loop over a counter never builds up a run
    r.gpr[9][0] = i;
    CHECK(d.Pass(&b, 0x1004, &r, sizeof r, true) == 0);
  }
  d.Reset();
  CHECK(d.Pass(&b, 0x1004, &r, sizeof r, true) == 0);
}

TEST(the_sleep_ends_a_margin_before_the_deadline) {
  const std::int64_t f = 10000000;  // 10 MHz ticks
  CHECK(idle::WaitMicros(f / 100, f, 300) == 10000 - 300);  // 10 ms away -> 9.7 ms
  CHECK(idle::WaitMicros(f / 10000, f, 300) == 0);          // 0.1 ms away: spin
  CHECK(idle::WaitMicros(0, f, 300) == 0);
  CHECK(idle::WaitMicros(-5, f, 300) == 0);
  CHECK(idle::WaitMicros(f / 100, 0, 300) == 0);
  CHECK(idle::WaitMicros(f / 100, f, 0) == 10000);
}

TEST(hd_wrap_shift_path_equals_the_floor_division) {
  int checked = 0;
  for (int k = 1; k <= 16; k *= 2)
    for (int size = 1; size <= 256; size *= 4)
      for (unsigned mode = 0; mode < 4; ++mode)
        for (int mn = 0; mn < size; mn += (size > 4 ? size / 4 : 1))
          for (int mx = mn; mx < size; mx += (size > 4 ? size / 4 : 1))
            for (int p = -3 * size * k - 5; p <= 3 * size * k + 5; ++p) {
              CHECK(hdwrap::Shift(p, k, size, mode, mn, mx) == hdwrap::Div(p, k, size, mode, mn, mx));
              ++checked;
            }
  CHECK(checked > 100000);
  // a scale that is no power of two keeps the division
  CHECK(hdwrap::Shift(-7, 3, 8, 0, 0, 0) == hdwrap::Div(-7, 3, 8, 0, 0, 0));
  CHECK(hdwrap::Div(-1, 4, 8, 0, 0, 0) == 8 * 4 - 1);  // (the texel left of 0 is the last one)
}

namespace {
dynres::Second Sec(double frames, double busy, double gpu, double swap, bool eligible = true) {
  dynres::Second s;
  s.frames = frames;
  s.gsBusy = busy;
  s.gpuFrameMs = gpu;
  s.swapMs = swap;
  s.eligible = eligible;
  return s;
}
}  // namespace

TEST(guard_steps_down_after_8_of_10_slow_render_bound_seconds) {
  dynres::Guard g;
  for (int i = 0; i < 9; ++i) CHECK(!g.Tick(Sec(40, 99, 20, 10)));
  CHECK(g.Tick(Sec(40, 99, 20, 10)));
  CHECK(g.Steps() == 1);
  // cooldown: nothing for kCooldown seconds, then a full window again
  for (int i = 0; i < dynres::Guard::kCooldown + dynres::Guard::kWindow - 1; ++i) CHECK(!g.Tick(Sec(40, 99, 20, 10)));
  CHECK(g.Tick(Sec(40, 99, 20, 10)));
  CHECK(g.Steps() == 2);
}

TEST(guard_ignores_short_dips_and_slow_seconds_that_are_not_render_bound) {
  dynres::Guard g;
  for (int i = 0; i < 100; ++i) {  // a 2-second dip every 10 seconds (the race start at 8x)
    const bool dip = i % 10 < 2;
    CHECK(!g.Tick(dip ? Sec(30, 99, 18, 12) : Sec(60, 70, 12, 0.2)));
  }
  for (int i = 0; i < 30; ++i) CHECK(!g.Tick(Sec(20, 30, 8, 0.3)));  // disc loading: slow, the GPU idle
  for (int i = 0; i < 30; ++i) CHECK(!g.Tick(Sec(58, 99, 16, 5)));   // saturated but at 58 fps
  CHECK(g.Steps() == 0);
}

TEST(guard_starts_its_window_again_when_not_eligible) {
  dynres::Guard g;
  for (int i = 0; i < 9; ++i) CHECK(!g.Tick(Sec(40, 99, 20, 10)));
  CHECK(!g.Tick(Sec(40, 99, 20, 10, false)));  // the settings menu opened / 1x / turbo
  for (int i = 0; i < 9; ++i) CHECK(!g.Tick(Sec(40, 99, 20, 10)));
  CHECK(g.Tick(Sec(40, 99, 20, 10)));
}

TEST(guard_uses_the_frame_rate_setting) {
  dynres::Guard g;
  dynres::Second s = Sec(30, 60, 20, 0.2);  // 30 fps mode, GPU 20 ms of 33: fine
  s.targetFps = 30;
  for (int i = 0; i < 20; ++i) CHECK(!g.Tick(s));
  s.frames = 24;
  s.gpuFrameMs = 33;  // GPU-bound at 24 of 30
  for (int i = 0; i < 7; ++i) CHECK(!g.Tick(s));  // (the window is full of good seconds: the 8th bad one decides)
  CHECK(g.Tick(s));
}

MINITEST_MAIN()
