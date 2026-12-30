// Internal resolution limits (ADR 0020): the largest scale that fits Direct3D 11's texture size limit.
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

#include "minitest.h"
#include "gs_scale.h"
#include "screen_state.h"
#include <cstring>
#include <vector>

namespace {
constexpr int kH = 1024, kL = gpuscale::kLimit11;
}

// Report 108: fly-in pieces, box centres of report 95's per-refresh tables (16:9), in frame order.
TEST(a_fly_in_shift_glides_from_the_centre_to_the_corner) {
  const auto star = [](float c) { return gpuscale::FlyInShift(c, gpuscale::kStarsStartCol, gpuscale::kStarsEdgeCol, 64.f); };
  CHECK(star(235.f) == 0.f && star(246.f) == 0.f && star(257.5f) == 0.f);  // the flights' first pictures: the game's place
  CHECK(star(352.5f) == 64.f && star(393.5f) == 64.f && star(404.5f) == 64.f && star(416.f) == 64.f);  // at rest: the slot
  const float stars[] = {246.f, 273.f, 283.5f, 295.f, 305.f, 315.5f, 326.f, 336.5f, 347.f, 358.f, 369.5f, 379.f, 389.5f, 402.f, 416.f};
  float game = 0.f, shown = 0.f;
  for (const float c : stars) {
    const float x = c + star(c);
    if (game != 0.f) CHECK(x > shown && x - shown <= 2.f * (c - game));  // forwards only, no step
    game = c;
    shown = x;
  }
  const auto sign = [](float c) { return gpuscale::FlyInShift(c, gpuscale::kSignStartCol, gpuscale::kSignEdgeCol, -64.f); };
  // frames 11461, 11464 .. 11512
  const float path[] = {229.f, 225.f, 219.f, 212.5f, 206.5f, 200.5f, 194.5f, 188.f, 182.5f, 176.5f, 170.5f, 166.5f, 166.5f, 166.5f};
  CHECK(sign(path[0]) == 0.f);
  CHECK(sign(166.5f) == -64.f);
  game = shown = 0.f;
  for (const float c : path) {
    const float x = c + sign(c);
    if (game != 0.f) CHECK(x <= shown && shown - x <= 2.1f * (game - c) + 0.01f);
    game = c;
    shown = x;
  }
}

TEST(a_640_wide_target_fits_at_16x) {
  CHECK(gpuscale::Fits(10, kH, 16, kL));
  CHECK_EQ(gpuscale::Fit(16, 10, kH, kL), 16);
}

