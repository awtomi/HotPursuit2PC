// The launcher's animation timing (anim.h): frame-rate independent smoothing, settling, the hover gate and the timer interval.
#include "minitest.h"
#include "anim.h"

using namespace anim;

TEST(smoothing_is_frame_rate_independent) {
  // 1 second of motion at 60 fps and at 15 fps ends at (nearly) the same place
  float a = 0, b = 0;
  for (int i = 0; i < 60; ++i) a = Smooth(a, 100.0f, 8.0f, 1.0f / 60.0f);
  for (int i = 0; i < 15; ++i) b = Smooth(b, 100.0f, 8.0f, 1.0f / 15.0f);
  CHECK(std::fabs(a - b) < 0.01f);
  CHECK(a > 99.0f);
}

TEST(smoothing_moves_towards_the_target_without_overshoot) {
  float v = 0;
  for (int i = 0; i < 200; ++i) {
    const float n = Smooth(v, 50.0f, 20.0f, 0.5f);  // even a huge step cannot pass the target
    CHECK(n >= v && n <= 50.0f);
    v = n;
  }
  CHECK(Smooth(10.0f, 10.0f, 5.0f, 0.1f) == 10.0f);
  CHECK(Smooth(0.0f, 100.0f, 5.0f, 0.0f) == 0.0f);  // no time, no motion
}

TEST(snap_lands_on_the_target_so_the_timer_can_stop) {
  float v = 0;
  int steps = 0;
  while (!Settled(v, 80.0f) && steps < 1000) {
    v = SmoothSnap(v, 80.0f, 20.0f, 1.0f / 60.0f);
    ++steps;
  }
  CHECK(v == 80.0f);
  CHECK(steps < 200);
}

TEST(dt_is_clamped) {
  CHECK_EQ(Dt(10.0, 10.0), 0.001f);
  CHECK_EQ(Dt(20.0, 10.0), 0.1f);
  CHECK(std::fabs(Dt(10.016, 10.0) - 0.016f) < 1e-5f);
}

TEST(hover_gate_asks_for_a_frame_only_when_the_target_changes) {
  HoverGate g;
  CHECK(g.Changed(5));        // first look
  CHECK(!g.Changed(5));       // the pointer moves inside the same widget
  CHECK(!g.Changed(5));
  CHECK(g.Changed(6));        // another widget
  CHECK(g.Changed(6, 2));     // a list item under it
  CHECK(!g.Changed(6, 2));
  CHECK(g.Changed(-1));       // off every widget
  g.Reset();
  CHECK(g.Changed(-1));
}

TEST(timer_runs_fast_only_while_something_moves) {
  CHECK_EQ(TimerMs(true, true, true, false, false), 8u);    // motion
  CHECK_EQ(TimerMs(true, true, false, true, false), 33u);   // the slideshow drift
  CHECK_EQ(TimerMs(true, true, false, false, true), 16u);   // settled, controller: still answers presses
  CHECK_EQ(TimerMs(true, true, false, false, false), 100u); // settled, nothing to poll quickly
  CHECK_EQ(TimerMs(true, false, false, false, true), 100u); // not focused: no controller input is read
  CHECK_EQ(TimerMs(false, true, true, true, true), 250u);   // hidden wins over everything
}

MINITEST_MAIN()
