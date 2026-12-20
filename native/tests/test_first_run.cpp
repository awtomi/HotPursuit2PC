// First-run defaults: no settings in hp2native.ini -> the recommended preset; settings present -> untouched (header only).
#include "first_run.h"

#include "minitest.h"

static hw::HwProfile Celeron() {  // 2 cores, 4 GB, integrated GPU, 768p screen
  hw::HwProfile h;
  h.screenH = 768;
  h.vramDedicated = 256ull << 20;
  h.integrated = true;
  h.physicalCores = 2;
  h.ramBytes = 4ull << 30;
  return h;
}

TEST(existing_settings_are_left_alone) {
  CHECK(!firstrun::Decide(true, Celeron()).apply);
  CHECK(!firstrun::Decide(true, hw::HwProfile{}).apply);
}

TEST(weak_pc_first_run_gets_the_recommended_preset_not_the_heavy_defaults) {
  const firstrun::Plan p = firstrun::Decide(false, Celeron());
  CHECK(p.apply);
  CHECK(p.wholePreset);
  CHECK(p.preset == hw::Recommend(Celeron()).preset);
  CHECK(p.preset <= hw::Preset::Low);
  CHECK_EQ(p.values.resolution, hw::PresetFor(p.preset, 768).resolution);
  CHECK(p.values.resolution < 3);  // below 4x
  CHECK(p.values.aniso < 4);       // below 16x
}

TEST(strong_pc_limited_only_by_the_screen_keeps_the_defaults_but_fits_the_resolution) {
  hw::HwProfile h;
  h.screenH = 1080;
  h.physicalCores = 8;
  h.ramBytes = 16ull << 30;
  const firstrun::Plan p = firstrun::Decide(false, h);
  CHECK(p.apply);
  CHECK(!p.wholePreset);
  CHECK_EQ(p.values.resolution, hw::PresetFor(hw::Recommend(h).preset, 1080).resolution);
}

TEST(no_new_preset_is_introduced) { CHECK_EQ(hw::kPresetCount, 5); }

MINITEST_MAIN()
