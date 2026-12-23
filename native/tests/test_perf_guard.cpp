// Perf round 3: the idle-loop detector (L1), the sleep length before a deadline, the HD wrap's shift path and the dynamic
// resolution guard (L12).
#include <cstdint>
#include <cstring>

#include "minitest.h"
#include "perf_guard.h"
#include "gs_lowres.h"
#include "present_repeat.h"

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
  for (int i = 0; i < 9; ++i) CHECK(!g.Tick(Sec(50, 99, 20, 10)));
  CHECK(g.Tick(Sec(50, 99, 20, 10)));
  CHECK(g.Steps() == 1);
  // cooldown: nothing for kCooldown seconds, then a full window again
  for (int i = 0; i < dynres::Guard::kCooldown + dynres::Guard::kWindow - 1; ++i) CHECK(!g.Tick(Sec(50, 99, 20, 10)));
  CHECK(g.Tick(Sec(50, 99, 20, 10)));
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
  for (int i = 0; i < 9; ++i) CHECK(!g.Tick(Sec(50, 99, 20, 10)));
  CHECK(!g.Tick(Sec(40, 99, 20, 10, false)));  // the settings menu opened / 1x / turbo
  for (int i = 0; i < 9; ++i) CHECK(!g.Tick(Sec(50, 99, 20, 10)));
  CHECK(g.Tick(Sec(50, 99, 20, 10)));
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

TEST(guard_steps_back_up_after_20_calm_seconds_and_only_after_a_step_down) {
  dynres::Guard g;
  for (int i = 0; i < 100; ++i) CHECK(!g.TickUp(Sec(60, 40, 8, 0.1)));  // never lowered: nothing to restore
  for (int i = 0; i < 9; ++i) g.Tick(Sec(50, 99, 20, 10));
  CHECK(g.Tick(Sec(50, 99, 20, 10)));
  for (int i = 0; i < 19; ++i) CHECK(!g.TickUp(Sec(60, 50, 9, 0.1)));
  CHECK(g.TickUp(Sec(60, 50, 9, 0.1)));
  CHECK(g.Ups() == 1 && g.Lowered() == 0);
  for (int i = 0; i < 60; ++i) CHECK(!g.TickUp(Sec(60, 50, 9, 0.1)));  // one step per lowering
}

TEST(guard_step_up_needs_every_second_clearly_calm) {
  dynres::Guard g;
  for (int i = 0; i < 10; ++i) g.Tick(Sec(50, 99, 20, 10));
  for (int i = 0; i < 19; ++i) CHECK(!g.TickUp(Sec(60, 50, 9, 0.1)));
  CHECK(!g.TickUp(Sec(60, 80, 9, 0.1)));    // GS busy 80 %: not below
  for (int i = 0; i < 19; ++i) CHECK(!g.TickUp(Sec(60, 50, 9, 0.1)));
  CHECK(!g.TickUp(Sec(58, 50, 9, 0.1)));    // 58 of 60 = 96.7 %: under 98 %
  for (int i = 0; i < 19; ++i) CHECK(!g.TickUp(Sec(60, 50, 9, 0.1)));
  CHECK(!g.TickUp(Sec(60, 50, 9, 2.0)));    // Present blocked
  for (int i = 0; i < 19; ++i) CHECK(!g.TickUp(Sec(60, 50, 9, 0.1)));
  CHECK(!g.TickUp(Sec(60, 50, 9, 0.1, false)));  // menu open: starts again
  for (int i = 0; i < 19; ++i) CHECK(!g.TickUp(Sec(60, 50, 9, 0.1)));
  CHECK(g.TickUp(Sec(60, 50, 9, 0.1)));
}

TEST(guard_steps_down_at_once_after_3_severe_seconds_of_5) {
  dynres::Guard g;
  CHECK(!g.Tick(Sec(30, 99, 18, 12)));  // severe: under 45 of 60, render-bound
  CHECK(!g.Tick(Sec(60, 70, 12, 0.2)));
  CHECK(!g.Tick(Sec(20, 99, 30, 20)));
  CHECK(!g.Tick(Sec(50, 99, 16, 6)));   // slow but not severe
  CHECK(g.Tick(Sec(38, 98, 20, 11)));   // the third severe second of the last five
  CHECK(g.Steps() == 1 && g.FastSteps() == 1 && g.Lowered() == 1);
  // not render-bound (disc loading, the game's own code): never severe
  dynres::Guard h;
  for (int i = 0; i < 30; ++i) CHECK(!h.Tick(Sec(15, 30, 8, 0.3)));
  // severe seconds spread out (2 in any 5) do not step
  dynres::Guard k;
  for (int i = 0; i < 40; ++i) CHECK(!k.Tick(i % 5 < 2 ? Sec(30, 99, 18, 12) : Sec(60, 70, 12, 0.2)));
}

