// F1 menu input helpers: dirty flag, swallow mask, exponential smoothing (header only).
#include "menu_repeat.h"
#include "minitest.h"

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
