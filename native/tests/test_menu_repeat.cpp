// F1 menu input helpers: auto-repeat timing, dirty flag, swallow mask, exponential smoothing (header only).
#include "menu_repeat.h"
#include "minitest.h"

TEST(first_press_fires_then_repeats_after_the_delay_at_the_rate) {
  menurep::Timer t;
  CHECK(t.Update(true, 1000, true));    // press
  CHECK(!t.Update(true, 1100, true));   // before 170 ms
  CHECK(t.Update(true, 1171, true));    // first repeat
  CHECK(!t.Update(true, 1200, true));
  CHECK(t.Update(true, 1226, true));    // +55
  CHECK(t.Update(true, 1281, true));
  CHECK(!t.Update(false, 1300, true));  // released
  CHECK(t.Update(true, 1310, true));    // a new press fires at once
}

TEST(a_stall_gives_one_repeat_not_a_burst) {
  menurep::Timer t;
  t.Update(true, 0, true);
  CHECK(t.Update(true, 5000, true));
  CHECK(!t.Update(true, 5001, true));
  CHECK(t.Update(true, 5056, true));
}

TEST(key_timer_with_its_own_press_event_does_not_fire_twice) {
  menurep::Timer t;
  CHECK(t.Press(0));                     // WM_KEYDOWN
  CHECK(!t.Update(true, 5, false));      // poll sees it held: nothing
  CHECK(!t.Update(true, 100, false));
  CHECK(t.Update(true, 171, false));     // repeat
  menurep::Timer u;                      // the poll saw the key before the message: arms without firing
  CHECK(!u.Update(true, 0, false));
  CHECK(u.Press(0));
  CHECK(!u.Update(true, 10, false));
}

TEST(dirty_flag_is_taken_once) {
  menurep::Dirty d;
  CHECK(d.Take());   // starts dirty: the first picture is drawn
  CHECK(!d.Take());
  d.Set();
  CHECK(d.Take());
  CHECK(!d.Take());
}

TEST(swallow_only_hides_the_buttons_held_at_close) {
  menurep::Swallow s;
  s.Begin(0x4000);                       // Cross held when the menu closed
  CHECK_EQ(s.Filter(0x4000), 0);         // still held: hidden
  CHECK_EQ(s.Filter(0x4000 | 0x0010), 0x0010);  // a fresh Up passes at once
  CHECK_EQ(s.Filter(0x0010), 0x0010);
  CHECK_EQ(s.Filter(0x4000), 0x4000);    // released and pressed again: reaches the game
  s.Begin(0);
  CHECK_EQ(s.Filter(0x0008), 0x0008);    // nothing held at close: the first press is never dropped
}

TEST(smoothing_factor_is_frame_rate_independent) {
  const double a = menurep::SmoothFactor(12.0, 0.016);
  const double one = 1.0 - a, two = (1.0 - menurep::SmoothFactor(12.0, 0.008)) * (1.0 - menurep::SmoothFactor(12.0, 0.008));
  CHECK(std::fabs(one - two) < 1e-12);  // two half steps = one whole step
  CHECK(menurep::SmoothFactor(12.0, 0.0) == 0.0);
  CHECK(menurep::SmoothFactor(12.0, 10.0) > 0.999);
}

MINITEST_MAIN()
