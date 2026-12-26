// Internal resolution limits (ADR 0020): the largest scale that fits Direct3D 11's texture size limit.
#include <cmath>

#include "minitest.h"
#include "gs_scale.h"
#include "screen_state.h"

namespace {
constexpr int kH = 1024, kL = gpuscale::kLimit11;
}

TEST(a_640_wide_target_fits_at_16x) {
  CHECK(gpuscale::Fits(10, kH, 16, kL));
  CHECK_EQ(gpuscale::Fit(16, 10, kH, kL), 16);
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
  // bottom carousel group: right edge 509 -> 560*s, dx 51 at s=1; Help (x < 185) untouched
  CHECK(SelectCarBottomBarShift(290.f, 509.f, 375.f, 397.f, 512.f, 448.f) == 51.f);
  CHECK(SelectCarBottomBarShift(185.f, 320.f, 366.f, 418.f, 512.f, 448.f) == 51.f);  // (the caller tests the text block's own shift first)
  CHECK(SelectCarBottomBarShift(422.f, 512.f, 372.f, 398.f, 512.f, 448.f) == 51.f);
  CHECK(SelectCarBottomBarShift(557.f, 575.f, 375.f, 397.f, 512.f, 448.f) == 51.f);  // (off-window logo past the frame edge: in the group, collapses)
  CHECK(SelectCarLeftArrow(248.f, 256.f, 375.f, 397.f, 8, 512.f, 448.f) && !SelectCarLeftArrow(337.f, 359.f, 375.f, 397.f, 64, 512.f, 448.f));
  CHECK(!SelectCarLeftArrow(187.f, 289.f, 372.f, 398.f, 16, 512.f, 448.f));  // (the bar segment is not the arrow)
  CHECK(SelectCarLeftArrow(244.f, 252.f, 376.f, 396.f, 0, 512.f, 448.f));  // (untextured triangle arrow: tme 0)
  CHECK(SelectCarSegmentRight(SelectCarBottomBarShift(314.f, 422.f, 372.f, 398.f, 512.f, 448.f), 512.f) == 314.f + 51.f);  // (no gap: 187..365 meets 365..563)
  CHECK(SelectCarCarouselLayer(0.0040f, false, 0, 0, 64, 512.f) && SelectCarCarouselLayer(0.0040f, true, 8, 8, 64, 512.f));
  CHECK(!SelectCarCarouselLayer(0.0003f, true, 512, 512, 0, 512.f));  // (the 3D car: z 0.0003, tex 512x512, scissor 0..511)
  CHECK(!SelectCarCarouselLayer(0.0020f, false, 0, 0, 64, 512.f) && !SelectCarCarouselLayer(0.0040f, true, 512, 512, 64, 512.f) && !SelectCarCarouselLayer(0.0040f, false, 0, 0, 0, 512.f));
  CHECK(SelectCarShiftedScissorX1(511, 512.f) >= 564 && SelectCarShiftedScissorX1(900, 512.f) == 900 && SelectCarShiftedScissorX1(511, 1024.f) >= 1128);
  CHECK(SelectCarLeftArrowShift(248.f, 256.f, 512.f) == 131.f && SelectCarLeftArrowShift(496.f, 512.f, 1024.f) == 262.f);
  {  // one shift per primitive: logo 337..453 -> 388..504, '>' 454..463 -> 505..514 (+51, never +102); '<' 248..257 lands on 379..388
    const float dl = SelectCarBottomBarShift(337.f, 453.f, 375.f, 397.f, 512.f, 448.f), dg = SelectCarBottomBarShift(454.f, 463.f, 375.f, 397.f, 512.f, 448.f);
    CHECK(337.f + dl == 388.f && 453.f + dl == 504.f && 454.f + dg == 505.f && 463.f + dg == 514.f);
    CHECK(248.f + SelectCarLeftArrowShift(248.f, 257.f, 512.f) == 379.f && 248.f * 2.f + SelectCarLeftArrowShift(496.f, 514.f, 1024.f) == 758.f);
  }
  CHECK(SelectCarBottomBarShift(63.f, 187.f, 372.f, 398.f, 512.f, 448.f) == 0.f);
  CHECK(SelectCarBottomBarShift(0.f, 100.f, 380.f, 410.f, 512.f, 448.f) == 0.f);
  CHECK(SelectCarBottomBarShift(0.f, 237.5f, 274.8f, 292.9f, 512.f, 448.f) == 0.f);  // podium is not the carousel
  CHECK(AlignRightEdge(489.f, 509.f) == -20.f);
  // text block: own shift 198 (centre 252.5 -> 450.5); other pieces 0
  CHECK(SelectCarBottomTextShift(185.f, 320.f, 366.f, 418.f, 512.f, 448.f) == 224.f);
  CHECK(SelectCarBottomTextShift(290.f, 509.f, 375.f, 397.f, 512.f, 448.f) == 0.f);
  CHECK(SelectCarBottomTextShift(63.f, 187.f, 372.f, 398.f, 512.f, 448.f) == 0.f);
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
  // dark bar segment: right edge joins the shifted 314 segment (365)
  CHECK(SelectCarSegmentRight(51.f, 512.f) == 365.f && SelectCarSegmentRight(102.f, 1024.f) == 730.f);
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
  CHECK(SelectCarTileDx(64.f, 448.f, true) == -384.f && SelectCarTileDx(64.f, 448.f, false) == 384.f);
  const float dudx = 1024.f / 384.f;
  CHECK(std::fabs(TileU(1024.f, 384.f, dudx) - 2048.f) < 1e-3f);  // right copy starts where the strip's U ends
  CHECK(std::fabs(TileU(0.f, -384.f, dudx) + 1024.f) < 1e-3f);
  // podium
  CHECK(SelectCarPodiumPrim(0.0003f, 0, 511) && SelectCarPodiumPrim(0.0002f, 0, 511) && SelectCarPodiumPrim(0.0006f, 0, 511));
  CHECK(!SelectCarPodiumPrim(0.0039f, 0, 511) && !SelectCarPodiumPrim(0.0003f, 64, 575) && !SelectCarPodiumPrim(0.0001f, 0, 511));
  const unsigned long long t = ForceLinearTex1(0x1FFull);
  CHECK(((t >> 5) & 1) == 1 && ((t >> 6) & 7) == 1);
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

TEST(screens_after_an_event_are_menus_and_the_race_is_not) {
  for (const char* name : {"Events Unlocked", "Reward menu", "Race Results", "Best Lap Times", "Best Total Times", "End Game Menu", "Autosave"}) CHECK(screenstate::IsAfterRace(name));
  CHECK(!screenstate::IsAfterRace(""));  // (the race itself has no screen name)
  CHECK(!screenstate::IsAfterRace("Pre Race Stats"));
  CHECK(!screenstate::IsAfterRace(nullptr));
}

// Report 87: the raw boxes the game draws for the track / car strip (rows 372..398), in draw order: 16 thumbnails, three bar
// segments, the arrow, the selection frame.
namespace strip87 {
using gpuscale::HudBox;
constexpr HudBox kBar{64.f, 209.f, 372.f, 398.f}, kFrame{209.f, 234.f, 372.f, 397.f}, kArrow{405.f, 416.f, 374.f, 396.f};
constexpr HudBox kHelp{78.f, 120.f, 398.f, 424.f}, kLogo{64.f, 88.f, 60.f, 98.f};
int WholeRow(HudBox* b) {
  const float edge[] = {210.f, 233.f, 256.f, 278.f, 301.f, 324.f, 347.f, 370.f, 392.f, 415.f, 438.f};  // (xb <= 456 only, as UiAnchor records)
  int n = 0;
  for (int i = 0; i + 1 < 11; ++i) b[n++] = {edge[i], edge[i + 1], 374.f, 396.f};
  b[n++] = kBar;
  b[n++] = kArrow;
  b[n++] = kFrame;
  b[n++] = kHelp;
  b[n++] = kLogo;
  return n;
}
bool Dropped(const HudBox& group, const HudBox* boxes, int n) {
  HudBox rows[24];
  const int k = gpuscale::UiWideRows(boxes, n, rows, 24, 512.f);
  return gpuscale::UiInsideRow(group, rows, k);
}
}  // namespace strip87

TEST(a_part_of_the_strip_makes_the_groups_that_were_seen) {
  using namespace strip87;
  HudBox out[4];
  int dir[4];
  CHECK(gpuscale::UiCornerGroups(&kBar, 1, out, dir, 4, 512.f, 448.f) == 1 && dir[0] == -1 && out[0].x1 == 209.f);
  const HudBox tail[] = {kBar, kArrow, kFrame};
  CHECK(gpuscale::UiCornerGroups(tail, 3, out, dir, 4, 512.f, 448.f) == 2);
}

TEST(the_whole_strip_drops_the_groups_made_from_its_parts) {
  using namespace strip87;
  HudBox row[32], out[24];
  int dir[24];
  const int n = WholeRow(row);
  const int k = gpuscale::UiCornerGroups(row, n, out, dir, 24, 512.f, 448.f);
  for (int i = 0; i < k; ++i) CHECK(out[i].y0 != 372.f && out[i].y0 != 374.f);  // (the whole row is no group)
  CHECK(Dropped(kBar, row, n));
  CHECK(Dropped({64.f, 234.f, 372.f, 398.f}, row, n));
  CHECK(Dropped(kArrow, row, n));
}

TEST(corner_groups_outside_a_wide_row_stay_for_their_30_presents) {
  using namespace strip87;
  HudBox row[32];
  const int n = WholeRow(row);
  for (int present = 0; present < 30; ++present) {
    CHECK(!Dropped(kHelp, row, n));  // (the prompt under the strip: its rows are its own)
    CHECK(!Dropped(kLogo, row, n));
    CHECK(!Dropped({380.f, 448.f, 380.f, 420.f}, row, n));  // (reaches below the row)
    CHECK(!Dropped(kHelp, nullptr, 0));  // a present without the group's pieces
    CHECK(!Dropped(kBar, &kArrow, 1));   // nor one with other small pieces
  }
}

TEST(a_logo_and_prompt_no_wider_than_a_corner_are_not_a_row) {
  using namespace strip87;
  const HudBox logo[] = {{64.f, 90.f, 28.f, 72.f}, {90.f, 116.f, 28.f, 72.f}, {116.f, 142.f, 28.f, 72.f}, {142.f, 170.f, 28.f, 72.f}};
  CHECK(!Dropped({64.f, 116.f, 28.f, 72.f}, logo, 4));
  const HudBox banner[] = {{79.f, 150.f, 398.f, 424.f}, {150.f, 221.f, 398.f, 424.f}};  // (main menu: banner over Help)
  CHECK(!Dropped(kHelp, banner, 2));
}

MINITEST_MAIN()