// Report 95: the stars panel on the BUSTED picture (rows 91..106, one X lit): one group at the right, as in the race.
TEST(arrest_stars_panel_stands_at_the_right) {
  const gpuscale::HudBox left = {327.f, 389.f, 91.f, 106.f}, right = {378.f, 436.f, 91.f, 106.f}, cross = {349.f, 356.f, 91.f, 105.f};
  CHECK(gpuscale::ArrestTextShift(left, 128, 16) == 64.f && gpuscale::ArrestTextShift(right, 128, 16) == 64.f);
  CHECK(gpuscale::ArrestTextShift(cross, 16, 16) == 64.f);
  for (float y = 75.f; y <= 91.f; y += 1.f) {  // changing row from the race's: never left behind
    const gpuscale::HudBox star = {386.f, 401.f, y, y + 15.f};
    CHECK(gpuscale::ArrestTextShift(star, 32, 16) == 64.f);
  }
  const gpuscale::HudBox sliding = {440.f, 502.f, 91.f, 106.f};
  CHECK(gpuscale::ArrestTextShift(sliding, 128, 16) == 64.f);
}
// Reports 111 / 95: the BUSTED picture, 16:9, the logged boxes.
TEST(arrest_texts_go_to_the_corners_and_busted_stays) {
  const auto text = [](float x0, float x1, float y0, float y1) { return gpuscale::ArrestTextShift({x0, x1, y0, y1}, 256, 256); };
  // the date, columns 87 .. 196, and a long month name, to column 320: one side, whole
  for (float x = 87.f; x + 10.f <= 320.f; x += 9.f) CHECK(text(x, x + 10.f, 334.f, 356.f) == -64.f);
  // the time, columns 368 .. 422
  for (float x = 368.f; x + 6.f <= 422.f; x += 6.f) CHECK(text(x, x + 6.f, 334.f, 356.f) == 64.f);
  // "R", "E", "C" and the dot: always the same shift (the dot is there half of the time)
  CHECK(text(373.f, 382.f, 104.f, 126.f) == 64.f && text(382.f, 389.f, 104.f, 126.f) == 64.f && text(389.f, 398.f, 104.f, 126.f) == 64.f);
  const gpuscale::HudBox dot = {404.f, 413.f, 108.f, 123.f};
  CHECK(gpuscale::ArrestTextShift(dot, 16, 16) == 64.f);
  const gpuscale::HudBox letter = {165.f, 200.f, 162.f, 242.f}, last = {330.f, 362.f, 162.f, 242.f};
  CHECK(gpuscale::ArrestTextShift(letter, 512, 512) == 0.f && gpuscale::ArrestTextShift(last, 512, 512) == 0.f);  // BUSTED!
  CHECK(text(360.f, 370.f, 224.f, 246.f) == 0.f);  // other rows
  CHECK(text(360.f, 370.f, 340.f, 362.f) == 0.f);  // near the date's row but not on it (a table)
  CHECK(text(250.f, 260.f, 104.f, 126.f) == 0.f);  // a centred piece on the top row
  CHECK(text(64.f, 448.f, 334.f, 356.f) == 0.f);   // a full-width piece is no glyph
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

TEST(axis_limit_whole_pixel_edges_sit_half_a_pixel_in) {
  float lo = 0, hi = 0;
  gpuscale::AxisLimit(101.f, 107.f, 69.5f, 10.f / 6.f, 0.f, lo, hi);
  CHECK(std::fabs(lo - (69.5f + 0.5f * 10.f / 6.f)) < 1e-4f);
  CHECK(std::fabs(hi - (79.5f - 0.5f * 10.f / 6.f)) < 1e-4f);
}

TEST(axis_limit_fractional_edge_follows_the_last_pixel_centre) {
  float lo = 0, hi = 0;
  gpuscale::AxisLimit(10.f, 20.3f, 0.f, 1.f, 0.f, lo, hi);  // centres 10.5 .. 19.5; 20.5 is outside
  CHECK(std::fabs(lo - 0.5f) < 1e-4f);
  CHECK(std::fabs(hi - 9.5f) < 1e-4f);
  gpuscale::AxisLimit(10.f, 20.9f, 0.f, 1.f, 0.f, lo, hi);  // 20.5 is inside
  CHECK(std::fabs(hi - 10.5f) < 1e-4f);
}

TEST(axis_limit_mirrored_quad_and_render_target_inset) {
  float lo = 0, hi = 0;
  gpuscale::AxisLimit(0.f, 8.f, 8.f, -1.f, 0.f, lo, hi);  // u runs 8 -> 0
  CHECK(std::fabs(lo - 0.5f) < 1e-4f);
  CHECK(std::fabs(hi - 7.5f) < 1e-4f);
  gpuscale::AxisLimit(0.f, 8.f, 0.f, 1.f, 0.5f, lo, hi);  // a render target: a whole pixel in
  CHECK(std::fabs(lo - 1.f) < 1e-4f);
  CHECK(std::fabs(hi - 7.f) < 1e-4f);
  gpuscale::AxisLimit(0.f, 1.f, 0.f, 4.f, 0.5f, lo, hi);  // narrower than the inset: the middle
  CHECK(std::fabs(lo - 2.f) < 1e-4f && std::fabs(hi - 2.f) < 1e-4f);
}

TEST(extra_texels_only_into_empty_texels) {
  CHECK(gpuscale::ExtraTexels(true, true, true) == 2);
  CHECK(gpuscale::ExtraTexels(true, true, false) == 1);
  CHECK(gpuscale::ExtraTexels(true, false, true) == 0);  // a visible texel next to the rectangle: never
  CHECK(gpuscale::ExtraTexels(false, true, true) == 0);  // the edge texel is already empty: nothing is cut
}

TEST(stray_texels_are_disconnected_slivers_only) {
  CHECK(gpuscale::StrayTexels(true, true, true) == 1);
  CHECK(gpuscale::StrayTexels(true, false, true) == 0);  // joined to the glyph body: kept
  CHECK(gpuscale::StrayTexels(false, true, true) == 0);
  CHECK(gpuscale::StrayTexels(true, true, false) == 0);  // too narrow to drop anything
  float a0 = 0.f, a1 = 10.f, ua = 5.5f, ub = 15.5f;
  gpuscale::ExtendAxis(a0, a1, ua, ub, -1, 0);  // dropping one texel at the low end: 1 pixel at this scale
  CHECK(std::fabs(a0 - 1.f) < 1e-4f && std::fabs(ua - 6.5f) < 1e-4f && std::fabs(ub - 15.5f) < 1e-4f);
}

TEST(texel_span_of_a_coordinate_range) {
  CHECK(gpuscale::FirstTexel(216.5f) == 216 && gpuscale::LastTexel(254.5f) == 254);
  CHECK(gpuscale::FirstTexel(0.f) == 0 && gpuscale::LastTexel(128.f) == 127);
}

TEST(extend_axis_grows_by_texels_at_the_texture_scale) {
  float a0 = 176.f, a1 = 199.f, ua = 216.5f, ub = 254.5f;  // 38 texels over 23 pixels
  gpuscale::ExtendAxis(a0, a1, ua, ub, 0, 1);
  CHECK(std::fabs(ub - 255.5f) < 1e-4f && std::fabs(ua - 216.5f) < 1e-4f && std::fabs(a0 - 176.f) < 1e-4f);
  CHECK(std::fabs(a1 - (199.f + 23.f / 38.f)) < 1e-4f);
  a0 = 10.f; a1 = 20.f; ua = 8.f; ub = 0.f;  // mirrored: u runs down, so the higher end is at a0
  gpuscale::ExtendAxis(a0, a1, ua, ub, 1, 2);
  CHECK(std::fabs(ua - 10.f) < 1e-4f && std::fabs(ub + 1.f) < 1e-4f);
  CHECK(std::fabs(a0 - (10.f - 2.f / 0.8f)) < 1e-4f && std::fabs(a1 - (20.f + 1.f / 0.8f)) < 1e-4f);
}

TEST(hud_edge_shift_moves_left_and_right_quads_and_keeps_the_middle) {
  CHECK(gpuscale::HudEdgeShift(64.f, 170.f, 512.f) == -64.f);   // standings block
  CHECK(gpuscale::HudEdgeShift(340.f, 437.f, 512.f) == 64.f);   // lap panel
  CHECK(gpuscale::HudEdgeShift(187.f, 325.f, 512.f) == 0.f);    // mirror
  CHECK(gpuscale::HudEdgeShift(203.f, 304.f, 512.f) == 0.f);    // rev bar
  CHECK(gpuscale::HudEdgeShift(100.f, 400.f, 512.f) == 0.f);    // spans the dead zone
  CHECK(gpuscale::HudEdgeShift(0.f, 512.f, 512.f) == 0.f);      // full screen: not HUD
  CHECK(gpuscale::HudEdgeShift(300.f, 470.f, 512.f) == 0.f);    // beyond the squeezed band
  CHECK(gpuscale::HudEdgeShift(437.f, 340.f, 512.f) == 64.f);   // either vertex order
  CHECK(gpuscale::HudEdgeShift(32.f, 85.f, 256.f) == -32.f);    // scales with the frame width
}

TEST(centred_message_glyphs_form_a_kept_run) {
  using gpuscale::HudBox;
  HudBox boxes[40];
  int n = 0;
  for (int i = 0; i < 18; ++i) boxes[n++] = {110.f + i * 15.f, 122.f + i * 15.f, 150.f, 175.f};  // 110..377: outer glyphs would shift
  HudBox runs[4];
  CHECK(gpuscale::KeepRuns(boxes, n, runs, 4, 512.f) == 1);
  CHECK(gpuscale::InKeptRun(boxes[0], runs, 1) && gpuscale::InKeptRun(boxes[17], runs, 1));
  CHECK(!gpuscale::InKeptRun(HudBox{70.f, 90.f, 20.f, 40.f}, runs, 1));  // another row's glyph
  // exit animation: a glyph grown 1.3x (15x25 -> 19.5x32.5) and drifted 10 px right/down past the run's end is still in it
  CHECK(gpuscale::InKeptRun(HudBox{370.f, 389.5f, 160.f, 192.5f}, runs, 1));
  CHECK(!gpuscale::InKeptRun(HudBox{420.f, 440.f, 150.f, 175.f}, runs, 1));    // 43 columns past the run's end
  CHECK(!gpuscale::InKeptRun(HudBox{200.f, 320.f, 150.f, 175.f}, runs, 1));    // too wide for a glyph
}

TEST(edge_text_is_not_a_kept_run) {
  using gpuscale::HudBox;
  HudBox boxes[20];
  int n = 0;
  for (int i = 0; i < 6; ++i) boxes[n++] = {70.f + i * 11.f, 80.f + i * 11.f, 150.f, 170.f};   // left standings text
  for (int i = 0; i < 6; ++i) boxes[n++] = {345.f + i * 11.f, 355.f + i * 11.f, 30.f, 50.f};   // right lap text
  HudBox runs[4];
  CHECK(gpuscale::KeepRuns(boxes, n, runs, 4, 512.f) == 0);
}

TEST(bars_and_the_mirror_never_join_a_string) {
  using gpuscale::HudBox;
  HudBox boxes[8] = {{185.f, 325.f, 27.f, 70.f}, {331.f, 436.f, 25.f, 40.f}, {340.f, 350.f, 28.f, 38.f}, {352.f, 362.f, 28.f, 38.f}};
  HudBox runs[4];
  CHECK(gpuscale::KeepRuns(boxes, 4, runs, 4, 512.f) == 0);
}

TEST(side_string_reaching_the_dead_zone_moves_whole) {
  using gpuscale::HudBox;
  HudBox L[16], R[16], S[6], C[18], out[4], out2[4];
  for (int i = 0; i < 16; ++i) L[i] = {84.f + i * 7.5f, 90.f + i * 7.5f, 352.f, 366.f};   // 84..202.5: glyph 0 shifts -64, glyph 15 stays
  CHECK(gpuscale::MoveRuns(L, 16, out, 4, 512.f, -64.f) == 1);
  CHECK(out[0].x0 == 84.f && out[0].x1 == 202.5f && out[0].y0 == 352.f && out[0].y1 == 366.f);
  CHECK(gpuscale::MoveRuns(L, 16, out2, 4, 512.f, 64.f) == 0);
  CHECK(gpuscale::KeepRuns(L, 16, out2, 4, 512.f) == 0);
  CHECK(gpuscale::InMovedRun(L[15], out, 1));
  CHECK(!gpuscale::InMovedRun(HudBox{84.f, 90.f, 372.f, 386.f}, out, 1));    // the next row
  CHECK(!gpuscale::InMovedRun(HudBox{100.f, 200.f, 352.f, 366.f}, out, 1));  // not glyph-sized
  for (int i = 0; i < 16; ++i) R[i] = {310.f + i * 7.5f, 316.f + i * 7.5f, 352.f, 366.f};  // 310..428.5: the right side's mirror case
  CHECK(gpuscale::MoveRuns(R, 16, out, 4, 512.f, 64.f) == 1);
  CHECK(gpuscale::MoveRuns(R, 16, out, 4, 512.f, -64.f) == 0);
  for (int i = 0; i < 6; ++i) S[i] = {70.f + i * 11.f, 80.f + i * 11.f, 150.f, 170.f};     // all glyphs move alike: nothing to do
  CHECK(gpuscale::MoveRuns(S, 6, out, 4, 512.f, -64.f) == 0);
  for (int i = 0; i < 18; ++i) C[i] = {110.f + i * 15.f, 122.f + i * 15.f, 150.f, 175.f};  // a centred message: a kept run, never moved
  CHECK(gpuscale::MoveRuns(C, 18, out, 4, 512.f, -64.f) == 0);
  CHECK(gpuscale::MoveRuns(C, 18, out, 4, 512.f, 64.f) == 0);
}

// A number that grows about a fixed centre ("150"): three glyphs side by side, `w` columns wide and w / 0.6 rows high each.
static void GrowingNumber(gpuscale::HudBox g[3], float centre, float w) {
  for (int i = 0; i < 3; ++i) g[i] = {centre + (i - 1.5f) * w, centre + (i - 0.5f) * w, 200.f - w / 1.2f, 200.f + w / 1.2f};
}

// Why a growing number came apart: the per-glyph rule answers differently for its digits, each at a size of its own.
TEST(the_per_glyph_rule_splits_a_growing_number) {
  gpuscale::HudBox g[3];
  const auto is = [&](float centre, float w, float a, float b, float c) {
    GrowingNumber(g, centre, w);
    return gpuscale::HudEdgeShift(g[0].x0, g[0].x1, 512.f) == a && gpuscale::HudEdgeShift(g[1].x0, g[1].x1, 512.f) == b &&
           gpuscale::HudEdgeShift(g[2].x0, g[2].x1, 512.f) == c;
  };
  CHECK(is(256.f, 73.f, 0.f, 0.f, 0.f) && is(256.f, 77.f, -64.f, 0.f, 64.f) && is(256.f, 130.f, 0.f, 0.f, 0.f));  // centred
  CHECK(is(300.f, 29.f, 0.f, 0.f, 0.f) && is(300.f, 31.f, 0.f, 0.f, 64.f) && is(300.f, 102.f, 0.f, 0.f, 0.f));     // right of it
  CHECK(is(300.f, 121.f, -64.f, 0.f, 0.f));
  // and the runs do not help: at 31 columns the glyphs are 52 rows high, past GlyphSized's 40
  gpuscale::HudBox out[4];
  GrowingNumber(g, 300.f, 31.f);
  CHECK(gpuscale::KeepRuns(g, 3, out, 4, 512.f) == 0);
}

// Plays a growth frame by frame as HudEdges does (this frame's glyphs ask what the last frame remembered). True when, after the
// first frame, every digit always got the shift `want`.
static bool GrowsWhole(float centre, float from, float to, float perFrame, float want) {
  gpuscale::StringRunSet s;
  std::uint64_t frame = 1;
  for (float w = from; w <= to; w *= perFrame, ++frame) {
    gpuscale::HudBox g[3];
    GrowingNumber(g, centre, w);
    for (const gpuscale::HudBox& b : g) {
      const gpuscale::StringRun* r = gpuscale::FindString(b, s);
      if (frame > 1 && (!r || r->shift != want)) return false;
    }
    gpuscale::StringRunsUpdate(s, g, 3, frame, 512.f);
  }
  return frame > 20;
}

TEST(a_growing_number_keeps_one_shift) {  // "150", "200": three digits, 12 to 180 columns wide each
  for (float perFrame : {1.02f, 1.05f, 1.1f}) {
    CHECK(GrowsWhole(256.f, 12.f, 180.f, perFrame, 0.f));    // centred
    CHECK(GrowsWhole(300.f, 12.f, 180.f, perFrame, 0.f));    // off centre: its last digit went first, at 30 columns
    CHECK(GrowsWhole(212.f, 12.f, 180.f, perFrame, 0.f));    // the mirror case
    CHECK(GrowsWhole(345.f, 12.f, 180.f, perFrame, 64.f));   // a string that belongs to the right side stays there
    CHECK(GrowsWhole(150.f, 12.f, 180.f, perFrame, -64.f));
  }
}

// Report 108, probe frames 11070..11849 (16:9): the stars panel is one group at the right; no icon is a glyph.
TEST(stars_panel_pieces_are_one_group_and_icons_are_no_glyphs) {
  struct Q { float x0, x1, y0, y1; std::uint32_t w, h; };
  const Q panel[] = {{327.f, 389.f, 75.f, 90.f, 128, 16}, {378.f, 436.f, 75.f, 90.f, 128, 16},  // the two strips
                     {349.f, 356.f, 75.f, 89.f, 16, 16},                                       // X mark
                     {219.f, 276.f, 75.f, 134.f, 32, 16}, {301.f, 338.f, 75.f, 113.f, 32, 16},  // stars flying in
                     {386.f, 401.f, 75.f, 90.f, 32, 16}, {397.f, 412.f, 75.f, 90.f, 32, 16}, {409.f, 423.f, 75.f, 90.f, 32, 16}};
  for (const Q& q : panel) {
    const gpuscale::HudBox b = {q.x0, q.x1, q.y0, q.y1};
    CHECK(gpuscale::AwardRowPiece(b, q.w, q.h));
    CHECK(!gpuscale::GlyphAtlasSize(q.w, q.h));
  }
  const Q other[] = {{295.f, 304.f, 84.f, 94.f, 16, 16},    // a cell under the mirror
                     {330.f, 436.f, 57.f, 73.f, 16, 16},    // the row above
                     {320.f, 337.f, 398.f, 424.f, 16, 16},  // the marker below the car
                     {111.f, 126.f, 225.f, 237.f, 32, 32},  // map arrow
                     {188.f, 221.f, 37.f, 70.f, 128, 128}};  // wrong-way sign
  for (const Q& q : other) {
    const gpuscale::HudBox b = {q.x0, q.x1, q.y0, q.y1};
    CHECK(!gpuscale::AwardRowPiece(b, q.w, q.h));
    CHECK(!gpuscale::GlyphAtlasSize(q.w, q.h));
  }
  CHECK(gpuscale::GlyphAtlasSize(128, 256));  // A483995F, the race HUD text
  CHECK(gpuscale::GlyphAtlasSize(256, 256));
  CHECK(gpuscale::GlyphAtlasSize(512, 512));  // the speed number and titles
}

TEST(strings_decide_like_the_glyphs_where_the_glyphs_agree) {
  using gpuscale::HudBox;
  gpuscale::StringRunSet s;
  HudBox b[24];
  int n = 0;
  for (int i = 0; i < 6; ++i) b[n++] = {70.f + i * 11.f, 80.f + i * 11.f, 150.f, 170.f};   // left standings row
  for (int i = 0; i < 6; ++i) b[n++] = {345.f + i * 11.f, 355.f + i * 11.f, 30.f, 50.f};   // right lap text
  for (int i = 0; i < 4; ++i) b[n++] = {301.f + i * 11.f, 311.f + i * 11.f, 176.f, 192.f};  // "+750" close under a title
  for (int i = 0; i < 8; ++i) b[n++] = {176.f + i * 19.f, 194.f + i * 19.f, 150.f, 174.f};  // the title
  gpuscale::StringRunsUpdate(s, b, n, 1, 512.f);
  CHECK_EQ(s.n, 4);
  const auto shift = [&](const HudBox& g) { const auto* r = gpuscale::FindString(g, s); return r ? r->shift : 999.f; };
  for (int i = 0; i < 6; ++i) CHECK(shift(b[i]) == -64.f && shift(b[6 + i]) == 64.f);
  for (int i = 12; i < n; ++i) CHECK(shift(b[i]) == 0.f);
  CHECK(shift(HudBox{187.f, 325.f, 27.f, 70.f}) == 999.f);  // the mirror's frame is no glyph
  gpuscale::StringRunsUpdate(s, nullptr, 0, 9, 512.f);
  CHECK_EQ(s.n, 4);                                          // (some elements are drawn every other frame)
  gpuscale::StringRunsUpdate(s, nullptr, 0, 10, 512.f);
  CHECK_EQ(s.n, 0);
}

TEST(a_new_small_string_does_not_inherit_a_grown_ones_shift) {
  gpuscale::StringRunSet s;
  gpuscale::HudBox g[3];
  std::uint64_t frame = 1;
  for (float w = 12.f; w < 100.f; w *= 1.05f) GrowingNumber(g, 345.f, w), gpuscale::StringRunsUpdate(s, g, 3, frame++, 512.f);
  GrowingNumber(g, 310.f, 12.f);  // "200" right after, in the middle
  gpuscale::StringRunsUpdate(s, g, 3, frame, 512.f);
  const gpuscale::StringRun* r = gpuscale::FindString(g[1], s);
  CHECK(r && r->shift == 0.f);
}

// The shift a piece gets from the remembered strings (999: none).
static float StringShiftOf(const gpuscale::HudBox& b, const gpuscale::StringRunSet& s) {
  const gpuscale::StringRun* r = gpuscale::FindString(b, s);
  return r ? r->shift : 999.f;
}

TEST(a_growing_message_leaves_the_text_it_touches_alone) {
  using gpuscale::HudBox;
  {  // a number growing over a standings row (small text on the left)
    gpuscale::StringRunSet s;
    HudBox b[7];
    for (int i = 0; i < 4; ++i) b[3 + i] = {76.f + i * 13.f, 84.f + i * 13.f, 160.f, 175.f};
    float w = 12.f;
    bool whole = true;
    for (std::uint64_t frame = 1; frame <= 80; ++frame) {  // (about 48 frames of growth, then 30 at the end size)
      GrowingNumber(b, 256.f, w);
      for (int i = 0; i < 7 && frame > 1; ++i) whole = whole && StringShiftOf(b[i], s) == (i < 3 ? 0.f : -64.f);
      gpuscale::StringRunsUpdate(s, b, 7, frame, 512.f);
      w = std::fmin(w * 1.05f, 120.f);
    }
    CHECK(whole);
  }
  {  // a title growing into text of nearly its own size on the right
    gpuscale::StringRunSet s;
    HudBox b[14];
    for (int i = 0; i < 6; ++i) b[8 + i] = {345.f + i * 11.f, 355.f + i * 11.f, 151.f, 173.f};
    float k = 1.f;
    bool whole = true;
    for (std::uint64_t frame = 1; frame <= 60; ++frame) {
      for (int i = 0; i < 8; ++i) b[i] = {256.f + (i * 19.f - 76.f) * k, 256.f + (i * 19.f - 58.f) * k, 162.f - 12.f * k, 162.f + 12.f * k};
      for (int i = 0; i < 14 && frame > 1; ++i) whole = whole && StringShiftOf(b[i], s) == (i < 8 ? 0.f : 64.f);
      gpuscale::StringRunsUpdate(s, b, 14, frame, 512.f);
      if (frame >= 10) k = std::fmin(k * 1.01f, 1.2f);
    }
    CHECK(whole);
  }
}

TEST(a_new_message_does_not_take_an_older_string_of_its_size) {
  for (float at : {158.f, 176.f}) {  // the next picture reaches the row: all its glyphs recognised / its first one not (a bridge)
    gpuscale::StringRunSet s;
    gpuscale::HudBox b[14];
    for (int i = 0; i < 6; ++i) b[i] = {70.f + i * 11.f, 80.f + i * 11.f, 150.f, 170.f};  // a standings row, on the left
    std::uint64_t frame = 1;
    for (; frame <= 10; ++frame) gpuscale::StringRunsUpdate(s, b, 6, frame, 512.f);
    for (int i = 0; i < 8; ++i) b[6 + i] = {at + i * 19.f, at + i * 19.f + 18.f, 150.f, 170.f};
    gpuscale::StringRunsUpdate(s, b, 14, frame++, 512.f);
    for (int i = 0; i < 8; ++i) b[6 + i] = {142.f + i * 19.f, 160.f + i * 19.f, 150.f, 170.f};
    gpuscale::StringRunsUpdate(s, b, 14, frame, 512.f);
    for (int i = 0; i < 6; ++i) CHECK(StringShiftOf(b[i], s) == -64.f);
    for (int i = 7; i < 14; ++i) CHECK(StringShiftOf(b[i], s) == 0.f);
  }
}

TEST(a_lone_glyph_at_a_strings_end_does_not_replace_its_box) {
  gpuscale::StringRunSet s;
  gpuscale::HudBox b[6];
  for (int i = 0; i < 6; ++i) b[i] = {70.f + i * 11.f, 80.f + i * 11.f, 150.f, 170.f};
  gpuscale::StringRunsUpdate(s, b, 6, 1, 512.f);
  const gpuscale::HudBox lone = {128.f, 156.f, 150.f, 170.f};  // half of it past the row's end
  gpuscale::StringRunsUpdate(s, &lone, 1, 2, 512.f);
  CHECK(s.n == 1 && s.run[0].box.x0 == 70.f && s.run[0].box.x1 == 156.f);
}

TEST(a_mark_in_growing_text_keeps_the_strings_shift) {  // "1.5" and "-5": digits 12 x 20, gaps 5, marks 3 high
  for (bool dash : {false, true})
    for (float centre : {256.f, 300.f, 320.f}) {
      gpuscale::StringRunSet s;
      std::uint64_t frame = 1;
      bool whole = true;
      for (float k = 1.f; k <= 5.f; k *= 1.05f, ++frame) {
        const auto at = [&](float x0, float x1, float y0, float y1) {
          return gpuscale::HudBox{centre + x0 * k, centre + x1 * k, 200.f + y0 * k, 200.f + y1 * k};
        };
        gpuscale::HudBox g[3];
        int n = 0;
        if (dash) {
          g[n++] = at(-12.5f, -4.5f, -1.5f, 1.5f);
          g[n++] = at(0.5f, 12.5f, -10.f, 10.f);
        } else {
          g[n++] = at(-18.5f, -6.5f, -10.f, 10.f);
          g[n++] = at(-1.5f, 1.5f, 7.f, 10.f);
          g[n++] = at(6.5f, 18.5f, -10.f, 10.f);
        }
        for (int i = 0; i < n && frame > 1; ++i) whole = whole && StringShiftOf(g[i], s) == 0.f;
        gpuscale::StringRunsUpdate(s, g, n, frame, 512.f);
      }
      CHECK(whole && frame > 20);
    }
}

// Growth at 5 % a picture; every third picture is cut by a refresh: "1" and "5" (with it), then "0" and its shadow.
static bool GrowsWholeInHalves(float centre, float want, bool firstCut) {
  gpuscale::StringRunSet s;
  std::uint64_t frame = 0;
  bool whole = true;
  int picture = firstCut ? 2 : 0;
  for (float w = 12.f; w <= 180.f; w *= 1.05f, ++picture) {
    gpuscale::HudBox g[4];
    GrowingNumber(g, centre, w);
    g[3] = {g[2].x0 + 2.f, g[2].x1 + 2.f, g[2].y0 + 2.f, g[2].y1 + 2.f};
    const bool cut = picture % 3 == 2;
    for (int part = 0; part < (cut ? 2 : 1); ++part) {
      const int from = part == 0 ? 0 : 2, to = cut && part == 0 ? 2 : 4;
      for (int i = from; i < to && frame > 3; ++i) whole = whole && StringShiftOf(g[i], s) == want;
      gpuscale::StringRunsUpdate(s, g + from, to - from, ++frame, 512.f);
    }
  }
  return whole && frame > 60;
}

TEST(half_a_picture_does_not_break_a_string) {
  for (bool firstCut : {false, true}) {
    CHECK(GrowsWholeInHalves(256.f, 0.f, firstCut));
    CHECK(GrowsWholeInHalves(300.f, 0.f, firstCut));
    CHECK(GrowsWholeInHalves(320.f, 0.f, firstCut));  // (its last digit alone belongs to the right side from the start)
    CHECK(GrowsWholeInHalves(345.f, 64.f, firstCut));
  }
}

TEST(a_string_that_really_got_shorter_is_measured_again) {
  gpuscale::StringRunSet s;
  gpuscale::HudBox b[12];
  for (int i = 0; i < 12; ++i) b[i] = {100.f + i * 16.f, 114.f + i * 16.f, 150.f, 174.f};  // 100..290: in the middle
  std::uint64_t frame = 1;
  for (; frame <= 5; ++frame) gpuscale::StringRunsUpdate(s, b, 12, frame, 512.f);
  CHECK(StringShiftOf(b[0], s) == 0.f);
  for (; frame <= 20; ++frame) gpuscale::StringRunsUpdate(s, b, 3, frame, 512.f);  // 100..146: on the left
  CHECK(StringShiftOf(b[0], s) == -64.f);
}

TEST(a_pause_does_not_forget_a_grown_string) {
  gpuscale::StringRunSet s;
  gpuscale::HudBox g[3];
  std::uint64_t frame = 1;
  for (float w = 12.f; w < 100.f; w *= 1.05f) GrowingNumber(g, 345.f, w), gpuscale::StringRunsUpdate(s, g, 3, frame++, 512.f);
  for (int i = 0; i < 100; ++i) gpuscale::StringRunsHold(s, frame++);
  for (int i = 0; i < 3; ++i) CHECK(StringShiftOf(g[i], s) == 64.f);
  gpuscale::StringRunsUpdate(s, g, 3, frame, 512.f);
  CHECK(s.n == 1 && s.run[0].shift == 64.f);
}

TEST(two_triangles_of_one_quad_are_one_glyph) {
  gpuscale::StringPieces p;
  const gpuscale::HudBox icon = {200.f, 220.f, 100.f, 120.f}, next = {221.f, 241.f, 100.f, 120.f};
  p.Add(icon);
  p.Add(icon);
  CHECK_EQ(p.n, 1);
  gpuscale::StringRunSet s;
  gpuscale::StringRunsUpdate(s, p.box, p.n, 1, 512.f);
  CHECK_EQ(s.n, 0);  // (a lone piece is no string)
  p.Add(next);
  p.Add(next);
  p.Add({187.f, 325.f, 27.f, 70.f});  // the mirror's frame: no glyph
  CHECK_EQ(p.n, 2);
}

TEST(band_panel_is_the_menu_signal) {
  CHECK(gpuscale::IsBandPanel(64.f, 448.f, 84.f, 367.f, 512.f));    // Starting Grid / pause panel
  CHECK(!gpuscale::IsBandPanel(64.f, 467.f, 0.f, 84.f, 512.f));     // letterbox bar: too short
  CHECK(!gpuscale::IsBandPanel(0.f, 512.f, 0.f, 448.f, 512.f));     // whole frame (a fade)
  CHECK(!gpuscale::IsBandPanel(64.f, 170.f, 150.f, 300.f, 512.f));  // a HUD block
}

TEST(extend_moves_only_the_band_edges) {
  CHECK(gpuscale::ExtendLeft(64.f, 512.f) == 0.f && gpuscale::ExtendLeft(256.f, 512.f) == 256.f);
  CHECK(gpuscale::ExtendRight(467.f, 512.f) == 512.f && gpuscale::ExtendRight(256.f, 512.f) == 256.f);
}

TEST(ui_anchor_modes) {
  using gpuscale::UiMode;
  const auto m = [](float x0, float x1, float y0, float y1) { return gpuscale::UiAnchorMode(x0, x1, y0, y1, 512.f, 448.f); };
  CHECK(m(165.f, 448.f, 110.f, 118.f) == UiMode::ExtendRight);   // pause header rule / row stripe: touches the band's right edge
  CHECK(m(64.f, 180.f, 90.f, 300.f) == UiMode::ExtendLeft);      // a left panel
  CHECK(m(64.f, 448.f, 84.f, 364.f) == UiMode::Stretch);         // full panel
  CHECK(m(64.f, 448.f, 0.f, 448.f) == UiMode::None);             // a picture as tall as the screen: the side bars' business
  CHECK(m(180.f, 330.f, 60.f, 90.f) == UiMode::None);            // centred title
  CHECK(m(80.f, 120.f, 200.f, 215.f) == UiMode::None);           // a list entry: not a corner
  CHECK(m(0.f, 100.f, 10.f, 20.f) == UiMode::None);              // outside the band
}

TEST(corner_groups_move_whole) {
  using gpuscale::HudBox;
  using gpuscale::UiMode;
  CHECK(gpuscale::UiCornerMode(64.f, 170.f, 25.f, 45.f, 512.f, 448.f) == UiMode::ShiftLeft);    // logo, top left
  CHECK(gpuscale::UiCornerMode(380.f, 448.f, 380.f, 420.f, 512.f, 448.f) == UiMode::ShiftRight);  // bottom right
  CHECK(gpuscale::UiCornerMode(190.f, 380.f, 20.f, 50.f, 512.f, 448.f) == UiMode::None);        // a title
  CHECK(gpuscale::UiCornerMode(80.f, 120.f, 200.f, 215.f, 512.f, 448.f) == UiMode::None);       // a list entry
  // the now-playing banner with a long song title over Help (owner 2026-11-30: 79..221, centre 150): still the left corner
  CHECK(gpuscale::UiCornerMode(79.f, 221.f, 347.f, 431.f, 512.f, 448.f) == UiMode::ShiftLeft);
  CHECK(gpuscale::UiCornerMode(100.f, 221.f, 347.f, 431.f, 512.f, 448.f) == UiMode::None);       // (not resting on the edge)
  CHECK(gpuscale::UiCornerMode(79.f, 300.f, 347.f, 431.f, 512.f, 448.f) == UiMode::None);        // (reaching the middle)
  CHECK(gpuscale::UiCornerMode(291.f, 433.f, 347.f, 431.f, 512.f, 448.f) == UiMode::ShiftRight); // (mirror)
  // a credits line: glyphs on both sides of column 144 form one group, so all of them go left
  HudBox boxes[12];
  int n = 0;
  for (int i = 0; i < 12; ++i) boxes[n++] = {70.f + i * 10.f, 78.f + i * 10.f, 400.f, 412.f};
  HudBox out[4];
  int dir[4];
  CHECK(gpuscale::UiCornerGroups(boxes, n, out, dir, 4, 512.f, 448.f) == 1 && dir[0] == -1);
  CHECK(out[0].x0 <= 70.f && out[0].x1 >= 188.f);
}

TEST(corner_picture_rests_on_the_band_edge) {
  using gpuscale::UiMode;
  const auto m = [](float x0, float x1, float y0, float y1) { return gpuscale::UiCornerPicture(x0, x1, y0, y1, 512.f, 448.f); };
  CHECK(m(268.f, 445.f, 361.f, 435.f) == UiMode::ShiftRight);  // main menu NFS logo, bottom right
  CHECK(m(66.f, 230.f, 10.f, 60.f) == UiMode::ShiftLeft);      // the same at the top left
  CHECK(m(268.f, 400.f, 361.f, 435.f) == UiMode::None);        // not against the edge
  CHECK(m(300.f, 445.f, 361.f, 435.f) == UiMode::None);        // narrow enough for the corner groups: theirs
  CHECK(m(240.f, 445.f, 361.f, 435.f) == UiMode::None);        // too wide
  CHECK(m(268.f, 445.f, 200.f, 260.f) == UiMode::None);        // middle of the screen
  CHECK(m(268.f, 445.f, 300.f, 435.f) == UiMode::None);        // too tall
}

TEST(panel_lift_clears_covered_prompt) {
  using gpuscale::HudBox;
  const HudBox panel = {79.f, 189.f, 344.f, 428.f};  // now-playing banner
  const HudBox earlier[] = {{78.f, 94.f, 398.f, 424.f}, {96.f, 120.f, 402.f, 424.f}, {79.f, 189.f, 344.f, 428.f}};  // Help icon, text, own half
  CHECK(gpuscale::UiPanelLift(panel, earlier, 3, 448.f) == 34.f);  // bottom 428 -> 394, Help at 398
  CHECK(gpuscale::UiPanelLift(panel, earlier + 2, 1, 448.f) == 0.f);  // nothing covered
  const HudBox above[] = {{90.f, 120.f, 350.f, 370.f}};  // covered in its upper half: not a prompt below it
  CHECK(gpuscale::UiPanelLift(panel, above, 1, 448.f) == 0.f);
  const HudBox off[] = {{200.f, 240.f, 400.f, 420.f}};  // beside the panel
  CHECK(gpuscale::UiPanelLift(panel, off, 1, 448.f) == 0.f);
  CHECK(gpuscale::UiPanelLift(HudBox{79.f, 189.f, 100.f, 184.f}, earlier, 2, 448.f) == 0.f);  // not a bottom corner panel
}

TEST(group_union_keeps_the_largest_extent) {
  using gpuscale::HudBox;
  const HudBox full = {64.f, 170.f, 25.f, 45.f}, half = {64.f, 120.f, 25.f, 45.f};  // a logo drawn with all pieces, then with half of them
  const HudBox u = gpuscale::RunUnion(full, half);
  CHECK(u.x0 == 64.f && u.x1 == 170.f && u.y0 == 25.f && u.y1 == 45.f);
  const HudBox w = gpuscale::RunUnion(half, HudBox{100.f, 200.f, 20.f, 40.f});
  CHECK(w.x0 == 64.f && w.x1 == 200.f && w.y0 == 20.f && w.y1 == 45.f);
  CHECK(gpuscale::RunsJoin(u, half));  // the shrunk frame still matches the remembered group
}

TEST(kept_runs_persist_and_widen) {
  using gpuscale::HudBox;
  gpuscale::KeptRunSet s;
  const HudBox a = {200.f, 260.f, 150.f, 170.f}, wider = {200.f, 290.f, 150.f, 170.f};
  gpuscale::KeptRunsUpdate(s, &a, 1, 100);
  CHECK(s.n == 1);
  gpuscale::KeptRunsUpdate(s, nullptr, 0, 105);  // a frame without the string: still remembered
  CHECK(s.n == 1 && gpuscale::InKeptRun(HudBox{210.f, 220.f, 152.f, 168.f}, s.box, s.n));
  gpuscale::KeptRunsUpdate(s, &wider, 1, 110);   // the string grew: one run, the union
  CHECK(s.n == 1 && s.box[0].x1 == 290.f && gpuscale::InKeptRun(HudBox{270.f, 285.f, 152.f, 168.f}, s.box, s.n));
  CHECK(gpuscale::InKeptRun(HudBox{210.f, 220.f, 152.f, 168.f}, s.box, s.n));  // and the narrow frame's glyphs are still in it
  const HudBox other = {70.f, 130.f, 30.f, 50.f};
  gpuscale::KeptRunsUpdate(s, &other, 1, 120);   // a different string: its own run
  CHECK(s.n == 2);
  gpuscale::KeptRunsUpdate(s, nullptr, 0, 141);  // the first expired (last seen 110), the second not (120)
  CHECK(s.n == 1 && s.box[0].x0 == 70.f);
}

TEST(fe_mirror_layer_needs_grid_or_background_phase) {
  CHECK(gpuscale::FeMirrorLayer(true, false, false, 512, 512));   // the clamped grid
  CHECK(gpuscale::FeMirrorLayer(false, true, true, 128, 128));    // a front-end background layer
  CHECK(!gpuscale::FeMirrorLayer(false, true, false, 128, 128));  // drawn after another primitive
  CHECK(!gpuscale::FeMirrorLayer(false, false, true, 128, 128));  // not a front-end screen
  CHECK(!gpuscale::FeMirrorLayer(true, true, true, 32, 512));     // too small
}

TEST(edge_strip_takes_the_colour_at_the_quad_edge) {
  // the pause menu's rule: one triangle of a quad x 166..448 fading 177 -> 48 left to right
  const float x[3] = {166.f, 448.f, 166.f}, y[3] = {60.f, 60.f, 62.f}, c[3] = {177.f, 48.f, 177.f};
  CHECK(std::fabs(gpuscale::PlaneAt(x, y, c, 448.f, 62.f) - 48.f) < 0.01f);   // the edge colour on the far row too
  CHECK(std::fabs(gpuscale::PlaneAt(x, y, c, 166.f, 60.f) - 177.f) < 0.01f);  // the left edge (a left strip)
  CHECK(std::fabs(gpuscale::PlaneAt(x, y, c, 307.f, 61.f) - 112.5f) < 0.01f); // inside: the Gouraud value
  const float c2[3] = {10.f, 20.f, 30.f};                                     // a vertical ramp extrapolated: kept in range
  const float y2[3] = {0.f, 0.f, 10.f};
  CHECK(gpuscale::PlaneAt(x, y2, c2, 448.f, 40.f) <= 30.f);
  const float xd[3] = {5.f, 5.f, 5.f};                                        // degenerate: the nearest vertex
  CHECK(gpuscale::PlaneAt(xd, y, c, 448.f, 61.f) == 177.f);
}

TEST(edge_strip_meets_the_quad_at_the_band_edge) {
  CHECK(gpuscale::StripSeamX(166.f, 455.f, true) == 448.f);  // the pause row bar past the band: clipped at 447, the strip from 448
  CHECK(gpuscale::StripSeamX(166.f, 448.f, true) == 448.f);
  CHECK(gpuscale::StripSeamX(166.f, 440.f, true) == 440.f);  // a quad ending inside the band: its own edge
  CHECK(gpuscale::StripSeamX(57.f, 300.f, false) == 64.f);
  CHECK(gpuscale::StripSeamX(70.f, 300.f, false) == 70.f);
  // the bottom line fading 203 -> 62 over x 166..455: the strip's colour is the one at 448, not the quad's far end
  const float x[3] = {166.f, 455.f, 166.f}, y[3] = {400.f, 400.f, 401.f}, c[3] = {203.f, 62.f, 203.f};
  const float atSeam = gpuscale::PlaneAt(x, y, c, gpuscale::StripSeamX(166.f, 455.f, true), 400.f);
  CHECK(std::fabs(atSeam - (203.f - 141.f * 282.f / 289.f)) < 0.01f);
}

TEST(edge_strip_is_filtered_like_its_quad) {
  // the strip keeps its own clip (0..511) and takes the quad's sharp-bilinear mark, set or clear
  const std::uint64_t strip = 511ull << 16, sharpQuad = (447ull << 16) | 64 | gpuscale::kHudSharpBit, plainQuad = (447ull << 16) | 64;
  CHECK(gpuscale::StripScissor(strip, sharpQuad) == (strip | gpuscale::kHudSharpBit));
  CHECK(gpuscale::StripScissor(strip | gpuscale::kHudSharpBit, plainQuad) == strip);
  CHECK(gpuscale::StripScissor(strip, plainQuad) == strip);
}

TEST(fe_layer_hold_for_smooth_ramps_mirror_for_detail) {
  float ramp[64], grid[64];
  for (int i = 0; i < 64; ++i) {
    ramp[i] = 126.f - static_cast<float>(i);                  // the main menu's vignette alpha (126 at the edge, ~1 per column)
    grid[i] = (i % 11 == 3 || i % 11 == 4) ? 120.f : 20.f;    // the blueprint grid's lines
  }
  CHECK(gpuscale::FeLayerExtend(ramp, 64) == gpuscale::FeExtend::Hold);
  CHECK(gpuscale::FeLayerExtend(grid, 64) == gpuscale::FeExtend::Mirror);
}

TEST(fe_periodic_axis_is_the_first_whole_line) {
  float p[85];
  for (int i = 0; i < 85; ++i) p[i] = 20.f;
  for (int c = 5; c < 85; c += 14) { p[c] = 127.f; if (c + 1 < 85) p[c + 1] = 127.f; }  // lines every 14 texels, two wide
  CHECK(std::fabs(gpuscale::FePeriodicAxis(p, 85) - 5.5f) < 0.01f);
  p[0] = 127.f;                                     // a line cut by the edge is not the axis
  CHECK(std::fabs(gpuscale::FePeriodicAxis(p, 85) - 5.5f) < 0.01f);
  float flat[85];
  for (float& v : flat) v = 20.f;
  CHECK(gpuscale::FePeriodicAxis(flat, 85) < 0.f);  // no lines
  float odd[85];
  for (float& v : odd) v = 20.f;
  odd[10] = odd[20] = odd[60] = 127.f;              // uneven spacing: not a grid
  CHECK(gpuscale::FePeriodicAxis(odd, 85) < 0.f);
}

TEST(right_slide_in_is_unclipped_from_the_band_edge_on) {
  CHECK(gpuscale::IsRightSlideIn(200.f, 452.f, 100.f, 130.f));   // a row bar just past 448: no clip pop
  CHECK(gpuscale::IsRightSlideIn(300.f, 520.f, 100.f, 130.f));   // mid slide
  CHECK(!gpuscale::IsRightSlideIn(200.f, 448.f, 100.f, 130.f));  // resting inside the band: clipped as before
  CHECK(!gpuscale::IsRightSlideIn(200.f, 520.f, 100.f, 300.f));  // too tall: a panel, not a row
  CHECK(!gpuscale::IsRightSlideIn(50.f, 520.f, 100.f, 130.f));   // starts left of 100
  CHECK(!gpuscale::IsRightSlideIn(452.f, 474.f, 378.f, 400.f));  // a Track Select carousel thumbnail past the band
  CHECK(!gpuscale::IsRightSlideIn(440.f, 452.f, 233.f, 248.f));  // a LOCKED text glyph across the edge
  CHECK(gpuscale::IsRightSlideIn(380.f, 452.f, 100.f, 130.f));   // 72 wide: still a bar
  CHECK(!gpuscale::IsRightSlideIn(400.f, 452.f, 100.f, 130.f));  // 52 wide
}

TEST(right_slide_in_narrow_top_right_pieces_stay_clipped) {
  CHECK(!gpuscale::IsRightSlideIn(430.f, 470.f, 20.f, 40.f));   // a 40-wide Press Start piece at the top right: clipped
  CHECK(!gpuscale::IsRightSlideIn(420.f, 483.f, 20.f, 40.f));   // 63 wide: still not a bar
  CHECK(gpuscale::IsRightSlideIn(420.f, 484.f, 20.f, 40.f));    // 64 wide: the smallest bar
  CHECK(gpuscale::IsRightSlideIn(150.f, 500.f, 20.f, 40.f) == false);  // 350 wide: a panel
}

TEST(glyph_shader_path_is_opt_in) {
  CHECK(!gpuscale::UseGlyphShaderPath(true, true, false));    // default: the replacement is drawn
  CHECK(gpuscale::UseGlyphShaderPath(true, true, true));      // HP2_GLYPH_SHADER=1 on a classified glyph
  CHECK(!gpuscale::UseGlyphShaderPath(false, true, true));    // not a glyph
  CHECK(!gpuscale::UseGlyphShaderPath(true, false, true));    // not on the sharp text path
  CHECK(!gpuscale::UseGlyphShaderPath(false, false, false));
}

TEST(edge_strip_is_not_allowed_for_big_pictures) {
  CHECK(gpuscale::EdgeStripAllowed(128, 512));  // a narrow rule
  CHECK(gpuscale::EdgeStripAllowed(512, 64));   // a header bar
  CHECK(gpuscale::EdgeStripAllowed(255, 255));
  CHECK(!gpuscale::EdgeStripAllowed(256, 256));
  CHECK(!gpuscale::EdgeStripAllowed(256, 512));  // the main menu's preview
}

TEST(anisotropic_plan_follows_the_short_axis) {
  const gpuscale::Aniso round = gpuscale::AnisoPlan(4.f, 4.f, 16.f, 5.f);  // magnified or round: one tap, the isotropic level
  CHECK(round.taps == 1.f);
  CHECK(std::fabs(round.lod - 2.f) < 1e-4f);
  const gpuscale::Aniso road = gpuscale::AnisoPlan(16.f, 2.f, 16.f, 5.f);  // grazing ground: 8 taps, level 1 instead of 4
  CHECK(road.taps == 8.f);
  CHECK(std::fabs(road.lod - 1.f) < 1e-4f);
  const gpuscale::Aniso capped = gpuscale::AnisoPlan(64.f, 1.f, 4.f, 5.f);  // more stretch than taps: the level takes the rest
  CHECK(capped.taps == 4.f);
  CHECK(std::fabs(capped.lod - 4.f) < 1e-4f);
  const gpuscale::Aniso off = gpuscale::AnisoPlan(16.f, 2.f, 1.f, 5.f);  // setting Off: the old isotropic filter
  CHECK(off.taps == 1.f);
  CHECK(std::fabs(off.lod - 4.f) < 1e-4f);
  CHECK(gpuscale::AnisoPlan(0.25f, 0.25f, 16.f, 5.f).lod == 0.f);  // magnified: level 0
}

TEST(title_band_picture) {  // (the Press Start screen: 512x256 picture over 64..448, rows 75..259)
  CHECK(gpuscale::TitleBandPicture(64.f, 448.f, 75.f, 259.f, 512, 256));
  CHECK(!gpuscale::TitleBandPicture(64.f, 448.f, 261.f, 283.f, 512, 32));  // the Press Start bar: an ordinary strip
  CHECK(!gpuscale::TitleBandPicture(64.f, 448.f, 0.f, 448.f, 512, 512));   // a full-height layer (the grid's business)
  CHECK(!gpuscale::TitleBandPicture(100.f, 448.f, 75.f, 259.f, 512, 256)); // not across the band
  CHECK(!gpuscale::TitleBandPicture(64.f, 448.f, 261.f, 283.f, 128, 32));   // the loading bar ("Loading"): a strip, not the picture
  CHECK(gpuscale::TitleBandPicture(64.f, 448.f, 75.f, 259.f, 512, 256));    // the race loading picture: same layout as Press Start
}

TEST(select_car_screen_hash_is_stable) {  // (the hash the owner's log shows: 00d1b48f)
  CHECK_EQ(screenstate::Hash("Select Car"), 0x00d1b48fu);
}

TEST(select_car_geometry_rules) {
  using namespace gpuscale;
  const XSpan top = ExtendBarToWide(64.f, 448.f, 512.f);  // the grid strip: band to the frame's edges
  CHECK(top.x0 == 0.f && top.x1 == 512.f);
  const XSpan left = ExtendBarToWide(64.f, 300.f, 512.f);  // rests on the left edge only
  CHECK(left.x0 == 0.f && left.x1 == 300.f);
  const XSpan mid = ExtendBarToWide(100.f, 300.f, 512.f);  // inside the band: untouched
  CHECK(mid.x0 == 100.f && mid.x1 == 300.f);
  CHECK(std::fabs(CenterOnAxis(86.f, 174.f, 512.f) - 126.f) < 1e-4f);  // a box centred at 130 moves to 256
  CHECK(CenterOnAxis(206.f, 306.f, 512.f) == 0.f);
  CHECK(ShiftRightKeepMargin(448.f, 512.f) == 64.f);  // the colour column keeps its 21-column margin: 427 -> 491
  CHECK(std::fabs((512.f - (427.f + ShiftRightKeepMargin(448.f, 512.f))) - (448.f - 427.f)) < 1e-4f);
  CHECK(SelectCarColourSelector(414.f, 427.f, 150.f, 163.f, true, 16, 16, 512.f, 448.f));  // a swatch
  CHECK(SelectCarColourSelector(416.f, 425.f, 96.f, 112.f, true, 16, 16, 512.f, 448.f));   // the up arrow
  CHECK(!SelectCarColourSelector(300.f, 440.f, 150.f, 200.f, true, 16, 16, 512.f, 448.f)); // the car strip / wide pieces
  CHECK(!SelectCarColourSelector(414.f, 427.f, 380.f, 400.f, true, 16, 16, 512.f, 448.f)); // below the column
  CHECK(SelectCarColourSelector(414.f, 427.f, 150.f, 163.f, false, 256, 256, 512.f, 448.f));  // an untextured piece: the bound texture does not count
  CHECK(!SelectCarColourSelector(412.f, 424.f, 201.f, 215.f, true, 128, 256, 512.f, 448.f));  // the "k" of "unlock": a font sheet, not the column
  CHECK(!SelectCarColourSelector(412.f, 424.f, 201.f, 215.f, true, 256, 256, 512.f, 448.f));
  CHECK(SelectCarTopStrip(64.f, 448.f, 0.f, 108.f, 512.f, 448.f));
  CHECK(!SelectCarTopStrip(64.f, 448.f, 0.f, 448.f, 512.f, 448.f));  // a full-height layer: the grid's business
  CHECK(!SelectCarTopStrip(64.f, 448.f, 380.f, 448.f, 512.f, 448.f)); // not at the top
  CHECK(!SelectCarTopStrip(120.f, 448.f, 0.f, 108.f, 512.f, 448.f)); // not across the band
}

TEST(pending_hd_hold_is_bounded_and_select_car_only) {
  using gpuscale::HoldPendingHd;
  CHECK(HoldPendingHd(true, true, false, 100, 0, 40));    // first request
  CHECK(HoldPendingHd(true, true, false, 120, 100, 40));  // within the hold
  CHECK(!HoldPendingHd(true, true, false, 141, 100, 40)); // gave up: the original shows
  CHECK(!HoldPendingHd(true, false, false, 100, 0, 40));  // nothing loading (no replacement: drawn as it is)
  CHECK(!HoldPendingHd(true, true, true, 100, 0, 40));    // HD already on the GPU
  CHECK(!HoldPendingHd(false, true, false, 100, 0, 40));  // other screens never hold
}

TEST(panel_screen_corner_shift_is_stateless) {  // (pause / Starting Grid logo, 85..160 x 31..71, and the bottom-left prompt)
  using gpuscale::PanelScreenCornerShift;
  CHECK_EQ(PanelScreenCornerShift(85.f, 160.f, 31.f, 71.f, 512.f, 448.f), -1);   // logo
  CHECK_EQ(PanelScreenCornerShift(70.f, 166.f, 25.f, 75.f, 512.f, 448.f), -1);   // with its glow
  CHECK_EQ(PanelScreenCornerShift(80.f, 120.f, 400.f, 420.f, 512.f, 448.f), -1); // prompt
  CHECK_EQ(PanelScreenCornerShift(350.f, 440.f, 400.f, 420.f, 512.f, 448.f), 1); // right prompt
  CHECK_EQ(PanelScreenCornerShift(128.f, 250.f, 130.f, 155.f, 512.f, 448.f), 0); // the pause title: not a corner
  CHECK_EQ(PanelScreenCornerShift(64.f, 448.f, 0.f, 84.f, 512.f, 448.f), 0);     // a letterbox bar (wide)
  CHECK_EQ(PanelScreenCornerShift(200.f, 330.f, 31.f, 60.f, 512.f, 448.f), 0);   // centred, straddles the axis
}

TEST(select_car_name_anchors_left_with_4x3_margin) {  // (the name at columns 84..214 sits 20 columns from the 4:3 picture's edge)
  using gpuscale::SelectCarNameShift;
  const float dx = SelectCarNameShift(84.f, 214.f, 26.f, 72.f, 512.f, 448.f);
  CHECK(dx == -64.f);
  CHECK(std::fabs((84.f + dx) - (84.f - 64.f)) < 1e-4f);  // 20 columns from the frame's edge
  CHECK((214.f + dx) - (84.f + dx) == 214.f - 84.f);      // size untouched: translation only
  CHECK(SelectCarNameShift(168.f, 428.f, 52.f, 144.f, 1024.f, 896.f) == -128.f);  // scales with the internal frame
  CHECK(SelectCarNameShift(300.f, 440.f, 26.f, 72.f, 512.f, 448.f) == 0.f);  // right half: not the name
  CHECK(SelectCarNameShift(64.f, 448.f, 0.f, 108.f, 512.f, 448.f) == 0.f);   // the grid strip
  CHECK(SelectCarNameShift(84.f, 214.f, 200.f, 250.f, 512.f, 448.f) == 0.f); // mid-screen
  CHECK(SelectCarNameShift(70.f, 250.f, 26.f, 72.f, 512.f, 448.f) == -64.f);  // a 180-column header (over the old 150 limit)
  CHECK(SelectCarNameShift(70.f, 300.f, 26.f, 72.f, 512.f, 448.f) == 0.f);    // over 220 columns: not the header
}

TEST(select_car_header_selcar_tl_moves_81_430_to_17_366) {
  using gpuscale::SelectCarHeaderShift;
  const float dx = SelectCarHeaderShift(81.f, 430.f, 24.f, 75.f, 512.f, 448.f);
  CHECK(dx == -64.f);
  CHECK(81.f + dx == 17.f && 430.f + dx == 366.f);
  CHECK(SelectCarHeaderShift(162.f, 860.f, 48.f, 150.f, 1024.f, 896.f) == -128.f);  // scales with the internal frame
  CHECK(SelectCarHeaderShift(64.f, 448.f, 0.f, 84.f, 512.f, 448.f) == 0.f);          // the full-band grid strip is not the header
  CHECK(SelectCarHeaderShift(81.f, 430.f, 200.f, 260.f, 512.f, 448.f) == 0.f);       // mid-screen
  CHECK(SelectCarHeaderShift(40.f, 300.f, 24.f, 75.f, 512.f, 448.f) == 0.f);         // starts left of the band
  CHECK(SelectCarHeaderShift(300.f, 470.f, 24.f, 75.f, 512.f, 448.f) == 0.f);        // past the band's right edge
}

TEST(select_car_right_grid_keeps_square_width) {
  using gpuscale::ScaleU;
  // the last right segment 400..448 (u 100..148, 1 texel per column) extends to 512: u runs to 212, same texel width
  const float ratio = (512.f - 400.f) / (448.f - 400.f);
  CHECK(ScaleU(100.f, 100.f, ratio) == 100.f);  // the anchored edge stays
  CHECK(std::fabs(ScaleU(148.f, 100.f, ratio) - 212.f) < 1e-3f);
  CHECK(std::fabs((ScaleU(148.f, 100.f, ratio) - 100.f) / (512.f - 400.f) - (148.f - 100.f) / (448.f - 400.f)) < 1e-5f);  // texels per column unchanged
  CHECK(ScaleU(5.f, 5.f, 2.f) == 5.f && ScaleU(7.f, 5.f, 1.f) == 7.f);
  CHECK(gpuscale::SelectCarTransitionQuad(0.f, 512.f, 0.f, 448.f, 512.f, 448.f));
  CHECK(gpuscale::SelectCarTransitionQuad(64.f, 448.f, 0.f, 448.f, 512.f, 448.f));
  CHECK(!gpuscale::SelectCarTransitionQuad(64.f, 448.f, 0.f, 84.f, 512.f, 448.f));  // a bar, not a full picture
}

TEST(select_car_letterbox_runs_edge_to_edge) {
  using gpuscale::SelectCarLetterbox;
  using gpuscale::ExtendBarToWide;
  CHECK(SelectCarLetterbox(64.f, 448.f, 0.f, 84.f, true, 512.f, 448.f));     // top bar
  CHECK(SelectCarLetterbox(64.f, 448.f, 364.f, 448.f, true, 512.f, 448.f));  // bottom bar
  CHECK(!SelectCarLetterbox(64.f, 448.f, 0.f, 84.f, false, 512.f, 448.f));   // a textured strip (the grid): not a bar
  CHECK(!SelectCarLetterbox(100.f, 300.f, 0.f, 84.f, true, 512.f, 448.f));   // not across the band
  CHECK(!SelectCarLetterbox(64.f, 448.f, 150.f, 230.f, true, 512.f, 448.f)); // mid-screen
  CHECK(!SelectCarLetterbox(64.f, 448.f, 0.f, 448.f, true, 512.f, 448.f));   // a full-height layer
  const auto s = ExtendBarToWide(64.f, 448.f, 512.f);                        // the bar's x range: 0 to the full width
  CHECK(s.x0 == 0.f && s.x1 == 512.f);
}

TEST(select_car_bottom_bar_podium_and_tiling) {
  using namespace gpuscale;
  // the brand strip: +64, the 4:3 distance to the right edge (logged pieces of the 512-column frame)
  const auto bar = [](float x0, float x1, float y0, float y1, unsigned w, unsigned h) { return SelectCarBottomBarShift(x0, x1, y0, y1, w, h, 512.f, 448.f); };
  CHECK(bar(290.f, 313.f, 375.f, 397.f, 64, 64) == 64.f);   // the selected brand
  CHECK(bar(289.f, 314.f, 372.f, 398.f, 128, 64) == 64.f);  // the white box around it (a 128x64 picture: it stayed behind once)
  CHECK(bar(557.f, 575.f, 375.f, 397.f, 64, 64) == 64.f);   // (off-window logo past the frame edge: in the group, collapses)
  CHECK(bar(173.f, 196.f, 375.f, 397.f, 64, 64) == 64.f && bar(150.f, 173.f, 375.f, 397.f, 64, 64) == 64.f && bar(180.f, 189.f, 375.f, 397.f, 8, 8) == 64.f);  // (scrolled out under the '<')
  CHECK(SelectCarBottomLogo(375.f, 397.f, 8, 8, 448.f) && !SelectCarBottomLogo(375.f, 397.f, 16, 16, 448.f) && !SelectCarBottomLogo(387.f, 406.f, 64, 64, 448.f));
  CHECK(bar(194.f, 206.f, 375.f, 397.f, 16, 16) == 64.f);   // '<'
  CHECK(bar(405.f, 416.f, 375.f, 397.f, 16, 16) == 64.f);   // '>': 32 columns from the edge, as in 4:3
  CHECK(512.f - (416.f + bar(405.f, 416.f, 375.f, 397.f, 16, 16)) == 448.f - 416.f);
  CHECK(bar(422.f, 512.f, 372.f, 398.f, 16, 16) == 64.f && bar(314.f, 334.f, 372.f, 398.f, 16, 16) == 64.f);
  // the class divider (8x8, 9 columns) goes with the logos wherever it scrolls to (at 240..336 it was taken for the '<')
  CHECK(bar(454.f, 463.f, 375.f, 397.f, 8, 8) == 64.f && bar(313.f, 322.f, 375.f, 397.f, 8, 8) == 64.f && bar(258.f, 267.f, 375.f, 397.f, 8, 8) == 64.f);
  CHECK(bar(290.f, 296.f, 375.f, 394.f, 128, 256) == 0.f && bar(290.f, 296.f, 375.f, 394.f, 256, 256) == 0.f);  // letters are not the strip
  CHECK(bar(290.f, 313.f, 375.f, 397.f, 0, 0) == 64.f);     // an untextured piece
  CHECK(SelectCarBottomBarShift(580.f, 626.f, 750.f, 794.f, 64, 64, 1024.f, 896.f) == 128.f);
  CHECK(SelectCarShiftedScissorX1(511, 512.f) >= 564 && SelectCarShiftedScissorX1(900, 512.f) == 900 && SelectCarShiftedScissorX1(511, 1024.f) >= 1128);
  CHECK(bar(63.f, 187.f, 372.f, 398.f, 16, 16) == 0.f);
  CHECK(bar(0.f, 100.f, 380.f, 410.f, 16, 16) == 0.f);
  CHECK(bar(0.f, 237.5f, 274.8f, 292.9f, 128, 128) == 0.f);  // podium is not the carousel
  // "Cars Unlocked / NFS Points": every letter +64; the song box's letters and Help, the info panel and the strip are not that line
  const auto line = [](float x0, float x1, float y0, float y1, unsigned w, unsigned h) { return SelectCarCountersShift(x0, x1, y0, y1, w, h, 512.f, 448.f); };
  CHECK(line(209.f, 217.f, 407.f, 426.f, 128, 256) == 64.f && line(372.f, 380.f, 407.f, 426.f, 128, 256) == 64.f && line(428.f, 435.f, 408.f, 427.f, 128, 256) == 64.f);
  CHECK(line(166.f, 173.f, 408.f, 427.f, 128, 256) == 0.f && line(113.f, 120.f, 402.f, 424.f, 256, 256) == 0.f);
  CHECK(line(215.f, 218.f, 398.f, 417.f, 128, 256) == 0.f && line(280.f, 286.f, 399.f, 418.f, 128, 256) == 0.f);
  CHECK(line(290.f, 313.f, 375.f, 397.f, 64, 64) == 0.f && line(209.f, 217.f, 407.f, 426.f, 16, 16) == 0.f);
  // the info panel (Square), every logged row of it: letters and bars stay together
  const auto info = [](float x0, float x1, float y0, float y1, unsigned w, unsigned h) { return SelectCarInfoPanel(x0, x1, y0, y1, w, h, 512.f, 448.f); };
  CHECK(info(185.f, 193.f, 366.f, 385.f, 128, 256) && info(314.f, 320.f, 366.f, 385.f, 128, 256));
  CHECK(info(185.f, 191.f, 383.f, 402.f, 128, 256) && info(304.f, 310.f, 383.f, 402.f, 128, 256));
  CHECK(info(185.f, 192.f, 398.f, 417.f, 128, 256) && info(308.f, 314.f, 399.f, 418.f, 128, 256));
  CHECK(info(184.f, 322.f, 369.f, 383.f, 16, 16) && info(184.f, 322.f, 386.f, 400.f, 16, 16) && info(184.f, 322.f, 402.f, 416.f, 16, 16));
  CHECK(info(370.f, 386.f, 738.f, 770.f, 128, 256) == false);  // (right of the panel)
  CHECK(!info(290.f, 313.f, 375.f, 397.f, 64, 64) && !info(194.f, 206.f, 375.f, 397.f, 16, 16) && !info(258.f, 267.f, 375.f, 397.f, 8, 8));
  CHECK(!info(187.f, 289.f, 372.f, 398.f, 16, 16) && !info(63.f, 187.f, 372.f, 398.f, 16, 16) && !info(314.f, 422.f, 372.f, 398.f, 16, 16));
  CHECK(!info(209.f, 217.f, 407.f, 426.f, 128, 256));  // "Cars Unlocked"
  // segment 187..289 (16x16): only that piece; logos 64x64 rows 375..397
  CHECK(SelectCarBottomSegment(187.f, 289.f, 372.f, 398.f, 16, 16, 512.f, 448.f));
  CHECK(!SelectCarBottomSegment(187.f, 289.f, 372.f, 398.f, 64, 64, 512.f, 448.f));
  CHECK(!SelectCarBottomSegment(63.f, 187.f, 372.f, 398.f, 16, 16, 512.f, 448.f));
  CHECK(SelectCarBottomLogo(375.f, 397.f, 64, 64, 448.f) && !SelectCarBottomLogo(375.f, 397.f, 16, 16, 448.f));
  // the carousel's span (pre-shift [188,422], '<' to '>' as in 4:3): the selected brand in the white box and its neighbours on both
  // sides are drawn, logos wholly outside collapse
  CHECK(CarouselLogoInside(290.f, 313.f, 512.f) && CarouselLogoInside(313.f, 336.f, 512.f));  // the selected brand and the next one
  CHECK(CarouselLogoInside(198.f, 221.f, 512.f) && CarouselLogoInside(267.f, 290.f, 512.f));  // brands left of the box
  CHECK(CarouselLogoInside(337.f, 359.f, 512.f) && CarouselLogoInside(383.f, 406.f, 512.f) && CarouselLogoInside(407.f, 430.f, 512.f));
  CHECK(CarouselLogoInside(180.f, 203.f, 512.f));  // (scrolling: partly under the '<', clipped by the scissor)
  CHECK(!CarouselLogoInside(165.f, 188.f, 512.f) && !CarouselLogoInside(430.f, 453.f, 512.f) && !CarouselLogoInside(463.f, 575.f, 512.f));
  CHECK(CarouselLogoInside(580.f, 626.f, 1024.f) && !CarouselLogoInside(860.f, 906.f, 1024.f));
  // the shade over the logos left of the white box moves as they do, so each is as dark as in 4:3; the rest up to it is filled
  CHECK(bar(187.f, 289.f, 372.f, 398.f, 16, 16) == bar(198.f, 221.f, 375.f, 397.f, 64, 64));
  CHECK(SelectCarSegmentFillX(187.f, 187.f, 64.f) == 187.f && SelectCarSegmentFillX(289.f, 187.f, 64.f) == 187.f + 64.f);
  // podium piece 0..237.5 keeps its X; others do not
  CHECK(SelectCarPodiumKeep(0.f, 237.5f, 274.8f, 292.9f, 128, 128, 512.f, 448.f));
  CHECK(!SelectCarPodiumKeep(0.f, 237.5f, 274.8f, 292.9f, 64, 64, 512.f, 448.f) && !SelectCarPodiumKeep(439.2f, 511.9f, 274.8f, 292.9f, 128, 128, 512.f, 448.f));
  // smoke scissor: z < 0.001 gets 0..fbWidth-1; the 3D car (z > 0.001) keeps its own
  CHECK(SelectCarSmokeScissor(64ull | (447ull << 16) | (5ull << 32), 0.0005f, 512) == (0ull | (511ull << 16) | (5ull << 32)));
  CHECK(SelectCarSmokeScissor(64ull | (447ull << 16), 0.5f, 512) == (64ull | (447ull << 16)));
  // podium side pieces: extend outward at the frame's edges only
  CHECK(SelectCarPodiumEdge(0.f, 237.5f, 512.f) == -1 && SelectCarPodiumEdge(439.2f, 511.9f, 512.f) == 1);
  CHECK(SelectCarPodiumEdge(378.9f, 463.9f, 512.f) == 0);
  // top strip side copies: translated by one width, U runs on with the same slope (phase continues)
  const float dudx = 1024.f / 384.f;
  CHECK(std::fabs(TileU(1024.f, 384.f, dudx) - 2048.f) < 1e-3f);  // right copy starts where the strip's U ends
  CHECK(std::fabs(TileU(0.f, -384.f, dudx) + 1024.f) < 1e-3f);
  // podium
  CHECK(SelectCarPodiumPrim(0.0003f, 0, 511) && SelectCarPodiumPrim(0.0002f, 0, 511) && SelectCarPodiumPrim(0.0006f, 0, 511));
  CHECK(!SelectCarPodiumPrim(0.0039f, 0, 511) && !SelectCarPodiumPrim(0.0003f, 64, 575) && !SelectCarPodiumPrim(0.0001f, 0, 511));
  const unsigned long long t = ForceLinearTex1(0x1FFull);
  CHECK(((t >> 5) & 1) == 1 && ((t >> 6) & 7) == 1);
}

// Bottom left of Select Car: pieces as logged (Help on Select Car; the now-playing box on the main menu, which is the same box).
TEST(select_car_scene_is_centred) {
  using namespace gpuscale;
  CHECK(SelectCarScene(0.0003f, 0.0005f, true, false, 205.f, 208.f) && SelectCarScene(0.0003f, 0.0003f, false, false, 100.f, 140.f));
  CHECK(SelectCarScene(0.0003f, 0.0003f, true, true, 0.f, 237.5f) && SelectCarScene(0.f, 0.f, true, true, 439.2f, 511.9f));  // smoke, podium
  CHECK(!SelectCarScene(0.f, 0.f, false, true, 0.f, 200.f));             // a clear
  CHECK(!SelectCarScene(0.0003f, 0.0003f, true, true, 64.f, 448.f));     // a whole picture over the band, or the frame
  CHECK(!SelectCarScene(0.f, 0.f, true, true, 0.f, 512.f));
  CHECK(!SelectCarScene(0.0039f, 0.0039f, true, true, 79.f, 189.f) && !SelectCarScene(0.0003f, 0.0039f, true, false, 79.f, 189.f));  // flat elements
}

TEST(select_car_empty_turntable_moves_with_the_scene) {
  using namespace gpuscale;
  CHECK(SelectCarTableQuad(64.f, 448.f, 0.f, 448.f) && !SelectCarTableQuad(64.f, 448.f, 0.f, 108.f) && !SelectCarTableQuad(0.f, 512.f, 0.f, 448.f));
  const float pool = 64.f + 229.f * 0.75f + kSelectCarCentre;
  CHECK(std::fabs(pool - 256.f) < 2.f);  // the pool of light: the middle of the frame
  CHECK(SelectCarTableU(229.f) == 229.f && SelectCarTableU(0.f) == 458.f);  // the join: the texel as far from the pool on the other side
  CHECK(SelectCarTableU(-54.f) == 512.f);  // the picture's end
  {  // from the picture's last texel on, the left side fades to black (it was a strip of 3 of 255 to the screen's edge)
    const float xa = 64.f + 18.5f, per = 512.f / 384.f, end = SelectCarTableEnd(xa, per);
    CHECK(end > 42.f && end < 43.f && std::fabs(SelectCarTableU((end - xa) * per) - kSelectCarTableLast) < 0.01f);
  }
}

TEST(select_car_grid_lines_run_on_past_the_band) {
  using namespace gpuscale;
  CHECK(SelectCarGridPicture(512, 384) && SelectCarGridPicture(512, 512) && !SelectCarGridPicture(256, 256));
  const float dudx = 512.f / 384.f;
  const float lines[] = {5.6f, 20.2f, 34.5f, 48.8f, 63.4f, 77.6f, 93.6f, 108.2f, 408.9f, 423.4f, 437.6f, 452.2f, 466.5f, 480.8f, 494.5f, 508.9f};  // (measured)
  for (const bool mirrored : {false, true}) {
    const float d = mirrored ? -dudx : dudx, uL = mirrored ? 512.f : 0.f, uR = mirrored ? 0.f : 512.f;
    std::vector<float> at;  // the columns of the lines from 0 to 512, the strip's own ones near the joins included
    for (const float l : lines) {
      const float strip = 64.f + (l - uL) / d;
      if (strip >= 64.f && strip <= 448.f) at.push_back(strip);
      for (const bool left : {true, false}) {
        const float edge = left ? 64.f : 448.f, u0 = SelectCarGridU(left ? uL : uR, edge, edge, d, 1.f, left), x = edge + (l - u0) / d;
        if (left ? x >= 0.f && x < 64.f : x > 448.f && x <= 512.f) at.push_back(x);
      }
    }
    std::sort(at.begin(), at.end());
    int sides = 0;
    for (std::size_t i = 1; i < at.size(); ++i) {
      if (at[i - 1] > 100.f && at[i] < 400.f) continue;
      if (at[i] - at[i - 1] > 100.f) continue;  // (the middle lines are not listed)
      ++sides;
      CHECK(std::fabs(at[i] - at[i - 1] - kSelectCarGridPitch / dudx) < 1.3f);  // the texture's own unevenness, no more
      if ((at[i - 1] < 64.f && at[i] >= 64.f) || (at[i - 1] <= 448.f && at[i] > 448.f)) CHECK(std::fabs(at[i] - at[i - 1] - kSelectCarGridPitch / dudx) < 0.2f);  // the joins
    }
    CHECK(sides >= 17);
    for (float x = 0.f; x <= 64.f; x += 0.5f) {  // inside the picture: no wrap, no clamp
      const float u = SelectCarGridU(uL, 64.f, x, d, 1.f, true), w = SelectCarGridU(uR, 448.f, 448.f + x, d, 1.f, false);
      CHECK(u >= 0.f && u <= 512.f && w >= 0.f && w <= 512.f);
    }
  }
  // the end at u 512 is cut out in the picture: the side starts under the last line, and has its own line where that one is
  CHECK(SelectCarGridSeam(448.f, dudx, false) == 445.f && SelectCarGridSeam(64.f, dudx, true) == 64.f);
  CHECK(SelectCarGridSeam(448.f, -dudx, false) == 448.f && SelectCarGridSeam(64.f, -dudx, true) == 67.f);
  const float own = 64.f + 508.9f / dudx, other = 448.f + (408.9f - SelectCarGridU(512.f, 448.f, 448.f, dudx, 1.f, false)) / dudx;
  CHECK(std::fabs(own - other) < 0.2f && own > 445.f && own < 446.f);
  // the same in STQ units (one texel = q / 512)
  CHECK(std::fabs(SelectCarGridU(0.f, 64.f, 32.f, dudx / 512.f, 1.f / 512.f, true) * 512.f - SelectCarGridU(0.f, 64.f, 32.f, dudx, 1.f, true)) < 1e-2f);
}

TEST(two_player_select_car_keeps_the_games_places) {
  CHECK(screenstate::KeepsGamePlaces(screenstate::Hash("Select Car2P")));
  for (const char* other : {"Select Car", "Select Track", "New Main Menu", "Title Screen", "Pause Menu", ""}) CHECK(!screenstate::KeepsGamePlaces(screenstate::Hash(other)));
}

TEST(select_car_song_box_and_help_keep_the_left_margin) {
  using namespace gpuscale;
  const auto corner = [](float x0, float x1, float y0, float y1, unsigned w, unsigned h, float box) { return SelectCarLeftCornerShift(x0, x1, y0, y1, w, h, box, 512.f, 448.f); };
  for (const float box : {0.f, 189.f, 221.f, 300.f}) {  // Help is in the same place whether the box shows or not
    CHECK(corner(78.f, 94.f, 398.f, 424.f, 128, 256, box) == -64.f && corner(113.f, 120.f, 402.f, 424.f, 256, 256, box) == -64.f);
    if (box > 0.f) CHECK(corner(79.f, box, 344.f, 428.f, 16, 16, box) == -64.f && corner(79.f, box, 366.f, 385.f, 16, 16, box) == -64.f && corner(79.f, box, 387.f, 406.f, 16, 16, box) == -64.f);  // the panel, its rows
    CHECK(corner(84.f, 91.f, 366.f, 385.f, 128, 256, box) == -64.f && corner(166.f, 173.f, 408.f, 427.f, 128, 256, box) == -64.f);
    CHECK(corner(209.f, 217.f, 407.f, 426.f, 128, 256, box) == 0.f);  // "Cars Unlocked"
    CHECK(corner(198.f, 221.f, 375.f, 397.f, 64, 64, box) == 0.f && corner(194.f, 206.f, 375.f, 397.f, 16, 16, box) == 0.f);  // a logo, '<'
    CHECK(corner(100.f, 109.f, 375.f, 397.f, 8, 8, box) == 0.f && corner(63.f, 187.f, 372.f, 398.f, 16, 16, box) == 0.f && corner(187.f, 289.f, 372.f, 398.f, 16, 16, box) == 0.f);
    CHECK(corner(184.f, 322.f, 369.f, 383.f, 16, 16, box) == 0.f);    // a bar of the info panel
  }
  // the same letter box is the info panel's, or the song box's once its panel is there
  CHECK(corner(191.f, 197.f, 366.f, 385.f, 128, 256, 0.f) == 0.f && corner(191.f, 197.f, 366.f, 385.f, 128, 256, 221.f) == -64.f);
  CHECK(corner(270.f, 276.f, 345.f, 364.f, 128, 256, 300.f) == -64.f && corner(270.f, 276.f, 345.f, 364.f, 128, 256, 221.f) == 0.f);  // a long title
  CHECK(SelectCarLeftCornerShift(156.f, 188.f, 796.f, 848.f, 128, 256, 0.f, 1024.f, 896.f) == -128.f);
  CHECK(SelectCarSongPanel(79.f, 189.f, 344.f, 428.f, 16, 16, 512.f, 448.f) && !SelectCarSongPanel(79.f, 189.f, 366.f, 385.f, 16, 16, 512.f, 448.f));
  CHECK(SelectCarSongPanel(79.f, 300.f, 344.f, 428.f, 16, 16, 512.f, 448.f) && !SelectCarSongPanel(63.f, 187.f, 372.f, 398.f, 16, 16, 512.f, 448.f));
  CHECK(SelectCarUiLayer(0.0039f, 64) && !SelectCarUiLayer(0.0003f, 0) && !SelectCarUiLayer(0.0039f, 0));
}

TEST(radar_keeps_aspect_and_anchor) {
  CHECK(gpuscale::SelectCarMirrorX(448.5f, 448.f, false) == 446.5f);  // right copy: pixel 448 shows the texel of 446, not 447 again
  CHECK(gpuscale::SelectCarMirrorX(63.5f, 64.f, true) == 65.5f);
  CHECK(gpuscale::SelectCarMirrorX(447.5f, 448.f, false) == 447.5f);  // the edge column maps to itself
  using gpuscale::RadarKeepAspectX;
  CHECK(RadarKeepAspectX(90.f, 77.f, 1.f, -64.f) == 26.f);                // off: only the side anchor (-64)
  CHECK(std::fabs(RadarKeepAspectX(77.f, 77.f, 4.f / 3.f, -64.f) - 13.f) < 1e-4f);  // the left edge stays on its margin
  CHECK(std::fabs(RadarKeepAspectX(137.f, 77.f, 4.f / 3.f, -64.f) - (77.f + 80.f - 64.f)) < 1e-3f);  // 60 columns -> 80
  const float w4 = RadarKeepAspectX(160.f, 77.f, 0.75f, 64.f) - RadarKeepAspectX(77.f, 77.f, 0.75f, 64.f);
  CHECK(std::fabs(w4 - 83.f * 0.75f) < 1e-3f);                            // the shift is a translation: widths scale by k only
}

TEST(radar_pieces_group_into_one_widget) {
  using namespace gpuscale;
  RadarSpan cur[16];
  int n = 0;
  RadarSpanAdd(cur, n, 16, 20, 80);   // left half
  RadarSpanAdd(cur, n, 16, 81, 140);  // right half (touching)
  CHECK(n == 1 && cur[0].x0 == 20 && cur[0].x1 == 140);
  RadarSpanAdd(cur, n, 16, 300, 340); // a distant element stays apart
  CHECK(n == 2);
  // The first quad of a frame already sees last frame's group: both halves get the same anchor and span.
  const RadarSpan prev[1] = {{20, 140}};
  const RadarSpan a = RadarGroupSpan(prev, 1, nullptr, 0, 20, 80);
  const RadarSpan b = RadarGroupSpan(prev, 1, nullptr, 0, 81, 140);
  CHECK(a.x0 == 20 && a.x1 == 140 && b.x0 == a.x0 && b.x1 == a.x1);
  // Left half drawn first with no history: alone; with the right half already in `cur` it joins it.
  const RadarSpan c[1] = {{81, 140}};
  const RadarSpan g = RadarGroupSpan(nullptr, 0, c, 1, 20, 80);
  CHECK(g.x0 == 20 && g.x1 == 140);
  CHECK(RadarGroupSpan(prev, 1, nullptr, 0, 300, 340).x0 == 300);
}

TEST(light_strip_cells_keep_uniform_spacing) {
  using namespace gpuscale;
  const float x0[5] = {150.f, 170.f, 190.f, 210.f, 230.f};  // cells 12 wide, pitch 20, straddling the mirror's dead zone edge
  const float sx0 = x0[0], sx1 = x0[4] + 12.f;
  const float c = 0.5f * (sx0 + sx1), d = LightStripShift(sx0, sx1, 512.f), k = 0.75f;
  float gap0 = 0.f;
  for (int i = 0; i < 4; ++i) {
    const float a1 = LightStripMapX(x0[i] + 12.f, c, k, d), b0 = LightStripMapX(x0[i + 1], c, k, d);
    if (i == 0) gap0 = b0 - a1;
    CHECK(std::fabs((b0 - a1) - gap0) < 1e-3f);
    CHECK(std::fabs(gap0 - 8.f * k) < 1e-3f);
  }
}

// Every distinct 16x16 box of one logged pursuit (probe lines, x0 x1 y0 y1): the marker's, then all the others.
TEST(marker_below_the_car_takes_every_logged_marker_box_and_no_other) {
  using gpuscale::CarMarkerPiece;
  using gpuscale::HudBox;
  static const short kMarker[][4] = {
      {374,391,398,425},{367,384,398,425},{360,377,398,425},{355,372,398,425},{349,367,398,425},{344,362,398,425},
      {340,358,398,425},{337,354,398,425},{334,351,398,425},{331,348,398,425},{328,346,398,425},{326,343,398,424},
      {324,341,398,424},{322,339,398,424},{320,337,398,424},{319,336,398,424},{318,335,398,424},{317,334,398,424},
      {316,333,398,424},{316,332,398,424},{314,331,398,424},{314,330,398,423},{313,329,398,423},{312,328,398,423},
      {311,328,398,423},{311,327,398,423},{310,326,398,423},{309,325,398,423},{308,325,398,423},{308,324,398,423},
      {307,323,398,423},{306,322,398,423},{305,322,398,423},{305,320,398,422},{304,320,398,422},{304,319,398,422},
      {303,319,398,422},{302,318,398,422},{302,317,398,422},{301,317,398,422},{301,317,398,423},{300,316,398,423},
      {299,315,398,423},{298,314,398,423},{297,313,398,423},{296,312,398,423},{295,311,398,423},{294,310,398,423},
      {293,310,398,423},{293,309,398,423},{292,308,398,423},{290,307,398,423},{289,306,398,424},{288,305,398,424},
      {287,304,398,424},{286,302,398,424},{285,302,398,424},{284,301,398,424},{283,299,398,424},{282,299,398,424},
      {281,298,398,425},{280,297,398,425},{278,295,398,425},{276,293,398,425},{277,295,398,425},{278,296,398,425},
      {281,299,398,425},{283,300,398,425},{284,302,398,425},{286,303,398,425},{287,304,398,425},{288,305,398,425},
      {289,307,398,425},{290,308,398,425},{292,309,398,425},{293,310,398,425},{294,311,398,425},{295,313,398,425},
      {296,314,398,425},{298,315,398,424},{299,316,398,424},{301,317,398,424},{302,319,398,424},{304,320,398,424},
      {305,322,398,424},{307,323,398,424},{308,325,398,424},{311,328,398,424},{313,329,398,424},{319,335,398,424},
      {323,340,398,424},{325,341,398,424},{328,344,398,424},{329,346,398,424},{331,347,398,424},{332,349,398,424},
      {334,351,398,424},{336,353,398,424},{338,355,398,424},{340,356,398,424},{341,358,398,424},{344,361,398,424},
      {346,362,398,424},{348,365,398,424},{351,368,398,424},{353,370,398,424},{356,373,398,424},{359,376,398,424},
      {363,380,398,424},{367,383,398,424},{370,387,398,424},{374,391,398,424},{371,389,398,426},{362,379,398,425},
      {353,370,398,425},{329,347,398,425},{323,341,398,425},{317,335,398,425},{312,329,398,425},{307,324,398,424},
      {303,320,398,424},{296,313,398,424},{292,309,398,424},{284,300,398,423},{281,298,398,423},{279,295,398,423},
      {277,293,398,423},{275,292,398,423},{274,290,398,423},{272,287,398,422},{270,286,398,422},{268,284,398,422},
      {267,283,398,422},{266,281,398,422},{265,280,398,422},{263,279,398,422},{263,278,398,421},{262,277,398,421},
      {261,276,398,421},{260,275,398,421},{259,274,398,421},{258,273,398,421},{258,272,398,420},{257,272,398,420},
      {257,271,398,420},{256,271,398,420},{256,269,398,420},{255,269,398,420},{255,268,398,419},{254,268,398,419},
      {254,267,398,418},{254,266,398,418},{253,266,398,418},{253,265,398,418},{252,265,398,418},{251,264,398,418},
      {251,263,398,418},{250,263,398,418},{250,262,398,417},{249,261,398,417},{248,260,398,417},{247,259,398,417},
      {247,259,398,418},{246,259,398,418},{245,258,398,418},{245,257,398,418},{244,257,398,418},{244,256,398,418},
      {243,256,398,418},{242,255,398,418},{242,254,398,418},{241,254,398,418},{241,253,398,418},{240,253,398,419},
      {239,253,398,419},{240,254,398,420},{241,254,398,420},{241,255,398,420},{242,256,398,420},{243,257,398,420},
      {244,257,398,420},{244,258,398,420},{245,259,398,420},{245,260,398,420},{246,260,398,420},{247,261,398,420},
      {247,262,398,420},{248,262,398,420},{248,263,398,420},{249,263,398,420},{248,263,398,421},{249,264,398,421},
      {250,265,398,421},{250,266,398,422},{251,266,398,422},{251,267,398,422},{252,268,398,422},{253,268,398,422},
      {253,269,398,423},{254,270,398,423},{254,271,398,423},{255,271,398,423},{256,272,398,423},{256,272,398,424},
      {256,273,398,424},{257,274,398,424},{258,275,398,425},{257,275,398,425},{257,274,398,425},{256,274,398,425},
      {256,273,398,425},{255,272,398,425},{259,276,398,425},{259,277,398,425},{260,277,398,425},{261,278,398,425},
      {262,280,398,425},{263,280,398,425},{264,281,398,425},{265,283,398,425},{266,283,398,424},{268,284,398,424},
      {269,286,398,424},{271,287,398,424},{272,289,398,424},{273,290,398,424},{274,291,398,424},{275,292,398,424},
      {276,293,398,424},{277,293,398,424},{278,294,398,423},{278,295,398,423},{279,295,398,422},{278,294,398,422},
      {278,293,398,422},{277,293,398,422},{277,292,398,421},{276,291,398,421},{275,290,398,421},{274,289,398,421},
      {272,287,398,421},{271,286,398,421},{270,285,398,421},{269,284,398,420},{269,283,398,420},{268,283,398,420},
      {268,282,398,420},{267,281,398,420},{266,281,398,420},{266,280,398,420},{265,280,398,420},{265,278,398,420},
      {264,278,398,420},{263,277,398,420},{262,276,398,420},{262,275,398,420},{262,275,398,419},{261,274,398,419},
      {260,274,398,419},
  };
  static const short kOther[][4] = {
      {196,312,82,98},{295,304,84,94},{284,293,84,94},{330,436,57,73},{330,436,40,56},{330,436,22,38},
      {274,283,84,94},{264,273,84,94},{254,263,84,94},{244,253,84,94},{233,242,84,94},{223,232,84,94},
      {213,222,84,94},{203,212,84,94},{349,356,75,89},{127,130,181,185},{127,129,181,185},{126,129,181,185},
      {126,128,181,185},{125,128,181,185},{125,127,181,185},{124,127,181,185},{124,126,181,185},{123,126,181,185},
      {123,125,181,185},{122,125,181,185},{122,124,181,185},{121,124,181,185},{121,124,181,186},{121,123,181,185},
      {121,123,181,186},{120,122,181,186},{120,123,181,186},{119,121,181,186},{119,122,181,186},{118,120,181,186},
      {284,294,84,99},{118,121,181,186},{160,160,212,213},{160,160,213,213},{117,120,181,186},{117,119,181,186},
      {160,160,211,213},{116,118,181,186},{159,160,211,213},{159,160,212,213},{116,119,181,186},{115,118,181,186},
      {115,117,181,186},{159,160,210,213},{159,160,210,211},{158,160,210,211},{158,160,210,213},{114,116,181,186},
      {114,116,181,187},{115,117,181,187},{114,117,181,187},{113,116,181,187},{113,115,181,187},{157,160,210,211},
      {157,160,210,213},{157,160,209,211},{112,114,181,187},{157,160,209,210},{111,113,181,187},{112,115,181,187},
      {156,160,209,210},{156,160,210,213},{110,113,181,187},{110,112,181,187},{156,160,209,211},{111,114,181,187},
      {156,160,208,211},{109,112,181,187},{109,111,181,187},{155,160,208,211},{155,160,210,213},{155,160,208,210},
      {108,111,181,187},{155,160,209,213},{108,110,181,188},{110,112,181,188},{109,112,181,188},{108,109,181,188},
      {109,111,181,188},{107,109,181,188},{154,160,208,210},{154,160,209,213},{154,160,207,210},{108,111,181,188},
      {107,108,181,188},{108,108,181,188},{106,108,181,188},{106,110,181,188},{153,160,207,210},{153,160,208,213},
      {105,109,181,188},{104,109,181,188},{104,109,182,188},{153,160,206,210},{104,108,181,188},{104,108,182,188},
      {152,160,206,210},{152,160,208,213},{152,160,208,212},{103,108,181,188},{103,108,182,188},{152,160,207,212},
      {103,107,181,188},{103,107,182,188},{102,107,182,188},{102,107,182,189},{151,160,206,210},{151,160,207,212},
      {102,106,182,188},{102,106,182,189},{151,160,205,210},{101,106,182,188},{101,106,182,189},{150,160,205,210},
      {150,160,207,212},{101,105,182,188},{101,105,182,189},{150,160,206,212},{100,105,182,189},{150,160,205,209},
      {100,104,182,189},{100,104,183,189},{99,104,182,189},{99,104,183,189},{150,160,204,209},{149,160,204,209},
      {149,160,206,212},{98,103,182,189},{98,103,183,189},{149,160,206,211},{98,103,183,190},{97,103,183,189},
      {97,103,183,190},{97,102,183,189},{97,102,183,190},{148,160,204,209},{148,160,206,211},{97,102,184,190},
      {149,160,205,210},{97,103,184,190},{98,103,184,190},{149,160,207,212},{98,104,183,190},{99,104,183,190},
      {150,160,206,210},{150,160,207,213},{151,160,208,213},{100,105,183,190},{151,160,206,211},{151,160,207,211},
      {101,105,183,190},{101,106,183,190},{152,160,207,211},{152,160,209,213},{102,106,183,189},{102,106,183,190},
      {152,160,209,214},{102,107,183,189},{102,107,183,190},{152,160,208,211},{153,160,208,211},{153,160,209,214},
      {103,107,183,189},{103,107,183,190},{153,160,208,212},{153,160,210,214},{103,108,183,189},{103,108,183,190},
      {104,108,183,189},{104,108,183,190},{153,160,209,212},{104,108,182,189},{154,160,209,212},{154,160,210,214},
      {104,109,182,189},{104,109,183,190},{154,160,210,215},{104,109,183,189},{153,160,210,215},{152,160,210,214},
      {101,106,184,190},{151,160,209,214},{100,105,184,190},{100,105,184,191},{99,104,184,191},{150,160,207,211},
      {150,160,208,213},{150,160,206,211},{98,104,184,190},{98,104,184,191},{98,103,184,191},{149,160,207,213},
      {97,103,184,191},{149,160,206,210},{97,102,184,191},{96,102,184,191},{96,102,185,191},{148,160,205,210},
      {148,160,207,212},{95,101,184,191},{95,101,185,192},{148,160,206,212},{95,100,184,191},{95,100,185,192},
      {148,160,204,210},{94,100,185,191},{94,100,185,192},{147,160,204,209},{147,160,206,212},{93,99,185,191},
      {93,99,185,192},{147,160,206,211},{93,99,186,192},{146,160,204,209},{146,160,205,211},{92,98,185,192},
      {92,98,186,192},{147,160,203,211},{160,160,209,211},{146,160,203,211},{91,97,185,192},{91,97,186,193},
      {146,160,203,210},{160,160,209,210},{145,160,203,210},{145,160,205,210},{90,97,186,192},{90,97,186,193},
      {145,160,203,208},{90,96,186,192},{90,96,186,193},{144,159,203,208},{144,159,204,209},{89,95,186,193},
      {89,95,187,193},{144,159,202,207},{88,95,186,193},{88,95,187,194},{143,158,202,207},{143,158,204,209},
      {87,94,187,193},{87,94,187,194},{143,158,202,206},{143,158,203,208},{86,93,187,193},{86,93,188,194},
      {142,157,201,206},{142,157,203,208},{85,93,187,194},{85,93,188,194},{141,156,201,205},{141,156,203,207},
      {85,92,187,194},{85,92,188,195},{84,91,188,194},{84,91,189,195},{140,155,201,204},{140,155,202,206},
      {83,90,188,195},{83,90,189,195},{140,154,200,204},{140,154,202,206},{82,89,189,195},{82,89,189,196},
      {139,154,200,203},{139,154,202,205},{81,89,189,195},{81,89,190,196},{138,153,200,203},{138,153,201,205},
      {80,88,189,196},{80,88,190,197},{138,152,199,202},{138,152,201,204},{78,87,190,196},{78,87,191,197},
      {137,151,199,202},{137,151,201,204},{77,86,190,196},{77,86,191,198},{136,150,199,202},{136,150,201,203},
      {77,85,191,197},{77,85,193,198},{77,78,191,193},{77,77,192,193},{135,150,199,201},{135,150,200,203},
      {77,84,191,197},{77,84,194,199},{77,77,191,194},{77,77,192,194},{135,149,198,201},{135,149,200,202},
      {77,83,193,198},{77,83,196,199},{134,148,198,200},{134,148,200,202},{77,82,194,198},{77,82,197,200},
      {133,147,198,200},{133,147,200,202},{77,81,196,199},{77,81,199,200},{132,146,198,200},{132,146,199,201},
      {77,80,197,200},{77,80,200,201},{131,145,198,199},{131,145,199,201},{77,79,199,202},{77,79,200,202},
      {131,144,197,199},{131,144,198,200},{77,78,200,202},{77,78,201,202},{130,143,197,199},{130,143,198,200},
      {129,142,197,199},{129,142,198,199},{128,141,197,199},{128,142,197,199},{127,140,197,198},{127,141,197,199},
      {126,139,196,198},{126,139,197,198},{125,138,196,198},{124,137,196,197},{124,137,196,198},{123,136,195,197},
      {123,136,196,198},{122,135,195,197},{122,135,196,198},{121,134,195,196},{121,134,196,198},{120,133,195,196},
      {120,133,196,198},{118,132,194,196},{118,132,196,198},{117,131,194,196},{117,131,196,198},{116,129,194,196},
      {116,129,195,198},{115,128,194,196},{115,128,195,198},{114,127,194,196},{114,127,195,198},{113,126,193,196},
      {113,126,195,198},{111,124,193,197},{111,124,195,198},{110,123,193,197},{110,123,195,198},{109,122,193,197},
      {109,122,195,199},{108,120,193,197},{108,120,195,199},{106,119,193,198},{106,119,195,199},{105,118,193,198},
      {105,118,195,199},{104,116,193,198},{104,116,195,200},{102,115,193,199},{102,115,195,200},{101,113,193,199},
      {101,113,195,200},{100,112,194,199},{100,112,195,201},{98,110,194,200},{98,110,195,201},{97,109,194,201},
      {97,109,195,202},{95,107,194,201},{95,107,196,202},{94,106,195,202},{94,106,196,203},{93,104,195,202},
      {93,104,196,204},{91,103,196,203},{91,103,197,204},{90,101,196,204},{90,101,197,205},{88,100,197,205},
      {88,100,198,206},{87,98,197,206},{87,98,198,207},{86,97,198,207},{86,97,199,208},{84,95,198,208},
      {84,95,199,209},{83,94,199,209},{83,94,200,210},{82,92,200,210},{82,92,201,211},{80,91,201,211},
      {80,91,201,212},{79,89,202,212},{79,89,202,213},{78,87,203,214},{77,86,204,215},{77,86,204,216},
      {77,84,204,215},{77,77,214,215},{77,84,205,217},{77,82,205,217},{77,77,213,217},{77,83,206,212},
      {77,83,206,218},{77,81,207,211},{77,81,207,217},{77,80,208,209},{77,80,209,215},{77,78,210,214},
      {77,77,211,211},
  };
  const auto marker = [](const short* b, std::uint32_t size) {
    return CarMarkerPiece(HudBox{static_cast<float>(b[0]), static_cast<float>(b[1]), static_cast<float>(b[2]), static_cast<float>(b[3])}, size, size);
  };
  int missed = 0, caught = 0, otherSize = 0;
  for (const auto& b : kMarker) missed += marker(b, 16) ? 0 : 1, otherSize += marker(b, 32) ? 1 : 0;
  for (const auto& b : kOther) caught += marker(b, 16) ? 1 : 0;
  CHECK(missed == 0);
  CHECK(caught == 0);
  CHECK(otherSize == 0);
}


TEST(young_original_hold_is_select_car_only_and_bounded) {
  using gpuscale::HoldYoungOriginal;
  CHECK(HoldYoungOriginal(true, false, false, 512, 512, 100, 0, 8));     // first draw: held
  CHECK(HoldYoungOriginal(true, false, false, 512, 512, 108, 100, 8));   // within the window
  CHECK(!HoldYoungOriginal(true, false, false, 512, 512, 109, 100, 8));  // gave up: the original shows
  CHECK(!HoldYoungOriginal(true, false, true, 512, 512, 100, 0, 8));     // HD ready
  CHECK(!HoldYoungOriginal(true, true, false, 512, 512, 100, 0, 8));     // pending: HoldPendingHd's business
  CHECK(!HoldYoungOriginal(true, false, false, 32, 64, 100, 0, 8));      // a small UI piece
  CHECK(!HoldYoungOriginal(false, false, false, 512, 512, 100, 0, 8));   // other screens never
}

namespace {
bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }
bool Finite(float v) { return std::isfinite(v); }
constexpr int kHiScales[] = {6, 8};
}  // namespace

