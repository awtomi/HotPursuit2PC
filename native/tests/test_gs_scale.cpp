// Internal resolution limits (ADR 0020): the largest scale that fits Direct3D 11's texture size limit.
#include "minitest.h"
#include "gs_scale.h"

namespace {
constexpr int kH = 1024, kL = gpuscale::kLimit11;
}

TEST(a_640_wide_target_fits_at_16x) {
  CHECK(gpuscale::Fits(10, kH, 16, kL));
  CHECK_EQ(gpuscale::Fit(16, 10, kH, kL), 16);
}

TEST(a_4096_wide_target_falls_to_4x) {
  CHECK_EQ(gpuscale::Fit(16, 64, kH, kL), 4);  // 65536 px at 16x
  CHECK_EQ(gpuscale::Fit(8, 64, kH, kL), 4);   // 32768 px at 8x
  CHECK_EQ(gpuscale::Fit(4, 64, kH, kL), 4);   // 16384 px exactly
}

TEST(the_limit_is_inclusive) {
  CHECK(gpuscale::Fits(16, kH, 16, kL));    // 1024 * 16 = 16384 wide and high
  CHECK(!gpuscale::Fits(17, kH, 16, kL));   // 17408
  CHECK(!gpuscale::Fits(10, kH + 1, 16, kL));
}

TEST(a_scale_between_falls_to_the_next_listed_one) {
  CHECK_EQ(gpuscale::Fit(6, 43, kH, kL), 4);  // 43 * 64 * 6 = 16512
  CHECK_EQ(gpuscale::Fit(6, 42, kH, kL), 6);  // 16128
}

TEST(native_size_always_fits) {
  CHECK_EQ(gpuscale::Fit(1, 64, kH, kL), 1);
  CHECK_EQ(gpuscale::Fit(1, 64, 100000, 1), 1);  // (even beyond any limit: the floor)
}

TEST(feature_level_10_has_half_the_limit) {
  CHECK_EQ(gpuscale::Fit(16, 10, kH, gpuscale::kLimit10), 8);
}

TEST(lower_steps_down_the_list) {
  CHECK_EQ(gpuscale::Lower(16), 8);
  CHECK_EQ(gpuscale::Lower(6), 4);
  CHECK_EQ(gpuscale::Lower(2), 1);
  CHECK_EQ(gpuscale::Lower(1), 1);
}

TEST(only_a_success_with_an_object_is_an_allocation) {
  CHECK(gpuscale::Allocated(0, true));
  CHECK(!gpuscale::Allocated(0, false));
  CHECK(!gpuscale::Allocated(static_cast<long>(0x8007000E), false));  // E_OUTOFMEMORY
  CHECK(!gpuscale::Allocated(static_cast<long>(0x887A0005), true));   // DXGI_ERROR_DEVICE_REMOVED
}

MINITEST_MAIN()
