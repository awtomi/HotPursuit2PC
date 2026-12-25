// [graphics] lowres_dust (ADR 0046): on unless the player's ini says 0; HP2_LOWRES_DUST wins over the ini. CTest points the
// data root at a folder under the project's scratch folder, so no player's settings are read or written.
#include "minitest.h"
#include <windows.h>

#include <cwchar>
#include <filesystem>
#include <string>

#include "gs_lowres.h"
#include "hw_budget.h"
#include "overlay.h"

namespace fs = std::filesystem;

TEST(low_resolution_dust_is_on_unless_the_player_turned_it_off) {
  // CTest sets HP2_DATA_DIR (the root is read once, maybe before main): never anybody's own settings.
  const std::wstring ini = ui::IniPath();
  REQUIRE(ini.find(L"lowres-default-tests") != std::wstring::npos);
  std::error_code ec;
  fs::create_directories(fs::path(ini).parent_path(), ec);
  fs::remove(ini, ec);

  CHECK_EQ(ui::Load().lowResDust, 1);  // no file
  WritePrivateProfileStringW(L"graphics", L"resolution", L"5", ini.c_str());
  CHECK_EQ(ui::Load().lowResDust, 1);  // an ini from before the key
  WritePrivateProfileStringW(L"graphics", L"lowres_dust", L"0", ini.c_str());
  ui::Settings s = ui::Load();
  CHECK_EQ(s.lowResDust, 0);
  ui::Save(s);
  CHECK_EQ(ui::Load().lowResDust, 0);  // saving other settings keeps the choice
  s.lowResDust = 1;
  ui::Save(s);
  CHECK_EQ(static_cast<int>(GetPrivateProfileIntW(L"graphics", L"lowres_dust", 7, ini.c_str())), 1);

  bool listed = false;  // the row the F1 menu and the launcher change
  for (int i = 0; i < ui::SettingCount(); ++i) listed |= std::wcscmp(ui::Setting(i).key, L"lowres_dust") == 0 && ui::Setting(i).field == &ui::Settings::lowResDust;
  CHECK(listed);
  CHECK(std::wcscmp(ui::Setting(17).key, L"lowres_dust") == 0);  // the launcher's settings rows name entries by index
  fs::remove(ini, ec);
}

TEST(the_environment_wins_over_the_setting) {
  CHECK(lowres::Wanted(nullptr, true));
  CHECK(!lowres::Wanted(nullptr, false));
  CHECK(!lowres::Wanted("0", true));
  CHECK(lowres::Wanted("1", false));
  CHECK(lowres::Wanted("", true));
  CHECK(!lowres::Wanted("x", false));
}

TEST(automatic_resolution_is_one_more_value_and_an_old_ini_reads_as_before) {
  const std::wstring ini = ui::IniPath();
  REQUIRE(ini.find(L"lowres-default-tests") != std::wstring::npos);
  std::error_code ec;
  fs::remove(ini, ec);
  hw::HwProfile strong;
  strong.vramDedicated = 8ull << 30;
  strong.featureLevel = 110;
  strong.physicalCores = 8;
  strong.ramBytes = 16ull << 30;
  ui::SetAutoHardware(strong);
  ui::SetOutputHeight(1440);
  const auto number = [&](const wchar_t* key) { return static_cast<int>(GetPrivateProfileIntW(L"graphics", key, -1, ini.c_str())); };

  CHECK_EQ(ui::Load().resolution, 3);  // no file: the default stays 4x (automatic is written by the first run only)
  WritePrivateProfileStringW(L"graphics", L"resolution", L"5", ini.c_str());
  ui::Settings s = ui::Load();
  CHECK_EQ(s.resolution, 5);
  ui::Save(s);
  CHECK_EQ(number(L"resolution"), 5);
  CHECK_EQ(number(L"resolution_automatic"), -1);  // no new key in an existing file

  s.resolution = 7;
  CHECK_EQ(ui::ResolutionScale(s), 4);
  ui::Save(s);
  CHECK_EQ(number(L"resolution"), 3);  // an older version reads 4x
  CHECK_EQ(number(L"resolution_automatic"), 4);
  CHECK_EQ(ui::Load().resolution, 7);
  int row = 0;
  while (ui::Setting(row).field != &ui::Settings::resolution) ++row;
  CHECK(ui::ValueText(s, row) == L"Automatic (4x)");  // the diagnostics text, never "16x"
  ui::SetOutputHeight(1080);
  CHECK_EQ(ui::ResolutionScale(s), 3);
  WritePrivateProfileStringW(L"graphics", L"resolution", L"0", ini.c_str());  // changed by something else: that wins
  CHECK_EQ(ui::Load().resolution, 0);
  s.resolution = 1;
  ui::Save(s);
  CHECK_EQ(number(L"resolution_automatic"), -1);
  ui::SetOutputHeight(0);
  fs::remove(ini, ec);
}

MINITEST_MAIN()