TEST(axis_limit_edges_are_symmetric_at_6x_and_8x) {
  for (int n : kHiScales) {
    const float s = static_cast<float>(n), total = 16.f * s;  // a 16 px quad showing 16*n HD texels
    float lo = 0, hi = 0;
    gpuscale::AxisLimit(100.f, 116.f, 0.f, s, 0.f, lo, hi);  // left/right (same maths for top/bottom)
    CHECK(Near(lo, 0.5f * s));                                // half a pixel in
    CHECK(Near(hi, total - 0.5f * s));
    CHECK(Near(lo, total - hi));                              // inset left == inset right
    float lo2 = 0, hi2 = 0;
    gpuscale::AxisLimit(40.f, 56.f, 3.f, s, 0.f, lo2, hi2);   // another position, same quad: same insets
    CHECK(Near(lo2 - 3.f, lo) && Near(hi2 - 3.f, hi));
  }
}

TEST(axis_limit_fractional_edges_at_6x_and_8x) {
  for (int n : kHiScales) {
    const float s = static_cast<float>(n);
    float lo = 0, hi = 0;
    gpuscale::AxisLimit(10.f, 20.3f, 0.f, s, 0.f, lo, hi);  // centres 10.5 .. 19.5
    CHECK(Near(lo, 0.5f * s) && Near(hi, 9.5f * s));
    gpuscale::AxisLimit(10.25f, 20.75f, 0.f, s, 0.f, lo, hi);  // first centre 10.5, last 20.5
    CHECK(Near(lo, (10.5f - 10.25f) * s) && Near(hi, (20.5f - 10.25f) * s));
    CHECK(lo <= hi && Finite(lo) && Finite(hi));
  }
}