TEST(guard_steps_down_after_2_consecutive_collapse_seconds) {
  dynres::Guard g;
  CHECK(!g.Tick(Sec(25, 99, 30, 20)));  // under 30 of 60, render-bound
  CHECK(g.Tick(Sec(24, 99, 30, 20)));
  CHECK(g.Steps() == 1 && g.FastSteps() == 1);
  // one collapse second does not step; a calm one in between resets the run (2 non-consecutive)
  dynres::Guard h;
  for (int i = 0; i < 20; ++i) CHECK(!h.Tick(i % 3 == 0 ? Sec(25, 99, 30, 20) : Sec(60, 70, 12, 0.2)));
  // two seconds at >= 30 fps are only severe (45-30), not a collapse
  dynres::Guard k;
  CHECK(!k.Tick(Sec(35, 99, 30, 20)));
  CHECK(!k.Tick(Sec(30, 99, 30, 20)));
  // not render-bound: never
  dynres::Guard n;
  for (int i = 0; i < 10; ++i) CHECK(!n.Tick(Sec(10, 30, 8, 0.3)));
  // fast rule off: no collapse step either
  dynres::Guard o;
  o.fast = false;
  CHECK(!o.Tick(Sec(25, 99, 30, 20)));
  CHECK(!o.Tick(Sec(25, 99, 30, 20)));
  // the 30 fps setting scales the threshold: 14 of 30 is a collapse, 23 (not even severe) is not
  dynres::Guard t;
  dynres::Second s30 = Sec(23, 99, 40, 20);
  s30.targetFps = 30;
  CHECK(!t.Tick(s30));
  CHECK(!t.Tick(s30));
  s30.frames = 14;
  CHECK(!t.Tick(s30));
  CHECK(t.Tick(s30));
}

TEST(guard_collapse_rule_does_not_oscillate_after_a_step) {
  dynres::Guard g;
  CHECK(!g.Tick(Sec(20, 99, 30, 20)));
  CHECK(g.Tick(Sec(20, 99, 30, 20)));
  // cooldown: nothing, however bad, once the seconds right after the step were not all severe
  CHECK(!g.Tick(Sec(60, 70, 12, 0.2)));
  for (int i = 1; i < dynres::Guard::kCooldown; ++i) CHECK(!g.Tick(Sec(20, 99, 30, 20)));
  // the run starts again after the step: one collapse second alone does not step
  CHECK(!g.Tick(Sec(20, 99, 30, 20)));
  CHECK(!g.Tick(Sec(60, 70, 12, 0.2)));
  CHECK(!g.Tick(Sec(20, 99, 30, 20)));
  CHECK(g.Steps() == 1);
}

TEST(guard_severe_rule_off_waits_for_the_10_second_window) {
  dynres::Guard g;
  g.fast = false;  // HP2_DYNRES_FAST=0
  for (int i = 0; i < 9; ++i) CHECK(!g.Tick(Sec(20, 99, 30, 20)));
  CHECK(g.Tick(Sec(20, 99, 30, 20)));
  CHECK(g.FastSteps() == 0);
}

TEST(guard_two_steps_down_give_two_steps_up_20_seconds_apart) {
  dynres::Guard g;
  for (int i = 0; i < 10; ++i) g.Tick(Sec(50, 99, 20, 10));
  for (int i = 0; i < dynres::Guard::kCooldown + dynres::Guard::kWindow - 1; ++i) g.Tick(Sec(50, 99, 20, 10));
  CHECK(g.Tick(Sec(50, 99, 20, 10)));
  CHECK(g.Lowered() == 2);
  int ups = 0, first = -1, second = -1;
  for (int i = 0; i < 80; ++i)
    if (g.TickUp(Sec(60, 50, 9, 0.1))) {
      ++ups;
      (first < 0 ? first : second) = i;
    }
  CHECK(ups == 2 && second - first == dynres::Guard::kUpHold);
}

TEST(a_picture_is_new_when_its_target_serial_epoch_rectangle_or_scale_changes) {
  int target = 0;
  const repeat::Shown last{&target, 5, 2, 0x1000, 0, 0, 512, 448, 8};
  repeat::Shown now = last;
  CHECK(now == last);
  now.serial = 6;  // drawn or uploaded into
  CHECK(!(now == last));
  now = last;
  now.epoch = 3;  // a target created, grown or freed (the address may be reused)
  CHECK(!(now == last));
  now = last;
  now.scale = 4;
  CHECK(!(now == last));
  now = last;
  now.y = 1;
  CHECK(!(now == last));
}

TEST(an_unchanged_picture_is_sent_only_as_a_keep_alive_or_for_multiple_presents) {
  CHECK(repeat::SendPicture(true, 1, 0.0));
  CHECK(!repeat::SendPicture(false, 1, 16.7));
  CHECK(repeat::SendPicture(false, 1, repeat::kKeepAliveMs));
  CHECK(repeat::SendPicture(false, 2, 8.3));
}

