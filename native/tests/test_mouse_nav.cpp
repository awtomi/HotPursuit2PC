// Mouse control of the game's menus (mouse_nav.h): row grouping, the orange test, orientation, hover, window <-> GS mapping.
#include <cmath>
#include <vector>

#include "minitest.h"
#include "mouse_nav.h"

namespace {
using mousenav::Glyph;
using mousenav::Layout;
using mousenav::Orient;

constexpr float kGrey[3] = {135.f, 135.f, 135.f}, kOrange[3] = {215.f, 100.f, 8.f};

// A string of `count` glyphs, 16 wide, 2 apart, from x, with its top at y and height h.
void Text(std::vector<Glyph>& v, float x, float y, int count, bool orange, float h = 24.f) {
  const float* c = orange ? kOrange : kGrey;
  for (int i = 0; i < count; ++i) {
    const float gx = x + static_cast<float>(i) * 18.f;
    v.push_back({gx, gx + 16.f, y, y + h, c[0], c[1], c[2]});
  }
}
Layout Build(const std::vector<Glyph>& v) {
  Layout l;
  mousenav::BuildLayout(v.data(), static_cast<int>(v.size()), l);
  return l;
}
// A vertical list: `n` single-run lines 51 px apart, the `sel`-th selected (-1 none).
std::vector<Glyph> List(int n, int sel, float x = 160.f, float y0 = 66.f) {
  std::vector<Glyph> v;
  for (int i = 0; i < n; ++i) Text(v, x, y0 + 51.f * static_cast<float>(i), 6 + i % 3, i == sel);
  return v;
}
}  // namespace

TEST(orange_is_the_selected_colour_only) {
  CHECK(mousenav::IsOrange(215.f, 100.f, 8.f));
  CHECK(mousenav::IsOrange(208.f, 96.f, 0.f));
  CHECK(mousenav::IsOrange(223.f, 111.f, 15.f));
  CHECK(!mousenav::IsOrange(135.f, 135.f, 135.f));
  CHECK(!mousenav::IsOrange(128.f, 128.f, 128.f));
  CHECK(!mousenav::IsOrange(143.f, 143.f, 143.f));
  CHECK(!mousenav::IsOrange(255.f, 255.f, 0.f));   // yellow
  CHECK(!mousenav::IsOrange(200.f, 0.f, 0.f));     // red
  CHECK(!mousenav::IsOrange(60.f, 30.f, 0.f));     // too dark
}

TEST(a_vertical_list_gives_one_row_per_line) {
  const Layout l = Build(List(4, 2));
  CHECK_EQ(l.n, 4);
  CHECK(l.orient == Orient::Vertical);
  CHECK_EQ(l.selected, 2);
  CHECK(!l.excluded);
  CHECK(l.rows[0].Cy() < l.rows[1].Cy() && l.rows[1].Cy() < l.rows[3].Cy());  // top to bottom
  CHECK(l.rows[2].selected && !l.rows[1].selected);
}

TEST(text_that_is_not_a_list_item_is_no_row) {
  std::vector<Glyph> v = List(3, 0);   // x 160, the first selected
  Text(v, 140, 320, 12, false, 20.f);  // a tagline: its edge and its centre are off the list's
  Text(v, 14, 398, 4, false, 26.f);    // the Help prompt in the corner
  const Layout l = Build(v);
  CHECK_EQ(l.n, 3);
  CHECK_EQ(l.selected, 0);
  CHECK(l.rows[2].Cy() < 250.f);
  // a centred list keeps all its rows: same centre, different widths
  std::vector<Glyph> c;
  Text(c, 200, 66, 4, true);
  Text(c, 164, 117, 8, false);
  Text(c, 182, 168, 6, false);
  const Layout cl = Build(c);
  CHECK_EQ(cl.n, 3);
  CHECK_EQ(cl.selected, 0);
}

TEST(rows_come_out_in_y_order_whatever_the_draw_order) {
  std::vector<Glyph> v;
  Text(v, 160, 168, 5, false);
  Text(v, 160, 66, 5, true);
  Text(v, 160, 117, 5, false);
  const Layout l = Build(v);
  CHECK_EQ(l.n, 3);
  CHECK_EQ(l.selected, 0);
  CHECK(std::fabs(l.rows[0].y0 - 66.f) < 0.01f && std::fabs(l.rows[2].y0 - 168.f) < 0.01f);
}

