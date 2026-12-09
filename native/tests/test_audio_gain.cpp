// Volume sliders: gain curve (silence at 0, unity at 100, monotonic), the per-buffer ramp and the environment parser (header only).
#include "audio_gain.h"

#include <cmath>
#include "minitest.h"

TEST(zero_is_silence_and_hundred_is_unity) {
  CHECK(audiogain::GainFromPercent(0) == 0.0f);
  CHECK(audiogain::GainFromPercent(100) == 1.0f);
}

TEST(out_of_range_percent_is_clamped_never_boosts) {
  CHECK(audiogain::GainFromPercent(-20) == 0.0f);
  CHECK(audiogain::GainFromPercent(250) == 1.0f);
}

TEST(curve_is_monotonic_and_perceptual) {
  float prev = -1;
  for (int p = 0; p <= 100; ++p) {
    const float g = audiogain::GainFromPercent(p);
    CHECK(g > prev);
    prev = g;
  }
  CHECK(audiogain::GainFromPercent(50) < 0.5f);  // quieter than linear in the middle
}

TEST(ramp_joins_buffers_without_a_step) {
  const std::uint32_t n = 256;
  CHECK(audiogain::RampAt(0.2f, 0.8f, 0, n) == 0.2f);
  CHECK(audiogain::RampAt(0.2f, 0.8f, n, n) == 0.8f);
  float prev = audiogain::RampAt(0.2f, 0.8f, 0, n);
  const float step = (0.8f - 0.2f) / static_cast<float>(n);
  for (std::uint32_t f = 1; f < n; ++f) {
    const float g = audiogain::RampAt(0.2f, 0.8f, f, n);
    CHECK(g > prev);
    CHECK(std::fabs((g - prev) - step) < 1e-5f);  // no jump inside the buffer
    prev = g;
  }
  CHECK(std::fabs(audiogain::RampAt(0.2f, 0.8f, n - 1, n) - 0.8f) <= step * 1.01f);  // the next buffer starts at 0.8: no jump between
  CHECK(audiogain::RampAt(0.5f, 0.5f, 100, n) == 0.5f);
  CHECK(audiogain::RampAt(1.0f, 0.0f, 0, 0) == 0.0f);
}

TEST(env_parser) {
  int p = -1;
  CHECK(!audiogain::ParseEnv(nullptr, p));
  CHECK(!audiogain::ParseEnv("", p));
  CHECK(audiogain::ParseEnv("0", p) && p == 0);
  CHECK(audiogain::ParseEnv("100", p) && p == 100);
  CHECK(audiogain::ParseEnv("400", p) && p == 100);
  CHECK(audiogain::ParseEnv("-3", p) && p == 0);
}

MINITEST_MAIN()