TEST(axis_limit_mirrored_quad_at_6x_and_8x) {
  for (int n : kHiScales) {
    const float s = static_cast<float>(n);
    float lo = 0, hi = 0;
    gpuscale::AxisLimit(0.f, 8.f, 8.f * s, -s, 0.f, lo, hi);  // u runs 8n -> 0
    CHECK(Near(lo, 0.5f * s) && Near(hi, 7.5f * s));
    CHECK(Near(lo, 8.f * s - hi));  // symmetric
  }
}

TEST(axis_limit_render_target_inset_at_6x_and_8x) {
  for (int n : kHiScales) {
    const float s = static_cast<float>(n);
    float lo = 0, hi = 0;
    gpuscale::AxisLimit(0.f, 8.f, 0.f, s, 0.5f, lo, hi);  // a whole pixel in on each side
    CHECK(Near(lo, s) && Near(hi, 7.f * s));
    gpuscale::AxisLimit(0.f, 8.f, 8.f * s, -s, 0.5f, lo, hi);  // mirrored target
    CHECK(Near(lo, s) && Near(hi, 7.f * s));
    gpuscale::AxisLimit(0.f, 1.f, 0.f, s, 0.5f, lo, hi);  // narrower than the inset: the middle
    CHECK(Near(lo, 0.5f * s) && Near(hi, 0.5f * s));
  }
}