TEST(no_or_several_selected_rows_are_not_a_selection) {
  CHECK_EQ(Build(List(4, -1)).selected, -1);
  std::vector<Glyph> v = List(4, 1);
  Text(v, 160, 66, 3, true);  // a second orange line (the first row's own glyphs recoloured)
  v.erase(v.begin(), v.begin() + 6);
  Text(v, 160, 66, 6, true);
  CHECK_EQ(Build(v).selected, -2);
}

TEST(a_word_gap_inside_a_row_does_not_split_it) {
  std::vector<Glyph> v;
  Text(v, 160, 66, 4, true);
  Text(v, 160 + 4 * 18 + 6, 66, 5, true);  // 8 px gap after the first word: still one run (RunsJoin allows 10)
  Text(v, 160, 117, 6, false);
  const Layout l = Build(v);
  CHECK_EQ(l.n, 2);
  CHECK_EQ(l.rows[0].runs, 1);
  CHECK_EQ(l.rows[0].glyphs, 9);
}

TEST(selected_needs_40_percent_orange_glyphs) {
  std::vector<Glyph> v;
  Text(v, 160, 66, 4, true);    // 4 orange, 5 grey: 44%
  Text(v, 160 + 4 * 18, 66, 5, false);
  Text(v, 160, 117, 6, false);
  CHECK_EQ(Build(v).selected, 0);
  v.clear();
  Text(v, 160, 66, 3, true);    // 3 orange, 6 grey: 33%
  Text(v, 160 + 3 * 18, 66, 6, false);
  Text(v, 160, 117, 6, false);
  CHECK_EQ(Build(v).selected, -1);
}

TEST(a_selected_line_with_a_red_glow_copy_is_selected) {
  // at rest the selected line is drawn twice: the orange letters and a red copy under them (vertex colours 128,64,0 and 128,0,0)
  std::vector<Glyph> v;
  for (int i = 0; i < 8; ++i) {
    const float x = 160.f + static_cast<float>(i) * 18.f;
    v.push_back({x, x + 16.f, 117.f, 141.f, 128.f, 0.f, 0.f});
    v.push_back({x, x + 16.f, 117.f, 141.f, 128.f, 64.f, 0.f});
  }
  Text(v, 160, 66, 6, false);
  Text(v, 160, 168, 6, false);
  const Layout l = Build(v);
  CHECK_EQ(l.n, 3);
  CHECK_EQ(l.selected, 1);
}

TEST(an_orange_text_elsewhere_does_not_hide_the_lists_selection) {
  std::vector<Glyph> v = List(4, 1);     // x 160
  Text(v, 330, 380, 5, true);            // some orange HUD text far from the list's alignment
  const Layout l = Build(v);
  CHECK_EQ(l.selected, 1);
  CHECK_EQ(l.n, 4);
  // two orange lines of the list itself (a fade between two selections) stay ambiguous
  std::vector<Glyph> w = List(4, 1);
  Text(w, 160, 168, 8, true);
  w.erase(w.begin() + 6 + 7 + 8, w.begin() + 6 + 7 + 8 + 8);  // (the third line's grey copy goes: it is orange now)
  CHECK_EQ(Build(w).selected, -2);
}

TEST(a_pause_like_screen_keeps_only_its_items) {
  std::vector<Glyph> v;
  Text(v, 177, 91, 5, false, 40.f);    // PAUSE title, taller than the items
  Text(v, 168, 137, 6, true, 35.f);    // selected item, drawn larger and 10 columns left
  Text(v, 178, 175, 6, false, 30.f);
  Text(v, 178, 205, 6, false, 30.f);
  Text(v, 178, 302, 6, false, 30.f);
  Text(v, 399, 19, 8, true, 19.f);     // HUD orange text
  Text(v, 400, 250, 6, true, 19.f);
  const Layout l = Build(v);
  CHECK_EQ(l.n, 4);
  CHECK_EQ(l.selected, 0);
  CHECK(!l.excluded);
}

