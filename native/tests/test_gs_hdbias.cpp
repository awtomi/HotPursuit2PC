// Regression: the asphalt LOD bias must not touch the integer HD scale (it made int(hd.x) >> level index the replacement as 1x: UI stripes).
#include <cmath>

#include "minitest.h"
#include "gs_scale.h"

namespace {
// The state the draw path produces for a prim type: hd.x and the bias carried in ink0.x.
struct Draw { float hdx, ink0x; };
Draw Make(float scale, int primType, float kb) {
  Draw d{scale, 0.f};
  if (primType >= 3 && primType <= 5) d.ink0x = gpuscale::AsphaltLodBias(kb);
  return d;
}
}  // namespace

TEST(hd_scale_is_unchanged_for_every_prim_type) {
  for (int prim = 0; prim <= 6; ++prim)
    for (float kb : {0.f, 1.f, 2.5f, 7.f, -4.f})
      for (float s : {1.f, 2.f, 4.f, 8.f}) CHECK_EQ(Make(s, prim, kb).hdx, s);  // old code: s * 2^bias for prim 3-5 (e.g. 4 -> ~1.41)
}

TEST(bias_is_the_clamped_kb_minus_one_and_a_half) {
  for (float kb = -6.f; kb <= 8.f; kb += 0.0625f) {
    const float e = std::fmin(std::fmax(kb - 1.5f, -3.0f), -0.75f);
    CHECK_EQ(gpuscale::AsphaltLodBias(kb), e);
    CHECK(gpuscale::AsphaltLodBias(kb) >= -3.0f && gpuscale::AsphaltLodBias(kb) <= -0.75f);
  }
  CHECK_EQ(Make(4.f, 2, 3.f).ink0x, 0.f);  // non-strip prims carry no bias
}

TEST(texel_index_k_equals_the_integer_scale) {
  for (int scale : {1, 2, 4, 8})
    for (float kb = 0.f; kb <= 4.f; kb += 0.25f) {
      const Draw d = Make(static_cast<float>(scale), 4, kb);
      for (int level = 0; (scale >> level) > 0; ++level) {
        CHECK_EQ(static_cast<int>(d.hdx) >> level, scale >> level);
        CHECK(static_cast<int>(d.hdx) >> level != 0);
      }
      // (the old multiplication, hdx = scale * exp2(bias), gives int(4 * 0.35..0.59) = 1 for scale 4: k != scale, which this test rejects)
      const int oldK = static_cast<int>(scale * std::exp2(d.ink0x));
      if (scale >= 4) CHECK(oldK != scale);
      // same footprint as before: hd.x * 2^bias == the old biased hd.x
      CHECK(std::fabs(d.hdx * std::exp2(d.ink0x) - scale * std::exp2(d.ink0x)) < 1e-6f);
    }
}

MINITEST_MAIN()
