// The second pad port's buttons (pad_ports.h): Select Car's Square reaches the first port only.
#include "minitest.h"
#include "pad_ports.h"

using padports::SecondPort;

TEST(square_is_hidden_on_select_car) {
  SecondPort p;
  CHECK(p.Buttons(0x8000, true) == 0);
  CHECK(p.Buttons(0x8000, true) == 0);  // (held)
  CHECK(p.Buttons(0, true) == 0 && p.latched == 0);
  CHECK(p.Buttons(0x8000, true) == 0);  // (pressed again)
}
TEST(square_stays_hidden_after_leaving_until_released) {
  SecondPort p;
  p.Buttons(0x8000, true);
  CHECK(p.Buttons(0x8000, false) == 0);
  CHECK(p.Buttons(0, false) == 0);
  CHECK(p.Buttons(0x8000, false) == 0x8000);
}
TEST(square_held_into_select_car_is_hidden_too) {
  SecondPort p;
  CHECK(p.Buttons(0x8000, false) == 0x8000);
  CHECK(p.Buttons(0x8000, true) == 0);
}
TEST(other_screens_and_other_buttons_pass) {
  SecondPort p;
  for (unsigned b = 0; b < 0x10000; b += 0x11) CHECK(p.Buttons(static_cast<std::uint16_t>(b), false) == b);  // races, "Select Car2P"
  p = {};
  for (unsigned b = 0; b < 0x8000; b += 0x11) CHECK(p.Buttons(static_cast<std::uint16_t>(b), true) == b);
  CHECK(p.Buttons(0xC010, true) == 0x4010);  // Square with Cross and Up: only Square is hidden
}

MINITEST_MAIN()