TEST(the_16x9_pause_menu_with_close_lines_and_edge_caps_is_one_list) {
  // measured (Pursuit pause, 16:9, 8x): items 29 apart and 30-33 high, the selected one with its red glow copy, and the row
  // bands' caps at the frame's right edge (505..512, 37 high) that chained two item lines into one
  std::vector<Glyph> v;
  Text(v, 177, 91, 5, false, 40.f);  // PAUSE title
  for (int i = 0; i < 8; ++i) {
    const float x = 174.f + static_cast<float>(i) * 18.f;
    v.push_back({x, x + 16.f, 139.f, 170.f, 128.f, 0.f, 0.f});
    v.push_back({x, x + 16.f, 139.f, 170.f, 128.f, 64.f, 0.f});
  }
  const float tops[6] = {168.f, 197.f, 226.f, 255.f, 284.f, 313.f};
  for (float y : tops) Text(v, 178, y, 7, false, 31.f);
  v.push_back({505.f, 512.f, 147.f, 184.f, 89.f, 93.f, 91.f});
  v.push_back({505.f, 512.f, 205.f, 242.f, 89.f, 93.f, 91.f});
  v.push_back({505.f, 512.f, 263.f, 300.f, 89.f, 93.f, 91.f});
  v.insert(v.begin(), Glyph{350.f, 354.f, 233.f, 282.f, 37.f, 40.f, 29.f});  // a sliver of the scene, drawn first
  const Layout l = Build(v);
  CHECK(l.orient == Orient::Vertical);
  CHECK_EQ(l.n, 7);
  CHECK_EQ(l.selected, 0);
  CHECK(!l.excluded);
  CHECK(l.rows[6].Cy() > 320.f);
}

TEST(a_dimmed_highlight_is_still_the_selected_row_and_a_row) {
  // pulse trough: the orange copy's green channel has faded (128,20,0) next to the red copy (128,0,0); the row is larger and sits
  // 12 columns left of the others, which is no list column unless the row is known to be the highlighted one
  std::vector<Glyph> v;
  Text(v, 177, 91, 5, false, 40.f);  // PAUSE title
  for (int i = 0; i < 8; ++i) {
    const float x = 166.f + static_cast<float>(i) * 18.f;
    v.push_back({x, x + 16.f, 139.f, 175.f, 128.f, 0.f, 0.f});
    v.push_back({x, x + 16.f, 139.f, 175.f, 128.f, 20.f, 0.f});
  }
  const float tops[5] = {168.f, 197.f, 226.f, 255.f, 313.f};
  for (float y : tops) Text(v, 178, y, 7, false, 31.f);
  const Layout l = Build(v);
  CHECK_EQ(l.n, 6);
  CHECK_EQ(l.selected, 0);
  CHECK(l.rows[0].Cy() < l.rows[1].Cy());
  // one more item below changes nothing
  std::vector<Glyph> w = v;
  Text(w, 178, 342, 7, false, 31.f);
  CHECK_EQ(Build(w).selected, 0);
}

TEST(a_held_selection_survives_a_dimmed_frame_only_with_the_same_rows) {
  const Layout good = Build(List(5, 2));
  Layout dim = Build(List(5, -1));
  CHECK_EQ(dim.selected, -1);
  CHECK(mousenav::HoldSelection(good, dim));
  CHECK_EQ(dim.selected, 2);
  CHECK_EQ(dim.n, 5);
  Layout fewer = Build(List(4, -1));  // the selected row went missing from the drawn rows: still the same rows
  CHECK(mousenav::HoldSelection(good, fewer));
  CHECK_EQ(fewer.selected, 2);
  CHECK_EQ(fewer.n, 5);
  Layout other = Build(List(5, -1, 200.f, 80.f));  // another list: a different screen
  CHECK(!mousenav::HoldSelection(good, other));
  CHECK_EQ(other.selected, -1);
  Layout shown = Build(List(5, 3));  // a frame that shows its own selection is never replaced
  CHECK(!mousenav::HoldSelection(good, shown));
  CHECK_EQ(shown.selected, 3);
}

TEST(the_now_playing_box_in_the_corner_does_not_win_over_the_menu_list) {
  // the main menu's list at the right (x 437..) and the track box at the bottom left with an orange line of its own
  std::vector<Glyph> v;
  Text(v, 440, 66, 3, false, 40.f);
  Text(v, 440, 117, 3, false, 40.f);
  Text(v, 440, 168, 3, false, 40.f);
  Text(v, 20, 332, 4, false, 19.f);
  Text(v, 20, 374, 5, true, 19.f);
  Text(v, 14, 398, 3, false, 26.f);
  const Layout l = Build(v);
  CHECK_EQ(l.n, 3);
  CHECK_EQ(l.selected, -1);  // (the list's own highlight is dimmed this frame; the box's orange line is not it)
  CHECK(l.rows[0].x0 > 400.f);
  // with the highlight up it is the list's
  std::vector<Glyph> w = v;
  for (int i = 0; i < 3; ++i) w[static_cast<std::size_t>(3 + i)] = Glyph{440.f + 18.f * static_cast<float>(i), 456.f + 18.f * static_cast<float>(i), 117.f, 157.f, 215.f, 100.f, 8.f};
  CHECK_EQ(Build(w).selected, 1);
  // a list that has nothing else on screen is still the box's
  std::vector<Glyph> only;
  Text(only, 20, 332, 4, false, 19.f);
  Text(only, 20, 374, 5, true, 19.f);
  Text(only, 14, 398, 3, false, 26.f);
  CHECK_EQ(Build(only).n, 3);
}