TEST(axis_limit_never_gives_nan_or_a_negative_width) {
  const float edges[][2] = {{0.f, 0.f}, {0.f, 0.4f}, {5.f, 5.9f}, {7.5f, 7.5f}, {10.f, 9.f}, {-3.f, 4.f}, {100.f, 100.01f}};
  for (int n : kHiScales)
    for (float inset : {0.f, 0.5f})
      for (float sgn : {1.f, -1.f})
        for (const auto& e : edges) {
          float lo = 0, hi = 0;
          gpuscale::AxisLimit(e[0], e[1], 0.f, sgn * static_cast<float>(n), inset, lo, hi);
          CHECK(Finite(lo) && Finite(hi));
          CHECK(hi - lo >= 0.f);
        }
}

TEST(extend_axis_grows_both_edges_equally_at_6x_and_8x) {
  for (int n : kHiScales) {
    const float s = static_cast<float>(n);
    float a0 = 100.f, a1 = 116.f, ua = 0.f, ub = 16.f * s;  // s texels per pixel
    gpuscale::ExtendAxis(a0, a1, ua, ub, 2, 2);
    CHECK(Near(100.f - a0, a1 - 116.f));  // symmetric growth, 2 texels = 2/s pixels
    CHECK(Near(100.f - a0, 2.f / s));
    CHECK(Near(ua, -2.f) && Near(ub, 16.f * s + 2.f));
    CHECK(Near((ub - ua) / (a1 - a0), s));  // the texture keeps its scale
    float b0 = 100.f, b1 = 116.f, ub0 = 16.f * s, ub1 = 0.f;  // mirrored quad
    gpuscale::ExtendAxis(b0, b1, ub0, ub1, 1, 3);
    CHECK(Near(b0, 100.f - 3.f / s) && Near(b1, 116.f + 1.f / s));
    CHECK(Near((ub0 - ub1) / (b1 - b0), s));
    float z0 = 5.f, z1 = 5.f, zu = 0.f, zv = 4.f;  // zero width: unchanged, no NaN
    gpuscale::ExtendAxis(z0, z1, zu, zv, 2, 2);
    CHECK(Near(z0, 5.f) && Near(z1, 5.f) && Finite(zu) && Finite(zv));
  }
}