TEST(the_gpu_picture_is_new_after_a_refresh_shown_from_gs_memory) {
  CHECK(repeat::NewPicture(true, false, false));  // GPU, memory, the same GPU target again: the window holds the memory picture
  CHECK(!repeat::NewPicture(true, false, true));  // GPU, GPU unchanged
  CHECK(repeat::NewPicture(true, true, true));
  CHECK(!repeat::NewPicture(false, true, true));  // nothing shown by the GPU: the software path counts its own picture
}

TEST(guard_a_level_that_stays_far_too_slow_steps_down_again_after_3_seconds) {
  dynres::Guard g;
  CHECK(!g.Tick(Sec(20, 99, 30, 20)));
  CHECK(g.Tick(Sec(20, 99, 30, 20)));
  CHECK(!g.Tick(Sec(40, 99, 30, 20)));
  CHECK(!g.Tick(Sec(40, 99, 30, 20)));
  CHECK(g.Tick(Sec(40, 99, 30, 20)));
  CHECK(g.Lowered() == 2);
}

TEST(guard_a_gpu_span_of_a_whole_frame_does_not_keep_the_scale_low) {
  dynres::Guard g;
  g.Tick(Sec(20, 99, 30, 20));
  CHECK(g.Tick(Sec(20, 99, 30, 20)));
  for (int i = 0; i < dynres::Guard::kUpHold - 1; ++i) CHECK(!g.TickUp(Sec(60, 40, 16.5, 0.1)));
  CHECK(g.TickUp(Sec(60, 40, 16.5, 0.1)));
}

TEST(guard_a_relapse_after_a_step_up_doubles_the_wait_until_a_new_race) {
  dynres::Guard g;
  const auto calm = [&g] {
    int n = 0;
    while (n < 1000) {
      ++n;
      const dynres::Second s = Sec(60, 40, 9, 0.1);
      CHECK(!g.Tick(s));
      if (g.TickUp(s)) break;
    }
    return n;
  };
  const auto collapse = [&g] {
    int n = 0;
    while (n < 100 && !g.Tick(Sec(20, 99, 30, 20))) ++n;
    return n;
  };
  collapse();
  for (const int hold : {20, 40, 80, 160, 160}) {
    CHECK(calm() == hold);
    CHECK(collapse() < dynres::Guard::kRelapse);
  }
  g.NewRace();
  CHECK(g.UpHold() == dynres::Guard::kUpHold);
}

TEST(low_resolution_dust_measures_the_overdraw_inside_the_scissor) {
  struct P { float x, y; };
  const lowres::Rect clip{0, 0, 100, 100};
  // 40 full-screen quads (two triangles each), one of them reaching far outside
  const auto xy = [](std::size_t i) {
    static const P quad[6] = {{0, 0}, {100, 0}, {0, 100}, {100, 0}, {100, 100}, {0, 100}};
    return quad[i % 6];
  };
  const lowres::Cover c = lowres::Measure(240, clip, xy);
  CHECK(c.layers > 39.9 && c.layers < 40.1);
  CHECK(c.box.left == 0 && c.box.top == 0 && c.box.right == 100 && c.box.bottom == 100);
  const auto outside = [](std::size_t i) {
    static const P tri[3] = {{-100, -100}, {-50, -100}, {-100, -50}};
    return tri[i % 3];
  };
  CHECK(lowres::Measure(3, clip, outside).box.Empty());
  const auto odd = [](std::size_t i) {
    static const P tri[3] = {{3, 5}, {11, 5}, {3, 13}};
    return tri[i % 3];
  };
  const lowres::Cover o = lowres::Measure(3, clip, odd);  // even edges
  CHECK(o.box.left == 2 && o.box.top == 4 && o.box.right == 12 && o.box.bottom == 14);
}

TEST(invisible_dust_triangles_are_left_out_of_the_low_resolution_pass) {
  struct V { float x, a; };
  V v[12] = {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 1}, {5, 0}, {6, 0}, {7, 0}, {8, 0}, {9, 128}, {10, 128}, {11, 128}};
  CHECK_EQ(lowres::DropInvisible(v, 12), std::size_t{6});  // one corner with any alpha keeps a triangle; order kept
  CHECK(v[0].x == 3 && v[1].x == 4 && v[2].x == 5 && v[3].x == 9 && v[5].x == 11);
  V all[3] = {{0, 0}, {1, 0}, {2, 0}};
  CHECK_EQ(lowres::DropInvisible(all, 3), std::size_t{0});
  CHECK(lowres::AlphaFollowsVertex(false, 1, 1) && lowres::AlphaFollowsVertex(true, 0, 1) && lowres::AlphaFollowsVertex(true, 2, 0));
  CHECK(!lowres::AlphaFollowsVertex(true, 1, 1));  // decal: the texel's alpha
  CHECK(!lowres::AlphaFollowsVertex(true, 2, 1));  // highlight: the texel's alpha plus the vertex's
  CHECK(!lowres::AlphaFollowsVertex(true, 3, 1));
}

MINITEST_MAIN()