TEST(a_lone_orange_line_is_not_a_list) {
  std::vector<Glyph> v;
  Text(v, 400, 300, 6, true, 30.f);
  Text(v, 20, 100, 6, false, 30.f);
  CHECK_EQ(Build(v).n, 0);
}

TEST(the_screen_title_in_its_banner_is_no_row) {
  std::vector<Glyph> v;
  Text(v, 158, 7, 9, false, 57.f);   // "Main Menu" banner text, aligned with the list's left edge
  Text(v, 160, 66, 6, true);
  Text(v, 160, 117, 6, false);
  Text(v, 160, 168, 6, false);
  const Layout l = Build(v);
  CHECK_EQ(l.n, 3);
  CHECK_EQ(l.selected, 0);
  CHECK(l.rows[0].y0 >= 66.f);
}

TEST(a_dialogs_choices_are_a_horizontal_row_under_its_message) {
  std::vector<Glyph> v;
  Text(v, 150, 100, 12, false);          // the message
  Text(v, 150, 130, 10, false);          // its second line
  Text(v, 160, 220, 2, true);            // OK  (selected)
  Text(v, 300, 220, 6, false);           // Cancel
  const Layout l = Build(v);
  CHECK(l.orient == Orient::Horizontal);
  CHECK_EQ(l.n, 2);
  CHECK_EQ(l.selected, 0);
  CHECK(l.rows[0].Cx() < l.rows[1].Cx());
}

TEST(a_single_line_of_two_runs_is_horizontal) {
  std::vector<Glyph> v;
  Text(v, 150, 200, 4, false);
  Text(v, 300, 200, 6, true);
  const Layout l = Build(v);
  CHECK(l.orient == Orient::Horizontal);
  CHECK_EQ(l.n, 2);
  CHECK_EQ(l.selected, 1);
}

TEST(options_rows_with_a_label_and_a_value_stay_vertical) {
  std::vector<Glyph> v;
  for (int i = 0; i < 5; ++i) {
    Text(v, 90, 60.f + 40.f * static_cast<float>(i), 8, i == 2);   // label
    Text(v, 330, 60.f + 40.f * static_cast<float>(i), 2, i == 2);  // value
  }
  const Layout l = Build(v);
  CHECK(l.orient == Orient::Vertical);
  CHECK_EQ(l.n, 5);
  CHECK_EQ(l.selected, 2);
  CHECK_EQ(l.rows[2].runs, 2);
}

TEST(slider_knobs_do_not_select_every_row) {
  std::vector<Glyph> v;
  for (int i = 0; i < 6; ++i) {
    const float y = 68.f + 34.f * static_cast<float>(i);
    Text(v, 155, y, 10, i == 0);
    v.push_back({391.f, 392.5f, y + 5.f, y + 20.f, kOrange[0], kOrange[1], kOrange[2]});  // the knob: 2 glyphs, 3 px wide
    v.push_back({392.5f, 394.f, y + 5.f, y + 20.f, kOrange[0], kOrange[1], kOrange[2]});
  }
  const Layout l = Build(v);
  CHECK(l.orient == Orient::Vertical);
  CHECK_EQ(l.n, 6);
  CHECK_EQ(l.selected, 0);
  for (int i = 0; i < l.n; ++i) CHECK_EQ(l.rows[i].runs, 1);
}

