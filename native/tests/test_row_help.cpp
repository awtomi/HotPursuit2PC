// F1 menu row descriptions (row_help.h, ADR 0037 addendum): every row id has one, each is translated into all 6 languages and fits the
// 110-character budget. Pure code: no window, no drawing.
#include "minitest.h"

#include <cstring>
#include <string>

#include "i18n.h"
#include "row_help.h"

namespace {
// every row id of the F1 menu (the kItems keys, the HD / card / reduce rows, the sliders, the actions and the footer)
const wchar_t* const kExpectedIds[] = {
    L"renderer", L"resolution", L"framerate", L"fullscreen", L"monitor", L"vsync", L"filter", L"aspect_ratio", L"side_bars", L"hud_edges", L"letterbox_wide",
    L"anisotropic", L"hd_textures", L"sharpen", L"scanlines", L"antialiasing", L"controller_layout", L"language", L"mouse_menus", L"lowres_dust",
    L"startup_controls", L"reduce_motion", L"master_volume", L"music", L"sound_effects", L"radio_speech", L"deadzone", L"rumble",
    L"show_card", L"quit", L"apply", L"back"};
}  // namespace

TEST(every_menu_row_has_a_description_in_all_languages_within_budget) {
  for (const wchar_t* id : kExpectedIds) {
    const wchar_t* en = rowhelp::Find(id);
    CHECK(en != nullptr);
    if (!en) continue;
    for (int lang = 0; lang < i18n::kLangCount; ++lang) {
      i18n::Set(lang);
      const std::wstring t = i18n::T(en);
      CHECK(!t.empty());
      CHECK(t.size() <= static_cast<std::size_t>(rowhelp::kMaxChars));
      if (lang != i18n::kEnglish) CHECK(t != en);  // translated, not the English fallback
    }
  }
  i18n::Set(i18n::kEnglish);
}

TEST(description_table_has_no_duplicate_or_unknown_ids) {
  const int n = static_cast<int>(sizeof rowhelp::kEntries / sizeof rowhelp::kEntries[0]);
  CHECK_EQ(n, static_cast<int>(sizeof kExpectedIds / sizeof kExpectedIds[0]));
  for (int i = 0; i < n; ++i)
    for (int j = i + 1; j < n; ++j) CHECK(std::wcscmp(rowhelp::kEntries[i].id, rowhelp::kEntries[j].id) != 0);
}

MINITEST_MAIN()
