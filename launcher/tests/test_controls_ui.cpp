// The Controls view's pure logic (glyph_style.h): face-button naming per style, [controls] glyphs parse / round trip, tab stepping and the
// slide's panel offsets (ADR 0039 addendum). No drawing.
#include "controls.h"
#include "glyph_style.h"
#include "minitest.h"

#include <process.h>
#include <filesystem>
#include <string>

using namespace glyphstyle;

TEST(glyph_style_parses_the_ini_value_and_defaults_to_xbox) {
  CHECK(Parse(L"xbox") == Style::Xbox);
  CHECK(Parse(L"playstation") == Style::PlayStation);
  CHECK(Parse(L"PlayStation") == Style::PlayStation);
  CHECK(Parse(L"  PS5 ") == Style::PlayStation);
  CHECK(Parse(L"ps4") == Style::PlayStation);
  CHECK(Parse(L"1") == Style::PlayStation);
  CHECK(Parse(L"") == Style::Xbox);        // (a missing key)
  CHECK(Parse(L"nintendo") == Style::Xbox);  // (garbage)
  CHECK(Parse(IniValue(Style::Xbox)) == Style::Xbox);
  CHECK(Parse(IniValue(Style::PlayStation)) == Style::PlayStation);
  CHECK_EQ(ToInt(FromInt(0)), 0);
  CHECK_EQ(ToInt(FromInt(1)), 1);
  CHECK_EQ(ToInt(FromInt(7)), 0);  // (out of range: Xbox)
}

TEST(face_buttons_and_menu_buttons_are_named_per_style) {
  CHECK(std::wstring(FaceSymbol(Style::Xbox, 0)) == L"A");
  CHECK(std::wstring(FaceSymbol(Style::Xbox, 3)) == L"Y");
  CHECK(std::wstring(FaceSymbol(Style::PlayStation, 0)) == L"✕");  // A = Cross
  CHECK(std::wstring(FaceSymbol(Style::PlayStation, 1)) == L"○");  // B = Circle
  CHECK(std::wstring(FaceSymbol(Style::PlayStation, 2)) == L"□");  // X = Square
  CHECK(std::wstring(FaceSymbol(Style::PlayStation, 3)) == L"△");  // Y = Triangle
  CHECK(std::wstring(FaceName(Style::PlayStation, 0)) == L"Cross");
  CHECK(std::wstring(FaceName(Style::PlayStation, 3)) == L"Triangle");
  CHECK(std::wstring(FaceName(Style::Xbox, 2)) == L"X");
  CHECK(std::wstring(FaceSymbol(Style::Xbox, 9)) == L"Y");  // (clamped)
  CHECK(std::wstring(StartName(Style::Xbox)) == L"Start");
  CHECK(std::wstring(BackName(Style::Xbox)) == L"Back");
  CHECK(std::wstring(StartName(Style::PlayStation)) == L"Options");
  CHECK(std::wstring(BackName(Style::PlayStation)) == L"Create");
}

TEST(glyph_style_is_label_only_and_round_trips_through_hp2native_ini) {
  std::filesystem::path dir = std::filesystem::path(HP2_TEST_DATA_DIR) / std::to_string(_getpid());
  std::filesystem::remove_all(dir);  // (a reused process id must not find an old ini)
  std::filesystem::create_directories(dir);
  const std::wstring ini = (dir / L"hp2native.ini").wstring();
  ctl::Config c;
  CHECK_EQ(c.glyphStyle, 0);  // default Xbox
  c.glyphStyle = 1;
  c.padLayout = ctl::kModern;
  ctl::Save(ini, c);
  const ctl::Config back = ctl::Load(ini);
  CHECK_EQ(back.glyphStyle, 1);
  CHECK_EQ(back.padLayout, ctl::kModern);  // the mapping is untouched by the labels
  CHECK_EQ(ctl::GlyphStyle(), 1);          // (Load sets the style the legends draw)
  c.glyphStyle = 0;
  ctl::Save(ini, c);
  CHECK_EQ(ctl::Load(ini).glyphStyle, 0);
  CHECK_EQ(ctl::GlyphStyle(), 0);
  ctl::SetGlyphStyle(5);  // (out of range: Xbox)
  CHECK_EQ(ctl::GlyphStyle(), 0);
}

TEST(tabs_step_one_at_a_time_and_stop_at_the_ends) {
  CHECK_EQ(kTabCount, 4);
  CHECK_EQ(TabStep(0, 1), 1);
  CHECK_EQ(TabStep(1, 1), 2);
  CHECK_EQ(TabStep(2, 1), 3);
  CHECK_EQ(TabStep(3, 1), 3);   // RB on Custom: stays
  CHECK_EQ(TabStep(0, -1), 0);  // LB on Classic: stays
  CHECK_EQ(TabStep(3, -1), 2);
  CHECK_EQ(TabStep(2, 9), 3);
}

TEST(slide_panels_sit_one_width_apart_and_only_neighbours_show) {
  CHECK_EQ(PanelOffset(1, 1.0f, 980.0f), 0.0f);      // settled: the chosen panel fills the area
  CHECK_EQ(PanelOffset(2, 1.0f, 980.0f), 980.0f);    // the next one waits at the right
  CHECK_EQ(PanelOffset(0, 1.0f, 980.0f), -980.0f);   // the previous one at the left
  CHECK_EQ(PanelOffset(2, 1.5f, 100.0f), 50.0f);     // half way from Modern to Keyboard
  CHECK(PanelVisible(1, 1.0f));
  CHECK(!PanelVisible(0, 1.0f) && !PanelVisible(2, 1.0f));
  CHECK(PanelVisible(1, 1.5f) && PanelVisible(2, 1.5f));
  CHECK(!PanelVisible(3, 1.5f));
}

MINITEST_MAIN()