TEST(value_arrows_of_the_selected_line_keep_the_list_vertical) {
  std::vector<Glyph> v;
  for (int i = 0; i < 5; ++i) {
    const float y = 70.f + 40.f * static_cast<float>(i);
    Text(v, 155, y, 8, i == 0);
    Text(v, 330, y, 6, false);
  }
  const float y = 70.f;
  for (const float x : {297.f, 490.f}) {  // the arrows: 2 glyphs, 10 px wide, grey
    v.push_back({x, x + 5.f, y + 4.f, y + 20.f, kGrey[0], kGrey[1], kGrey[2]});
    v.push_back({x + 5.f, x + 10.f, y + 4.f, y + 20.f, kGrey[0], kGrey[1], kGrey[2]});
  }
  const Layout l = Build(v);
  CHECK(l.orient == Orient::Vertical);
  CHECK_EQ(l.n, 5);
  CHECK_EQ(l.selected, 0);
}

TEST(hold_ignores_a_help_line_under_the_list) {
  const Layout good = Build(List(5, 2));
  std::vector<Glyph> v = List(4, -1);
  Text(v, 155, 320, 12, false, 20.f);
  Layout dim = Build(v);
  CHECK(mousenav::HoldSelection(good, dim));
  CHECK_EQ(dim.selected, 2);
  CHECK_EQ(dim.n, 5);
}

TEST(a_single_run_is_nothing_to_navigate) {
  std::vector<Glyph> v;
  Text(v, 150, 200, 8, true);
  const Layout l = Build(v);
  CHECK(l.orient == Orient::None);
  CHECK_EQ(l.n, 0);
}

TEST(too_many_rows_or_a_big_selected_row_are_excluded) {
  CHECK(!Build(List(16, 3, 100.f, 4.f)).excluded);
  const Layout many = Build(List(17, 3, 100.f, 2.f));
  CHECK(many.excluded);
  std::vector<Glyph> v;
  Text(v, 100, 66, 4, true, 70.f);  // an orange "line" 70 px tall: not text
  Text(v, 100, 140, 4, false);
  CHECK(Build(v).excluded);
  v.clear();
  Text(v, 20, 66, 24, true);  // 24 glyphs = 430 px wide
  Text(v, 20, 117, 4, false);
  CHECK(Build(v).excluded);
}

TEST(hover_picks_the_row_under_the_pointer) {
  const Layout l = Build(List(4, 0));  // rows y 66..90, 117..141, 168..192, 219..243
  CHECK_EQ(mousenav::HoverRow(l, 170.f, 75.f), 0);
  CHECK_EQ(mousenav::HoverRow(l, 170.f, 129.f), 1);
  CHECK_EQ(mousenav::HoverRow(l, 170.f, 232.f), 3);
  CHECK_EQ(mousenav::HoverRow(l, 170.f, 93.f), 0);    // 3 px below the glyphs: inside the 4 px pad
  CHECK_EQ(mousenav::HoverRow(l, 170.f, 100.f), -1);  // between the rows
  CHECK_EQ(mousenav::HoverRow(l, 20.f, 129.f), -1);   // left of the list
  CHECK_EQ(mousenav::HoverRow(l, 480.f, 129.f), -1);  // far right of it
  CHECK_EQ(mousenav::HoverRow(l, 290.f, 129.f), 1);   // on the row's bar, past its text
  CHECK_EQ(mousenav::HoverRow(Layout(), 170.f, 75.f), -1);
}

TEST(hover_of_a_horizontal_choice_uses_each_runs_box) {
  std::vector<Glyph> v;
  Text(v, 100, 220, 2, true);
  Text(v, 300, 220, 6, false);
  const Layout l = Build(v);
  CHECK_EQ(mousenav::HoverRow(l, 110.f, 230.f), 0);
  CHECK_EQ(mousenav::HoverRow(l, 330.f, 230.f), 1);
  CHECK_EQ(mousenav::HoverRow(l, 200.f, 230.f), -1);
  CHECK_EQ(mousenav::HoverRow(l, 110.f, 300.f), -1);
}

TEST(steps_go_towards_the_target_along_the_lists_axis) {
  const Layout v = Build(List(4, 1));
  CHECK_EQ(mousenav::StepBit(v, 1, 3), mousenav::kDown);
  CHECK_EQ(mousenav::StepBit(v, 3, 0), mousenav::kUp);
  CHECK_EQ(mousenav::StepBit(v, 2, 2), 0);
  CHECK_EQ(mousenav::StepBit(v, 2, 9), 0);
  CHECK(std::fabs(mousenav::AxisDistance(v, 1, 3) - 102.f) < 0.01f);
  std::vector<Glyph> g;
  Text(g, 100, 220, 2, true);
  Text(g, 300, 220, 6, false);
  const Layout h = Build(g);
  CHECK_EQ(mousenav::StepBit(h, 0, 1), mousenav::kRight);
  CHECK_EQ(mousenav::StepBit(h, 1, 0), mousenav::kLeft);
  CHECK(mousenav::AxisDistance(h, 0, 1) > 100.f);
}