TEST(fit_and_lower_step_through_6x_and_8x) {
  CHECK_EQ(gpuscale::Lower(8), 6);
  CHECK_EQ(gpuscale::Lower(6), 4);
  CHECK_EQ(gpuscale::Fit(8, 10, kH, kL), 8);                  // 640 wide: 5120 x 8192 fits
  CHECK_EQ(gpuscale::Fit(8, 16, 448, gpuscale::kLimit10), 8);  // 1024 * 8 = 8192, inclusive
  CHECK_EQ(gpuscale::Fit(8, 17, 448, gpuscale::kLimit10), 6);  // 1088 * 8 > 8192, * 6 fits
  CHECK_EQ(gpuscale::Fit(8, 22, 448, gpuscale::kLimit10), 4);  // 1408 * 6 = 8448 > 8192
  CHECK_EQ(gpuscale::Fit(7, 10, 448, kL), 6);                 // between listed: next one down
}

TEST(one_page_16_bit_targets_start_small_and_are_freed_when_idle) {
  CHECK_EQ(gpuscale::InitialTargetRows(1, true, 512), 64);
  CHECK_EQ(gpuscale::InitialTargetRows(0, true, 512), 64);
  CHECK_EQ(gpuscale::InitialTargetRows(1, false, 512), 512);
  CHECK_EQ(gpuscale::InitialTargetRows(8, true, 512), 512);
  CHECK(!gpuscale::IdleSmallTarget(1, 700, 101));
  CHECK(gpuscale::IdleSmallTarget(1, 701, 101));
  CHECK(!gpuscale::IdleSmallTarget(8, 100000, 0));
}

