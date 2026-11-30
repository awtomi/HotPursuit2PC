// Contextual Esc (escape_key.h): which pad bit, and one press per key.
#include "escape_key.h"
#include "minitest.h"

TEST(the_bit_follows_the_screen) {
  CHECK_EQ(esckey::BitFor("", false), esckey::kStart);
  CHECK_EQ(esckey::BitFor("New Main Menu", true), esckey::kStart);
  CHECK_EQ(esckey::BitFor("Pause Menu", false), esckey::kEscResume);
  CHECK_EQ(esckey::BitFor("Pause Options", false), esckey::kTriangle);
  CHECK_EQ(esckey::BitFor("Audio Options", false), esckey::kTriangle);
  CHECK_EQ(esckey::BitFor(nullptr, false), esckey::kStart);
}

TEST(one_esc_is_one_press) {
  esckey::Pulse p;
  int held = 0, zeros = 0;
  CHECK_EQ(p.Tick(true, esckey::kTriangle), esckey::kTriangle);
  ++held;
  for (int i = 0; i < 12; ++i) {
    const std::uint16_t b = p.Tick(false, esckey::kTriangle);
    if (b) ++held; else ++zeros;
  }
  CHECK_EQ(held, 4);
  CHECK(zeros >= 6);
}

TEST(presses_during_a_pulse_are_dropped) {
  esckey::Pulse p;
  int pulses = 0;
  std::uint16_t last = 0;
  for (int i = 0; i < 30; ++i) {
    const std::uint16_t b = p.Tick(true, esckey::kStart);
    if (b && !last) ++pulses;
    last = b;
  }
  CHECK_EQ(pulses, 3);
}

MINITEST_MAIN()