TEST(window_to_gs_maps_a_16_9_picture_filling_the_window) {
  const float rect[4] = {0.f, 0.f, 1920.f, 1080.f};
  float gx = 0, gy = 0;
  CHECK(mousenav::WindowToGs(rect, 960.f, 540.f, gx, gy));
  CHECK(std::fabs(gx - 256.f) < 1e-3f && std::fabs(gy - 224.f) < 1e-3f);
  CHECK(mousenav::WindowToGs(rect, 0.f, 0.f, gx, gy));
  CHECK(gx == 0.f && gy == 0.f);
  CHECK(mousenav::WindowToGs(rect, 1920.f, 1080.f, gx, gy));
  CHECK(std::fabs(gx - 512.f) < 1e-3f && std::fabs(gy - 448.f) < 1e-3f);
}

TEST(window_to_gs_follows_bars_and_the_side_bar_shift) {
  // a 16:9 picture in a 1920x1200 window: bars above and below (y 60..1140), then the matched-bars shift moved it 12 px right
  const float rect[4] = {12.f, 60.f, 1920.f, 1080.f};
  float gx = 0, gy = 0;
  CHECK(!mousenav::WindowToGs(rect, 5.f, 600.f, gx, gy));    // left of the picture
  CHECK(!mousenav::WindowToGs(rect, 600.f, 30.f, gx, gy));   // in the bar above
  CHECK(!mousenav::WindowToGs(rect, 600.f, 1141.f, gx, gy)); // in the bar below
  CHECK(mousenav::WindowToGs(rect, 12.f + 960.f, 60.f + 540.f, gx, gy));
  CHECK(std::fabs(gx - 256.f) < 1e-3f && std::fabs(gy - 224.f) < 1e-3f);
  // the 4:3 pillarbox: 1440x1080 in 1920x1080
  const float box[4] = {240.f, 0.f, 1440.f, 1080.f};
  CHECK(!mousenav::WindowToGs(box, 239.f, 500.f, gx, gy));
  CHECK(mousenav::WindowToGs(box, 240.f, 500.f, gx, gy));
  CHECK(gx == 0.f);
  CHECK(!mousenav::WindowToGs(box, 0.f, 0.f, gx, gy));
  // no picture yet
  const float none[4] = {0.f, 0.f, 0.f, 0.f};
  CHECK(!mousenav::WindowToGs(none, 100.f, 100.f, gx, gy));
}

TEST(window_and_gs_mappings_are_inverse) {
  const float rect[4] = {137.f, 22.f, 1536.f, 864.f};
  for (float gx = 0.f; gx <= 512.f; gx += 64.f)
    for (float gy = 0.f; gy <= 448.f; gy += 56.f) {
      float wx = 0, wy = 0, bx = 0, by = 0;
      mousenav::GsToWindow(rect, gx, gy, wx, wy);
      CHECK(mousenav::WindowToGs(rect, wx, wy, bx, by));
      CHECK(std::fabs(bx - gx) < 1e-2f && std::fabs(by - gy) < 1e-2f);
    }
}

TEST(a_row_shifted_for_16_9_is_found_where_it_is_drawn) {
  // the layout is built from the glyphs where they are drawn (shift folded in at capture): the same list 64 columns further right
  const Layout a = Build(List(3, 1, 160.f)), b = Build(List(3, 1, 224.f));
  CHECK_EQ(mousenav::HoverRow(a, 170.f, 129.f), 1);
  CHECK_EQ(mousenav::HoverRow(a, 234.f + 0.f, 129.f), 1);
  CHECK_EQ(mousenav::HoverRow(b, 234.f, 129.f), 1);
  CHECK_EQ(mousenav::HoverRow(b, 100.f, 129.f), -1);
}

TEST(screens_with_cars_or_tracks_are_left_alone) {
  CHECK(mousenav::ScreenExcluded("Select Car"));
  CHECK(mousenav::ScreenExcluded("Select Track"));
  CHECK(mousenav::ScreenExcluded(""));
  CHECK(mousenav::ScreenExcluded(nullptr));
  CHECK(!mousenav::ScreenExcluded("Pause Menu"));
  CHECK(!mousenav::ScreenExcluded("Main Menu"));
}

MINITEST_MAIN()