TEST(hud_far_z_is_not_a_halo) {
  CHECK(gpuscale::IsHudFarZ(1.0f));
  CHECK(gpuscale::IsHudFarZ(0.99f));
  CHECK(!gpuscale::IsHudFarZ(0.5f));  // a brake-light halo in the 3D world
  CHECK(!gpuscale::IsHudFarZ(0.0039f));
}

// HdTapsForDraw(filter, scale, taps, primType, mipped, regionWrap); negative = the GPU's sampler
TEST(the_automatic_hd_filter_is_the_gpus_only_for_3d_meshes_from_6x) {
  using gpuscale::HdTapsForDraw;
  const int a = gpuscale::kHdFilterAuto;
  for (unsigned prim = 3; prim <= 5; ++prim) {
    for (int scale : {6, 8, 16}) CHECK_EQ(HdTapsForDraw(a, scale, 2, prim, true, false), -16.f);
    for (int scale : {1, 2, 3, 4}) CHECK_EQ(HdTapsForDraw(a, scale, 4, prim, true, false), 16.f);  // below: as before
  }
  CHECK_EQ(HdTapsForDraw(a, 8, 2, 3, true, true), 16.f);    // region wrap: the shader's, as before
  CHECK_EQ(HdTapsForDraw(a, 8, 2, 6, true, false), 2.f);    // sprites
  CHECK_EQ(HdTapsForDraw(a, 8, 2, 3, false, false), 2.f);   // no mip levels
}

