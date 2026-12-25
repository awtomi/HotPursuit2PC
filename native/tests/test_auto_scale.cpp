// Automatic internal resolution (auto_scale.h): the scale for a screen height, the hardware's cap, and the ini mark.
// THE TABLE CHECKED HERE: 3x at 1080p, 4x at 1440p, 6x at 4K (Tomi, plan 1A). Changing autoscale::kTable changes these numbers.
#include "auto_scale.h"

#include "minitest.h"

using autoscale::Scale;
using hw::Preset;

TEST(table_3x_4x_6x_the_three_confirmed_screens) {
  CHECK_EQ(Scale(1080, 110, Preset::Ultra), 3);
  CHECK_EQ(Scale(1440, 110, Preset::Ultra), 4);
  CHECK_EQ(Scale(2160, 110, Preset::Ultra), 6);
}

TEST(other_screens_and_odd_window_sizes) {
  CHECK_EQ(Scale(720, 110, Preset::Ultra), 2);
  CHECK_EQ(Scale(768, 110, Preset::Ultra), 2);
  CHECK_EQ(Scale(1200, 110, Preset::Ultra), 3);
  CHECK_EQ(Scale(1600, 110, Preset::Ultra), 4);  // ultrawide: the height decides
  CHECK_EQ(Scale(1050, 110, Preset::Ultra), 3);
  CHECK_EQ(Scale(1, 110, Preset::Ultra), 1);
  CHECK_EQ(Scale(448, 110, Preset::Ultra), 1);
  CHECK_EQ(Scale(449, 110, Preset::Ultra), 2);
  CHECK_EQ(Scale(896, 110, Preset::Ultra), 2);
  CHECK_EQ(Scale(897, 110, Preset::Ultra), 3);
  CHECK_EQ(Scale(1344, 110, Preset::Ultra), 3);
  CHECK_EQ(Scale(1345, 110, Preset::Ultra), 4);
  CHECK_EQ(Scale(1792, 110, Preset::Ultra), 4);
  CHECK_EQ(Scale(1793, 110, Preset::Ultra), 6);  // there is no 5x
  CHECK_EQ(Scale(4320, 110, Preset::Ultra), 6);  // above 4K: the top of the table
  CHECK_EQ(Scale(0, 110, Preset::Ultra), 3);     // unknown: as 1080p
  CHECK_EQ(Scale(-5, 0, Preset::Ultra), 3);
}

TEST(the_hardware_caps_it) {
  CHECK_EQ(Scale(2160, 110, Preset::High), 4);
  CHECK_EQ(Scale(2160, 110, Preset::Medium), 2);
  CHECK_EQ(Scale(2160, 110, Preset::Low), 1);
  CHECK_EQ(Scale(2160, 110, Preset::Minimum), 1);
  CHECK_EQ(Scale(720, 110, Preset::High), 2);  // a cap never raises
  CHECK_EQ(Scale(2160, 101, Preset::Ultra), 1);
  CHECK_EQ(Scale(2160, 0, Preset::Ultra), 6);  // unknown level gates nothing
}

TEST(the_hardware_preset_ignores_the_screen) {
  hw::HwProfile h;
  h.screenH = 720;
  h.vramDedicated = 8ull << 30;
  h.physicalCores = 8;
  h.ramBytes = 16ull << 30;
  CHECK(autoscale::Hardware(h) == Preset::Ultra);
  h.physicalCores = 4;
  CHECK(autoscale::Hardware(h) == Preset::Medium);
}

TEST(a_resolution_the_player_set_keeps_winning) {
  for (int i = 0; i < autoscale::kIndex; ++i) {
    CHECK_EQ(autoscale::FromIni(i, 0), i);                                    // every ini written before
    CHECK_EQ(autoscale::FromIni(i, i + 1), autoscale::kIndex);                // automatic
    CHECK_EQ(autoscale::FromIni(i, (i + 1) % autoscale::kIndex + 1), i);      // changed after it was marked
  }
  CHECK_EQ(autoscale::IndexOf(1), 0);
  CHECK_EQ(autoscale::IndexOf(3), 2);
  CHECK_EQ(autoscale::IndexOf(6), 4);
}

MINITEST_MAIN()
