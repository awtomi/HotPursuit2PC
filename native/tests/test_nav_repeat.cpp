// Shared navigation repeat / debounce state machine and tab model (header only; used by the F1 overlay and the launcher).
#include "nav_repeat.h"
#include "minitest.h"

namespace {
// Presses at t=0 and polls every 5 ms until `heldMs`, then released; returns the steps counted.
int Hold(navrep::Repeater& r, double heldMs, double t0 = 0) {
  int n = 0;
  for (double t = 0; t < heldMs; t += 5) n += r.Step(t0 + t, true);
  n += r.Step(t0 + heldMs, false);
  return n;
}
}  // namespace

TEST(a_tap_shorter_than_220_ms_is_exactly_one_step) {
  for (double ms : {5.0, 50.0, 150.0, 219.0}) {
    navrep::Repeater r;
    CHECK_EQ(Hold(r, ms), 1);
  }
}

TEST(hold_timing_is_240_then_every_95) {
  navrep::Repeater r;
  CHECK_EQ(r.Step(1000, true), 1);
  CHECK_EQ(r.Step(1239, true), 0);
  CHECK_EQ(r.Step(1240, true), 1);  // 240: the first repeat
  CHECK_EQ(r.Step(1334, true), 0);
  CHECK_EQ(r.Step(1335, true), 1);  // +95
  CHECK_EQ(r.Step(1430, true), 1);
  for (int k : {0, 1, 5}) {
    navrep::Repeater q;
    int n = 0;
    for (double t = 0; t <= 240 + 95 * k; t += 1) n += q.Step(t, true);
    CHECK_EQ(n, 2 + k);
  }
  navrep::Repeater p;
  int n = 0;
  for (double t = 0; t < 239; t += 1) n += p.Step(t, true);
  CHECK_EQ(n, 1);
}

TEST(contact_bounce_keeps_the_timeline_and_adds_no_step) {
  navrep::Repeater r;
  CHECK_EQ(r.Step(0, true), 1);
  CHECK_EQ(r.Step(100, false), 0);
  CHECK_EQ(r.Step(130, true), 0);   // 30 ms later: a bounce
  CHECK_EQ(r.Step(239, true), 0);
  CHECK_EQ(r.Step(240, true), 1);   // the old timeline: first repeat at 240 after the first press
}

TEST(release_of_40_ms_or_more_makes_the_next_press_a_new_edge) {
  navrep::Repeater r;
  CHECK_EQ(r.Step(0, true), 1);
  CHECK_EQ(r.Step(100, false), 0);
  CHECK_EQ(r.Step(141, true), 1);   // 41 ms released
  navrep::Repeater q;
  CHECK_EQ(q.Step(0, true), 1);
  CHECK_EQ(q.Step(100, false), 0);
  CHECK_EQ(q.Step(140, true), 1);   // exactly the debounce: released long enough
}

TEST(a_stall_gives_one_step_not_a_burst) {
  navrep::Repeater r;
  CHECK_EQ(r.Step(0, true), 1);
  CHECK_EQ(r.Step(2000, true), 1);
  CHECK_EQ(r.Step(2001, true), 0);
  CHECK_EQ(r.Step(2095, true), 1);
}

TEST(tab_timing_is_one_step_per_press_even_held_three_seconds) {
  navrep::Repeater r(navrep::kTab);
  int n = 0;
  for (double t = 0; t <= 3000; t += 10) n += r.Step(t, true);
  CHECK_EQ(n, 1);
  CHECK_EQ(r.Step(3010, false), 0);
  CHECK_EQ(r.Step(3100, false), 0);
  CHECK_EQ(r.Step(3110, true), 1);  // a new press
}

TEST(reset_makes_the_next_pressed_pass_an_edge) {
  navrep::Repeater r;
  CHECK_EQ(r.Step(0, true), 1);
  r.Reset();
  CHECK_EQ(r.Step(10, true), 1);
}

TEST(tab_bar_wraps_both_ways) {
  navrep::TabBar t{4, 0, true};
  CHECK_EQ(t.Move(-1), 3);
  CHECK_EQ(t.Move(1), 0);
  t.index = 3;
  CHECK_EQ(t.Move(1), 0);
  CHECK_EQ(t.Move(5), 1);
  CHECK_EQ(t.Move(-9), 0);
}

TEST(tab_bar_clamps_when_not_wrapping_and_ignores_tiny_counts) {
  navrep::TabBar t{4, 3, false};
  CHECK_EQ(t.Move(1), 3);
  t.index = 0;
  CHECK_EQ(t.Move(-1), 0);
  CHECK_EQ(t.Move(1), 1);
  navrep::TabBar one{1, 0, true};
  CHECK_EQ(one.Move(1), 0);
  navrep::TabBar none{0, 0, true};
  CHECK_EQ(none.Move(-1), 0);
}

TEST(a_tap_advances_exactly_one_tab_in_both_programs) {
  // F1 (kTab on LB/RB/Q/E) and the launcher (same Repeater) share this path: one press = one TabBar step.
  navrep::TabBar bar{4, 0, true};
  navrep::Repeater rb(navrep::kTab);
  double t = 0;
  for (int pass = 0; pass < 40; ++pass, t += 5) {
    const bool down = pass < 30;  // 150 ms tap polled every 5 ms
    if (rb.Step(t, down)) bar.Move(1);
  }
  CHECK_EQ(bar.index, 1);
}

TEST(a_held_tab_key_whose_directions_are_reset_on_switch_moves_one_tab) {
  // gs.cpp MenuInput: a tab switch resets only the direction repeaters. Resetting the tab repeater too (the audit bug) would turn a
  // held LB/RB into a new edge at every poll; this checks both: the kept repeater steps once, a reset one fires again at once.
  navrep::TabBar bar{4, 0, true};
  navrep::Repeater rb(navrep::kTab), dir;
  for (double t = 0; t < 1000; t += 5)
    if (rb.Step(t, true)) {
      bar.Move(1);
      dir.Reset();
    }
  CHECK_EQ(bar.index, 1);
  navrep::Repeater bad(navrep::kTab);
  CHECK_EQ(bad.Step(0, true), 1);
  bad.Reset();
  CHECK_EQ(bad.Step(5, true), 1);
}

MINITEST_MAIN()
