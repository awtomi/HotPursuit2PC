// Label fit (label_fit.h) with an injected fake measure, over the long strings of all six languages (the real i18n tables).
#include <cmath>
#include <string>

#include "i18n.h"
#include "label_fit.h"
#include "minitest.h"

using namespace hp2style;

namespace {
// Fake measure: a fixed advance per character, 0.5 em; wide letters do not exist, so the maths is exact.
float Fake(const std::wstring& s, float size) { return static_cast<float>(s.size()) * size * 0.5f; }

const wchar_t* const kLong[] = {
    L"Estimated time left: {0}", L"Retry Low-Quality Textures ({0})", L"All generated textures already meet the target quality.",
    L"Retrying low-quality textures: {0} of {1}", L"Auto (fit screen)", L"Window Mode", L"Windowed", L"Maximized", L"Fullscreen",
    L"Send Feedback", L"Modern menu buttons", L"Xbox (A/B)", L"PS2 (A/Y)", L"Estimated time: {0}", L"Interface Scale",
    L"Master Volume", L"Music Volume", L"Effects Volume", L"Radio Volume", L"Audio", L"Master volume", L"Sound effects", L"Radio and speech", L"Stick Deadzone", L"Vibration", L"Restore Default Icon",
};
}  // namespace

TEST(a_string_that_fits_is_returned_unchanged) {
  const FitResult r = FitLabel(L"Hello", 100.0f, 20.0f, Fake);
  CHECK(r.text == L"Hello");
  CHECK_EQ(r.size, 20.0f);
  CHECK(!r.shrunk && !r.ellipsized);
}

TEST(a_slightly_long_string_shrinks_but_not_below_78_percent) {
  const std::wstring s(10, L'x');  // 10 * 20 * 0.5 = 100 wide at 20
  const FitResult r = FitLabel(s, 90.0f, 20.0f, Fake);
  CHECK(r.shrunk && !r.ellipsized);
  CHECK(r.size >= 20.0f * 0.78f - 1e-4f && r.size < 20.0f);
  CHECK(Fake(r.text, r.size) <= 90.0f + 1e-3f);
}

TEST(a_far_too_long_string_is_ellipsized_at_the_floor_size) {
  const std::wstring s(40, L'x');
  const FitResult r = FitLabel(s, 100.0f, 20.0f, Fake);
  CHECK(r.ellipsized);
  CHECK(std::abs(r.size - 20.0f * 0.78f) < 1e-3f);
  CHECK(r.text.back() == L'\u2026');
  CHECK(Fake(r.text, r.size) <= 100.0f + 1e-3f);
  CHECK(r.text.size() > 3);
}

TEST(ellipsize_handles_tiny_widths_and_trailing_spaces) {
  CHECK(EllipsizeToWidth(L"abc def ghi", 1.0f, 10.0f, Fake) == L"\u2026");
  const std::wstring e = EllipsizeToWidth(L"abc def ghi", 6.0f * 10.0f * 0.5f, 10.0f, Fake);  // room for 6 chars: "abc d" + dots, or less
  CHECK(e.back() == L'\u2026');
  CHECK(e.find(L" \u2026") == std::wstring::npos);
  CHECK(EllipsizeToWidth(L"abc", 100.0f, 10.0f, Fake) == L"abc");
}

TEST(new_keys_are_translated_in_every_language) {
  const wchar_t* const added[] = {L"Estimated time left: {0}", L"Retry Low-Quality Textures ({0})", L"All generated textures already meet the target quality.",
                                  L"Retrying low-quality textures: {0} of {1}", L"Auto (fit screen)", L"Window Mode", L"Windowed", L"Maximized", L"Fullscreen",
                                  L"Advanced",  // ("Versions" is the same word in French) L"Applies to 16:9 only",
                                  L"Press Enter (or A) to hide this group's options. Your choice is remembered.",
                                  L"Press Enter (or A) to show this group's options. Your choice is remembered.",
                                  L"{0} unreadable replacement(s) were skipped. Regenerate to fix.", L"Regenerate Skipped Textures",
                                  L"1 texture was made with the built-in filter. Generate Again redoes only the low-quality ones with Real-ESRGAN.",
                                  L"{0} textures were made with the built-in filter. Generate Again redoes only the low-quality ones with Real-ESRGAN.",
                                  L"Improve textures",
                                  L"Download Real-ESRGAN?",
                                  L"Then the HD textures are made at {0}x and prepared (about {1} GB). You can cancel at any time; press Improve textures again to go on.",
                                  L"Not enough free space for Real-ESRGAN and the HD textures: about {0} GB are needed.",
                                  L"Download cancelled. Nothing was changed.",
                                  L"The download is not the official file (SHA-256 differs). Nothing was installed. Try again."};
  const int saved = i18n::Get();
  for (int lang = 1; lang < i18n::kLangCount; ++lang) {
    i18n::Set(lang);
    for (const wchar_t* k : added) CHECK(std::wstring(i18n::T(k)) != k);
  }
  i18n::Set(saved);
}

