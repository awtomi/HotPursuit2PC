// First-run defaults: no settings in hp2native.ini -> the recommended preset; settings present -> untouched (header only).
#include "adapter_pick.h"
#include "first_run.h"

#include <filesystem>
#include <process.h>
#include <string>

#include "minitest.h"

static hw::HwProfile LowEndPc() {  // 2 cores, 4 GB, integrated GPU, 768p screen
  hw::HwProfile h;
  h.screenH = 768;
  h.vramDedicated = 256ull << 20;
  h.integrated = true;
  h.physicalCores = 2;
  h.ramBytes = 4ull << 30;
  return h;
}

TEST(existing_settings_are_left_alone) {
  CHECK(!firstrun::Decide(true, LowEndPc()).apply);
  CHECK(!firstrun::Decide(true, hw::HwProfile{}).apply);
}

TEST(weak_pc_first_run_gets_the_recommended_preset_not_the_heavy_defaults) {
  const firstrun::Plan p = firstrun::Decide(false, LowEndPc());
  CHECK(p.apply);
  CHECK(p.wholePreset);
  CHECK(p.preset == hw::Recommend(LowEndPc()).preset);
  CHECK(p.preset <= hw::Preset::Low);
  CHECK_EQ(p.values.resolution, hw::PresetFor(p.preset, 768).resolution);
  CHECK(p.values.resolution < 3);  // below 4x
  // What a first run writes is Automatic (values.resolution is only the preset's own number); on this PC that is 1x.
  CHECK_EQ(p.resolution, autoscale::kIndex);
  CHECK_EQ(autoscale::Scale(768, 110, autoscale::Hardware(LowEndPc())), 1);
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
  CHECK_EQ(p.resolution, autoscale::kIndex);  // (what is written; 3x on this screen, table 3x / 4x / 6x)
  CHECK_EQ(autoscale::Scale(h.screenH, 0, autoscale::Hardware(h)), 3);
}

TEST(no_new_preset_is_introduced) { CHECK_EQ(hw::kPresetCount, 5); }

TEST(the_card_in_use_is_the_high_performance_one_with_direct3d_11) {
  gpuadapter::Card integrated, discrete;
  integrated.name = L"integrated", integrated.dedicated = 128ull << 20, integrated.level = 111;
  discrete.name = L"discrete", discrete.dedicated = 8ull << 30, discrete.level = 120;
  CHECK(gpuadapter::InUse(&discrete, &integrated, false) == &discrete);
  CHECK(gpuadapter::InUse(&discrete, &integrated, true) == &integrated);   // HP2_ADAPTER=default
  CHECK(gpuadapter::InUse(nullptr, &integrated, false) == &integrated);
  discrete.level = 101;                                                   // no 11.0: the game falls back too
  CHECK(gpuadapter::InUse(&discrete, &integrated, false) == &integrated);
  CHECK(gpuadapter::InUse(nullptr, nullptr, false) == nullptr);
}

TEST(card_names_are_shortened_or_left_out) {
  CHECK(gpuadapter::ShortName(L"NVIDIA GeForce RTX 5070 Ti") == L"RTX 5070 Ti");
  CHECK(gpuadapter::ShortName(L"Intel(R) UHD Graphics 620") == L"UHD Graphics 620");
  CHECK(gpuadapter::ShortName(L"Some Very Long Display Adapter Name").empty());
}

TEST(a_first_run_without_the_launcher_reads_the_card) {
  gpuadapter::Card old;
  old.dedicated = 512ull << 20, old.level = 101;
  hw::HwProfile p;
  p.screenH = 1080, p.physicalCores = 8, p.ramBytes = 16ull << 30;
  gpuadapter::Apply(old, p);
  CHECK(firstrun::Decide(false, p).preset == hw::Preset::Minimum);
  old.level = 0;  // no device at all
  gpuadapter::Apply(old, p);
  CHECK(firstrun::Decide(false, p).preset == hw::Preset::Minimum);
  old.level = 110;
  gpuadapter::Apply(old, p);
  CHECK(firstrun::Decide(false, p).preset == hw::Preset::Low);
}

TEST(the_no_direct3d_11_message_shows_once_per_card) {
  const std::filesystem::path dir = std::filesystem::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / ("test-gpu-msg-" + std::to_string(_getpid()));
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir);
  const std::wstring ini = (dir / "hp2native.ini").wstring();
  CHECK(gpuadapter::FirstNoDirect3D11(ini.c_str(), L"Old card 101"));
  CHECK(!gpuadapter::FirstNoDirect3D11(ini.c_str(), L"Old card 101"));
  CHECK(gpuadapter::FirstNoDirect3D11(ini.c_str(), L"Other card 100"));
}

MINITEST_MAIN()