TEST(the_hd_filter_setting_wins_over_the_automatic_choice) {
  using gpuscale::HdTapsForDraw;
  for (int scale : {1, 4, 6, 8, 16}) {
    CHECK_EQ(HdTapsForDraw(0, scale, 2, 3, true, false), 16.f);  // the shader's filter: 3D meshes keep 16 taps
    CHECK_EQ(HdTapsForDraw(0, scale, 2, 6, true, false), 2.f);
    CHECK_EQ(HdTapsForDraw(0, scale, 2, 3, false, false), 2.f);
    CHECK_EQ(HdTapsForDraw(1, scale, 2, 3, true, false), -16.f);  // the GPU's: meshes get the same anisotropy
    for (unsigned prim = 0; prim < 7; ++prim) CHECK_EQ(HdTapsForDraw(1, scale, 2, prim, false, false), -2.f);
    CHECK_EQ(HdTapsForDraw(1, scale, 2, 4, true, true), -2.f);  // region wrap: the shader samples it, with the setting's taps
  }
}

// HdTapsForDepth, then for a front-end state HdTapsForFrontEnd, as gs_gpu.cpp applies them; the values are the game's draws (ADR 0051)
TEST(the_automatic_hd_filter_leaves_the_hud_and_the_menus_to_the_shader) {
  const int a = gpuscale::kHdFilterAuto;
  // (a draw whose vertices' q runs from qMin to qMax)
  const auto HdTapsForVertices = [](int filter, float taps, float zMax, float qMin, float qMax, std::uint64_t zbuf) {
    const float byDepth = gpuscale::HdTapsForDepth(filter, taps, zMax);
    return gpuscale::AsksForQ(filter, taps, zbuf) ? gpuscale::HdTapsForFrontEnd(byDepth, qMin == 1.f && qMax == 1.f) : byDepth;
  };
  const auto z = [](std::uint32_t gsZ) { return static_cast<float>(static_cast<double>(gsZ) / 4294967296.0); };
  // ZBUF: the front end's Z16S at 0x100 (depth write off / on), the race's Z24 at 0x100, the mirror view's Z16S at 0x1AE
  const std::uint64_t menu = 0x13A000100ull, menuZ = 0x3A000100ull, race = 0x131000100ull, mirror = 0x13A0001AEull;
  for (std::uint32_t gsZ : {0u, 0x100u, 0xFFE600u, 0xFFFE00u, 0x1000000u}) {  // front-end menu quads, whatever their layer's Z
    CHECK_EQ(HdTapsForVertices(a, -16.f, z(gsZ), 1.f, 1.f, menu), 16.f);
    CHECK_EQ(HdTapsForVertices(a, -16.f, z(gsZ), 1.f, 1.f, menuZ), 16.f);
  }
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0xFFFFFF00u), 1.f, 1.f, race), 16.f);          // the race HUD
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0xFFFFFF00u), 0.0036f, 0.0074f, race), 16.f);  // the HUD's map: tilted, at the HUD's depth
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0x40700u), 25.6f, 181.5f, race), -16.f);       // a road mesh
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0x100u), 0.0071f, 0.0089f, race), -16.f);      // a distant mesh
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0x40700u), 25.6f, 181.5f, menu), -16.f);       // the 3D car in a menu
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0x40700u), 37.5f, 37.5f, race), -16.f);        // a billboard facing the camera
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0x40700u), 0.98f, 1.f, menu), -16.f);          // a mesh passing through q = 1
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0x40700u), 1.f, 1.02f, menu), -16.f);
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0xFFFF00u), 1.f, 1.f, mirror), -16.f);         // the race's mirror frame
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0x5D700u), 1.f, 1.f, race), -16.f);            // particles (q = 1), at any Z,
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0xFFF500u), 1.f, 1.f, race), -16.f);           // a menu layer's Z included
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0x100u), 1.f, 1.f, race), -16.f);
  CHECK_EQ(HdTapsForVertices(a, -16.f, z(0x20000u), 1.f, 1.f, mirror), -16.f);          // the same in the mirror view
  CHECK_EQ(HdTapsForVertices(a, 2.f, 0.0f, 1.f, 1.f, menu), 2.f);                       // already the shader's
  CHECK_EQ(HdTapsForVertices(1, -16.f, z(0x100u), 1.f, 1.f, menu), -16.f);              // an explicit GPU sampler stays
  CHECK_EQ(HdTapsForVertices(0, 16.f, z(0x100u), 1.f, 1.f, menu), 16.f);
}

// The vertices' q is read only for the front end's depth buffer under the automatic choice: a race's draws must cost nothing more.
TEST(the_automatic_hd_filter_does_not_read_q_in_a_race) {
  const int a = gpuscale::kHdFilterAuto;
  for (std::uint64_t zbuf : {0x131000100ull, 0x31000100ull, 0x13A0001AEull, 0x3A0001AEull}) CHECK(!gpuscale::AsksForQ(a, -16.f, zbuf));
  CHECK(gpuscale::AsksForQ(a, -16.f, 0x13A000100ull));
  CHECK(gpuscale::AsksForQ(a, -16.f, 0x3A000100ull));
  CHECK(!gpuscale::AsksForQ(a, 2.f, 0x13A000100ull));
  CHECK(!gpuscale::AsksForQ(1, -16.f, 0x13A000100ull));
  CHECK(!gpuscale::AsksForQ(0, 16.f, 0x13A000100ull));
  CHECK_EQ(gpuscale::HdTapsForFrontEnd(16.f, true), 16.f);  // already the shader's (far depth)
}

TEST(the_scene_behind_the_pause_does_not_crowd_the_logo_out_of_the_corner_groups) {
  using gpuscale::HudBox;
  // 1000 small scene triangles drawn before the logo (depth written, nearer), then the logo's flat pieces; the list holds 768
  const auto groups = [](bool paused, HudBox& first) {
    static HudBox list[768];
    int n = 0;
    const auto record = [&](const HudBox& b, float z, bool zmsk) {
      if (gpuscale::UiGroupPiece(paused, z, zmsk) && n < 768) list[n++] = b;
    };
    for (int i = 0; i < 1000; ++i) {
      const float x = 70.f + static_cast<float>(i % 37) * 10.f, y = 100.f + static_cast<float>(i % 23) * 10.f;
      record({x, x + 4.f, y, y + 4.f}, 0.4f, false);
    }
    for (int i = 0; i < 4; ++i) record({64.f + 26.f * i, 92.f + 26.f * i, 28.f, 72.f}, 1.f, true);
    HudBox out[24];
    int dir[24];
    const int k = gpuscale::UiCornerGroups(list, n, out, dir, 24, 512.f, 448.f);
    for (int i = 0; i < k; ++i)
      if (dir[i] == -1 && out[i].x0 == 64.f && out[i].x1 == 170.f && out[i].y0 == 28.f && out[i].y1 == 72.f) return true;
    first = k ? out[0] : HudBox{};
    return false;
  };
  HudBox first{};
  CHECK(groups(true, first));
  CHECK(!groups(false, first));  // every primitive listed (the old rule): the list is full before the logo
  CHECK(gpuscale::UiGroupPiece(false, 0.4f, false));  // other menu screens: unchanged
  CHECK(!gpuscale::UiGroupPiece(true, 0.4f, true) && !gpuscale::UiGroupPiece(true, 1.f, false));
}

// Report 101: the screen name read out of guest RAM and handed to the renderer only when it changes.
namespace screenname101 {
void Put(std::vector<std::uint8_t>& ram, std::uint32_t at, std::uint32_t v) { std::memcpy(ram.data() + at, &v, 4); }
}  // namespace screenname101

TEST(the_screen_name_is_read_through_the_games_screen_list) {
  using screenname101::Put;
  std::vector<std::uint8_t> ram(0x340000, 0);
  char name[screenstate::kNameSize] = "stale";
  const auto size = static_cast<std::uint32_t>(ram.size());
  screenstate::ReadName(ram.data(), size, name);
  CHECK(name[0] == 0);  // no list yet
  Put(ram, 0x3305A4, 0x80001000u);  // (kseg0 address: masked)
  Put(ram, 0x1000 + 0x19C, 0x2000);
  Put(ram, 0x2000 + 0x10, 0x3000);
  Put(ram, 0x3000 + 8, 0x4000);
  std::memcpy(ram.data() + 0x4000, "Select Track", 13);
  const screenstate::Where w = screenstate::ReadName(ram.data(), size, name);
  CHECK(std::strcmp(name, "Select Track") == 0 && w.list == 0x80001000u && w.cur == 0x2000);
  Put(ram, 0x3000 + 8, size - 3);  // a name running into the end of RAM stops there
  std::memcpy(ram.data() + size - 3, "abc", 3);
  screenstate::ReadName(ram.data(), size, name);
  CHECK(std::strcmp(name, "abc") == 0);
  Put(ram, 0x2000 + 0x10, size - 2);  // a link outside RAM: no name
  screenstate::ReadName(ram.data(), size, name);
  CHECK(name[0] == 0);
}

TEST(the_screen_name_is_handed_on_only_when_it_changes) {
  screenstate::LastName last;
  CHECK(!last.Take("", false));
  CHECK(last.Take("Select Car", false));
  CHECK(!last.Take("Select Car", false));
  CHECK(last.Take("Select Track", false));
  CHECK(last.Take("", false));
  const char longName[] = "0123456789012345678901234567890123456789012345678901234567890123456789";
  CHECK(last.Take(longName, false) && !last.Take(longName, false) && std::strlen(last.name) == screenstate::kNameSize - 1);
}

TEST(only_select_car_to_select_track_is_handed_on_at_a_drawing_dma) {
  screenstate::LastName last;
  CHECK(!last.Take("Challenge", true));   // waits for the refresh
  CHECK(last.Take("Challenge", false));
  CHECK(!last.Take("Select Car", true));  // the old screen may be drawn once more
  CHECK(last.Take("Select Car", false));
  CHECK(!last.Take("Challenge", true));
  CHECK(last.Take("Select Track", true));
  CHECK(!last.Take("Select Track", false));
  CHECK(!last.Take("Select Car", true));  // back: at the refresh
}

// Report 108, the logged sequence: pause entry. Frame 5141 (changed, no logo group yet) and 5142 draw the logo 64..170 x 28..72;
// its group is learned from 5142, so 5142 itself showed it at its 4:3 place.
TEST(frame_with_an_unplaced_corner_piece_is_not_shown) {
  const gpuscale::HudBox boxes[] = {{64.f, 120.f, 28.f, 72.f}, {118.f, 170.f, 30.f, 70.f}};
  const std::uint8_t unplaced[] = {1, 1}, moved[] = {0, 0};
  const gpuscale::HudBox logo = {64.f, 170.f, 28.f, 72.f};
  CHECK(gpuscale::UiGroupShowsUnplaced(logo, boxes, unplaced, 2));
  CHECK(!gpuscale::UiGroupShowsUnplaced(logo, boxes, moved, 2));
  const gpuscale::HudBox tiny = {64.f, 72.f, 28.f, 36.f}, junk = {-40.f, 170.f, 28.f, 72.f};
  CHECK(!gpuscale::UiGroupShowsUnplaced(tiny, boxes, unplaced, 2));  // (too small to see)
  CHECK(!gpuscale::UiGroupShowsUnplaced(junk, boxes, unplaced, 2));  // (off the band: 3D menu junk)
  gpuscale::UiHold h;
  h.Frame(false, true, 0);  // no screen change seen yet: nothing is held
  CHECK(!h.Skip(0, 1));
  h.Frame(true, false, 0);  // 5141: the screen changes
  CHECK(!h.Skip(0, 2));
  h.Frame(false, true, 0);   // 5142: the logo still at its 4:3 place
  CHECK(!h.Skip(140, 7));    // (the other buffer is on the display)
  CHECK(h.Skip(0, 3));       // its own picture is not shown
  CHECK(h.Skip(0, 3));       // presented again, unchanged (30 fps, a load): still not
  CHECK(!h.Skip(140, 8));    // the other page is shown as usual
  CHECK(h.Skip(0, 3));
  CHECK(!h.Skip(0, 4));      // drawn again: shown
  CHECK(!h.Skip(0, 4));
  h.Frame(false, true, 140);
  CHECK(h.Skip(140, 9));
  for (int i = 0; i < gpuscale::UiHold::kRepeats; ++i) CHECK(h.Skip(140, 9));
  CHECK(!h.Skip(140, 9));    // never for ever
  h.Frame(false, true, 0);   // a third: over the limit, shown
  CHECK(h.held == gpuscale::UiHold::kMax);
  CHECK(!h.Skip(0, 5));
  h.Frame(true, false, 0);
  for (int i = 0; i < gpuscale::UiHold::kFrames; ++i) h.Frame(false, false, 0);
  h.Frame(false, true, 0);  // long after the change: shown
  CHECK(!h.Skip(0, 6));
}

TEST(screens_after_an_event_are_menus_and_the_race_is_not) {
  for (const char* name : {"Events Unlocked", "Reward menu", "Race Results", "Best Lap Times", "Best Total Times", "End Game Menu", "Autosave"}) CHECK(screenstate::IsAfterRace(name));
  CHECK(!screenstate::IsAfterRace(""));  // (the race itself has no screen name)
  CHECK(!screenstate::IsAfterRace("Pre Race Stats"));
  CHECK(!screenstate::IsAfterRace(nullptr));
}

TEST(radar_cells_are_spaced_evenly_first_and_last_stay) {
  using namespace gpuscale;
  // The logged cell boxes: gaps of 1 column, but 2 after the 4th and the 9th.
  const float seen[10] = {203.f, 213.f, 223.f, 233.f, 244.f, 254.f, 264.f, 274.f, 284.f, 295.f};
  float left[10];
  for (int i = 0; i < 10; ++i) left[i] = seen[i] + RadarCellEvenDx(HudBox{seen[i], seen[i] + 9.f, 84.f, 94.f}, 16, 16);
  CHECK(std::fabs(left[0] - 203.f) < 0.01f);
  CHECK(std::fabs(left[9] - 295.f) < 0.01f);
  for (int i = 0; i < 9; ++i) CHECK(std::fabs((left[i + 1] - left[i] - 9.f) - 11.f / 9.f) < 0.01f);
  // Nothing else moves: the panel behind, the taller flash quad, the marker below the car.
  CHECK(RadarCellEvenDx(HudBox{196.f, 312.f, 82.f, 98.f}, 16, 16) == 0.f);
  CHECK(RadarCellEvenDx(HudBox{284.f, 294.f, 84.f, 99.f}, 16, 16) == 0.f);
  CHECK(RadarCellEvenDx(HudBox{244.f, 253.f, 398.f, 425.f}, 16, 16) == 0.f);
}

TEST(only_a_marked_quad_shows_an_even_letter) {
  CHECK(!gpuscale::ShowsEvenLetter(gpuscale::kNoLimits));  // 1x: no limits are set, and the letter keeps its atlas
  const float marked[4] = {gpuscale::kEvenLetter, gpuscale::kEvenLetter, gpuscale::kEvenLetter, gpuscale::kEvenLetter};
  CHECK(gpuscale::ShowsEvenLetter(marked));
  for (const float u : {0.0f, 100.0f, 1023.0f}) {  // a letter of 11 pixels anywhere in an atlas, both ways round
    float lim[4] = {};
    gpuscale::AxisLimit(173.0f, 184.0f, u, 1.6f, 0.0f, lim[0], lim[2]);
    gpuscale::AxisLimit(68.0f, 93.0f, u, -1.1f, 0.5f, lim[1], lim[3]);
    CHECK(!gpuscale::ShowsEvenLetter(lim));
  }
}

MINITEST_MAIN()
