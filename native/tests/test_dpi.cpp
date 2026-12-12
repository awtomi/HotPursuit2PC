// dpi_util.h: DPI scaling and the WM_DPICHANGED policy (header only).
#include "minitest.h"

#include "dpi_util.h"

TEST(scale_for_dpi_rounds_to_nearest) {
  CHECK_EQ(dpiutil::ScaleForDpi(100, 96), 100);
  CHECK_EQ(dpiutil::ScaleForDpi(100, 144), 150);
  CHECK_EQ(dpiutil::ScaleForDpi(100, 192), 200);
  CHECK_EQ(dpiutil::ScaleForDpi(1, 120), 1);   // 1.25
  CHECK_EQ(dpiutil::ScaleForDpi(3, 120), 4);   // 3.75
  CHECK_EQ(dpiutil::ScaleForDpi(-100, 144), -150);
  CHECK_EQ(dpiutil::ScaleForDpi(100, 0), 100);  // unknown dpi = 96
}

TEST(dpi_changed_never_resizes_full_screen) {
  CHECK(dpiutil::UseSuggestedRect(false));
  CHECK(!dpiutil::UseSuggestedRect(true));
  CHECK_EQ(dpiutil::DpiFromWParam(0x00900090u), 144u);  // LOWORD = x dpi
}

MINITEST_MAIN()