TEST(ps2_button_name_select_stays_untranslated_while_the_footer_hint_is_translated) {
  const int saved = i18n::Get();
  for (int lang = 0; lang < i18n::kLangCount; ++lang) {
    i18n::Set(lang);
    CHECK(std::wstring(i18n::T(L"Select (button)")) == L"Select");
  }
  i18n::Set(i18n::kSpanish);
  CHECK(std::wstring(i18n::T(L"Select")) == L"Elegir");
  i18n::Set(saved);
}

TEST(every_long_label_fits_in_every_language_with_a_width_for_the_english_text) {
  const int saved = i18n::Get();
  for (int lang = 0; lang < i18n::kLangCount; ++lang) {
    i18n::Set(lang);
    for (const wchar_t* k : kLong) {
      const std::wstring shown = i18n::T(k);
      const float maxW = Fake(k, 21.0f) * 1.05f;  // the room the English text was laid out in
      const FitResult r = FitLabel(shown, maxW, 21.0f, Fake);
      CHECK(Fake(r.text, r.size) <= maxW + 1e-3f);
      CHECK(r.size >= 21.0f * 0.78f - 1e-3f);
      if (r.ellipsized) CHECK(r.text.back() == L'\u2026');
      if (!r.shrunk) CHECK(r.text == shown);
    }
  }
  i18n::Set(saved);
}

// The labels that used to be cut in the launcher (button / row / value columns), in every language, against the room their column gives them
// (in characters of the fake measure: 20 px, 10 px each): none needs an ellipsis, and no translation carries one of its own.
// (The real measure runs in `HotPursuit2Launcher --selftest --clip-audit <lang>`, one ctest per language: every screen, all four themes, Performance
// Mode on and off, Interface Scale 75 / 100 / 125 / 150 %; it fails on any "..." or text wider / taller than its rectangle.)
TEST(the_once_cut_labels_fit_in_every_language_without_an_ellipsis) {
  struct Case { const wchar_t* key; int chars; };
  const Case cases[] = {{L"Letterbox to screen edges (16:9)", 34}, {L"Export Backup", 24}, {L"Open Saves Folder", 26}, {L"Open Data Folder", 24},
                        {L"Desktop Shortcut", 24},          {L"Picture Quality", 16}, {L"Game UI Inspired", 34}, {L"Delete all HD textures", 24}};
  const int saved = i18n::Get();
  for (int lang = 0; lang < i18n::kLangCount; ++lang) {
    i18n::Set(lang);
    for (const Case& c : cases) {
      const std::wstring shown = i18n::T(c.key);
      const FitResult r = FitLabel(shown, static_cast<float>(c.chars) * 10.0f, 20.0f, Fake);
      CHECK(!r.ellipsized && !r.shrunk);
      CHECK(shown.find(L'\u2026') == std::wstring::npos);
    }
  }
  i18n::Set(saved);
}

// The startup controls card (ADR 0037 C): its row labels (230 design px column = 18 characters), the footer line (48) and the Settings / F1 row
// labels (32), in every language, none ellipsized or shrunk by the fake measure.
TEST(the_controls_card_texts_fit_their_budgets_in_every_language) {
  struct Case { const wchar_t* key; int chars; };
  const Case cases[] = {{L"Controls", 12},     {L"Accelerate", 18},   {L"Brake", 18},          {L"Steer", 18},         {L"Nitro", 18},
                        {L"Handbrake", 18},    {L"Look back", 18},    {L"Change view", 18},    {L"Pause", 18},         {L"Settings menu", 18},
                        {L"Switch tabs", 18},  {L"Screenshot", 18},   {L"Shown at every start - change in Controls", 48},
                        {L"Show controls card", 28}, {L"Controls card at start", 32},
                        {L"Reduce in-game animations", 32}};
  const int saved = i18n::Get();
  for (int lang = 0; lang < i18n::kLangCount; ++lang) {
    i18n::Set(lang);
    for (const Case& c : cases) {
      const std::wstring shown = i18n::T(c.key);
      CHECK(!shown.empty());
      CHECK(static_cast<int>(shown.size()) <= c.chars);
      const FitResult r = FitLabel(shown, static_cast<float>(c.chars) * 10.0f, 20.0f, Fake);
      CHECK(!r.ellipsized && !r.shrunk);
      if (lang == i18n::kSpanish && std::wstring(c.key) != L"Nitro") CHECK(shown != c.key);  // (a row is missing when Spanish still says the English key)
    }
  }
  i18n::Set(saved);
}

MINITEST_MAIN()
