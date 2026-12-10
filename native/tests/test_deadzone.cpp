// Stick dead zone: 0 inside it, linear and monotonic past it, full travel at the end, sign symmetry, env parser (header only).
#include "deadzone.h"

#include "minitest.h"

TEST(zero_inside_the_dead_zone) {
  for (int pct : {0, 5, 21, 40}) {
    const int dz = deadzone::Threshold(pct);
    for (int v = -dz; v <= dz; v += 7) CHECK(deadzone::Rescale(v, pct) == 0);
  }
  CHECK(deadzone::Rescale(0, 0) == 0);
  CHECK(deadzone::Rescale(1, 0) == 1);  // 0 % is the identity
  CHECK(deadzone::Rescale(32767, 0) == 32767);
}

TEST(full_travel_at_the_end) {
  for (int pct = deadzone::kMin; pct <= deadzone::kMax; ++pct) {
    CHECK(deadzone::Rescale(32767, pct) == 32767);
    CHECK(deadzone::Rescale(-32767, pct) == -32767);
    CHECK(deadzone::Rescale(-32768, pct) == -32767);  // (the stick's extra negative step)
  }
}

TEST(no_jump_at_the_edge) {
  for (int pct = 5; pct <= deadzone::kMax; pct += 5) {
    const int dz = deadzone::Threshold(pct);
    CHECK(deadzone::Rescale(dz + 1, pct) <= 2 * deadzone::kStickMax / (deadzone::kStickMax - dz) + 1);  // one raw step = ~one step out
  }
}

TEST(monotonic_and_sign_symmetric) {
  for (int pct : {0, 10, 21, 35, 40}) {
    int prev = -40000;
    for (int v = -32768; v <= 32767; ++v) {
      const int r = deadzone::Rescale(v, pct);
      CHECK(r >= prev);
      prev = r;
      if (v > 0) CHECK(r == -deadzone::Rescale(-v, pct));
    }
  }
}

TEST(amount_255_matches_the_old_curve_at_the_default) {
  CHECK(deadzone::Amount255(0, deadzone::kDefault) == 0);
  CHECK(deadzone::Amount255(deadzone::Threshold(deadzone::kDefault), deadzone::kDefault) == 0);
  CHECK(deadzone::Amount255(32767, deadzone::kDefault) == 255);
  CHECK(deadzone::Amount255(-32767, deadzone::kDefault) == 0);  // (one direction only)
  CHECK(deadzone::Amount255(20000, 0) == 20000 * 255 / 32767);
}

TEST(env_parser_and_clamp) {
  int p = -1;
  CHECK(deadzone::ParseEnv("30", p) && p == 30);
  CHECK(deadzone::ParseEnv("99", p) && p == 40);
  CHECK(deadzone::ParseEnv("-4", p) && p == 0);
  CHECK(!deadzone::ParseEnv(nullptr, p) && !deadzone::ParseEnv("", p) && !deadzone::ParseEnv("abc", p) && !deadzone::ParseEnv("12x", p));
  static_assert(deadzone::kDefault >= deadzone::kMin && deadzone::kDefault <= deadzone::kMax);
}

MINITEST_MAIN()
