// Vibration mapping: actuator align -> motors, 8 -> 16 bit scaling, strength setting, clamps, zero when disabled, env parser (header only).
#include "rumble.h"

#include "minitest.h"

TEST(pick_follows_the_actuator_align) {
  const std::uint8_t data[6] = {0, 200, 0, 0, 0, 0};
  const std::uint8_t align[6] = {0, 1, 0xFF, 0xFF, 0xFF, 0xFF};  // what the game sends: byte 0 small motor, byte 1 large motor
  const rumble::Motors m = rumble::Pick(data, align);
  CHECK(m.small == 0 && m.large == 200);
  const std::uint8_t swapped[6] = {1, 0, 0xFF, 0xFF, 0xFF, 0xFF};  // byte 0 drives the large motor instead
  const rumble::Motors s = rumble::Pick(data, swapped);
  CHECK(s.small == 200 && s.large == 0);
  const std::uint8_t none[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};  // before scePadSetActAlign: nothing is driven
  const std::uint8_t loud[6] = {255, 255, 255, 255, 255, 255};
  const rumble::Motors z = rumble::Pick(loud, none);
  CHECK(z.small == 0 && z.large == 0);
}

TEST(scaling_8_to_16_bit) {
  const auto full = rumble::ToXInput({1, 255}, 100, true);
  CHECK(full.left == 65535 && full.right == 65535);  // v * 257: 255 -> 65535
  CHECK(rumble::ToXInput({0, 1}, 100, true).left == 257);
  CHECK(rumble::ToXInput({0, 128}, 100, true).left == 128 * 257);
  const auto small = rumble::ToXInput({1, 0}, 100, true);  // the small motor is on/off: right, no left
  CHECK(small.right == 65535 && small.left == 0);
  CHECK(rumble::ToXInput({0, 0}, 100, true).left == 0 && rumble::ToXInput({0, 0}, 100, true).right == 0);
}

TEST(strength_scales_and_clamps) {
  CHECK(rumble::ToXInput({1, 255}, 50, true).left == 65535 * 50 / 100);
  CHECK(rumble::ToXInput({1, 255}, 50, true).right == 65535 * 50 / 100);
  CHECK(rumble::ToXInput({1, 255}, 250, true).left == 65535);  // above 100: clamped
  CHECK(rumble::ToXInput({1, 255}, -5, true).left == 0);       // below 0: off
  for (int p = rumble::kMin; p <= rumble::kMax; ++p) {         // monotonic in the strength
    CHECK(rumble::ToXInput({1, 255}, p, true).left <= rumble::ToXInput({1, 255}, p + 1, true).left);
  }
}

TEST(zero_at_zero_percent_and_when_disabled) {
  const auto off = rumble::ToXInput({1, 255}, 0, true);
  CHECK(off.left == 0 && off.right == 0);
  const auto stopped = rumble::ToXInput({1, 255}, 100, false);  // menus, pause, focus lost
  CHECK(stopped.left == 0 && stopped.right == 0);
}

TEST(env_parser) {
  int v = -1;
  CHECK(rumble::ParseEnv("75", v) && v == 75);
  CHECK(rumble::ParseEnv("0", v) && v == 0);
  CHECK(rumble::ParseEnv("500", v) && v == 100);  // clamped
  CHECK(rumble::ParseEnv("-3", v) && v == 0);
  CHECK(!rumble::ParseEnv("", v) && !rumble::ParseEnv(nullptr, v) && !rumble::ParseEnv("abc", v) && !rumble::ParseEnv("5x", v));
}

MINITEST_MAIN()
