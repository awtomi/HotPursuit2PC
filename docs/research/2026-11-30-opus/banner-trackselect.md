# Now-playing banner split + Track Select spill (Opus diagnosis, 2026-11-30)
Build: owner's HotPursuit2Native.exe == .cache\build\release (SHA-256 A126694D…3C0B37, HEAD 4de0674). Owner settings 16x, 16:9, 2560x1440
(1 GS column = 5 px; the 4:3 band 64..448 = px 320..2240). Runs: .cache\native\test\2026-11-30 223020 and 223148 (HP2_HUD_LOG_ALL logs
.cache\native\hud-trackselect*.txt). Both runs' Quick Race went straight to "Pre Race Stats": the test memory card skips Track Select,
so Track Select itself was not captured (see Open item).

## (a) Banner: the long title is split in two (in race, not the main menu) - 4de0674 is NOT the cause
Evidence: shot 22-09-38 (race HUD). Panel and `"One Little Victory (` moved left by 64 columns (panel px 75..730 = cols 15..146, orig 79..210);
`Inst)"` was left in place at px 890..1010 = cols 178..202. The gap (~310 px) is the 64-column shift. Orig "(" ends at col ~180, "I" starts
at ~178: one contiguous string.
Cause: in a race UiFrameNow() is false, so UiAnchor/UiCornerMode (4de0674) never run; placement is HudEdges -> gpuscale::HudEdgeShift per
glyph (gs_scale.h:99): centre <= 180 shifts -64, 180 < centre < 330 stays (the mirror's dead zone). Glyphs from "I" on have centres > 180 and
stay. KeepRuns (gs_scale.h:158) only protects runs whose WHOLE box stays (centred messages); a run whose box moves (union 84..202, centre
143 -> -64) has no protection, so it is split at column 180. Any long string on a band side that reaches into the dead zone does the same.
Fix: a run whose union box moves takes all its glyphs with it (mirror of KeepRuns).

### LOCAL TASK A1 - gs_scale.h: MoveRuns + InMovedRun (insert after line 194, the closing `}` of InKeptRun)
Current code around the insertion point (lines 189-194, unchanged):
```cpp
inline bool InKeptRun(const HudBox& b, const HudBox* runs, int n) {
  if (b.x1 - b.x0 > 96.f || b.y1 - b.y0 > 64.f) return false;
  for (int i = 0; i < n; ++i)
    if (b.x1 >= runs[i].x0 - 16.f && b.x0 <= runs[i].x1 + 16.f && b.y1 >= runs[i].y0 - 24.f && b.y0 <= runs[i].y1 + 24.f) return true;
  return false;
}
```
Add `inline int MoveRuns(const HudBox* boxes, int n, HudBox* out, int maxOut, float frameW, float want, int minMembers = 3)`: a copy of
KeepRuns (lines 158-185: same kMax 512, union-find, JoinRunsSwept over GlyphSized boxes, union u, member count) with ONE different test:
`anyDiffers` = some member has `HudEdgeShift(member.x0, member.x1, frameW) != want`; output u when
`want != 0.f && members >= minMembers && anyDiffers && HudEdgeShift(u.x0, u.x1, frameW) == want`.
Add `inline bool InMovedRun(const HudBox& b, const HudBox* runs, int n)`: false unless GlyphSized(b); cx = (b.x0+b.x1)/2, cy = (b.y0+b.y1)/2;
true when for some i: `cx >= runs[i].x0 - 4 && cx <= runs[i].x1 + 4 && cy >= runs[i].y0 - 4 && cy <= runs[i].y1 + 4`.
Comment (English): "Strings on a side of the race HUD (the now-playing title) that reach into the dead zone: the run's box decides for all its glyphs."

### LOCAL TASK A2 - gs_gpu.cpp: remember and apply moved runs
1) Line 1764 is `gpuscale::KeptRunSet g_keptRuns;  // (remembered 30 frames: ...)`. Add below it:
`gpuscale::KeptRunSet g_movedRuns[2];  // runs whose box moves: [0] left (-64), [1] right (+64); remembered 30 frames`
2) Lines 1900-1903 now:
```cpp
  gpuscale::HudBox runs[16];
  const int k = gpuscale::KeepRuns(g_hudBoxes.data(), static_cast<int>(g_hudBoxes.size()), runs, 16, 512.f);
  gpuscale::KeptRunsUpdate(g_keptRuns, runs, k, g_frames);
  g_hudBoxes.clear();
```
Insert before `g_hudBoxes.clear();`: for side in {0,1}: `want = side == 0 ? -64.f : 64.f;` `const int km = gpuscale::MoveRuns(g_hudBoxes.data(),
static_cast<int>(g_hudBoxes.size()), runs, 16, 512.f, want);` `gpuscale::KeptRunsUpdate(g_movedRuns[side], runs, km, g_frames);`
(env HP2_HUD_NOMOVERUNS=1: skip the two calls - a static const bool, like the other HP2_* switches).
3) Lines 2373-2386 now (inside HudEdges):
```cpp
  if (gpuscale::InKeptRun(box, g_keptRuns.box, g_keptRuns.n)) return;  // (part of a centred string)
  const std::uint64_t sx0 = st.scissor & 0x7FF, sx1 = (st.scissor >> 16) & 0x7FF;
  // ... (2 comment lines)
  const bool general = sx0 <= 64 && sx1 >= 447;
  // ... (2 comment lines)
  float d;
  if (!general) {
    d = gpuscale::HudEdgeShift(static_cast<float>(sx0), static_cast<float>(sx1 + 1), 512.f);
  } else {
    d = gpuscale::HudEdgeShift(xa, xb, 512.f);
  }
  if (d == 0.f) return;
```
Change only the `float d;` block: `float d;` then
`if (general && gpuscale::InMovedRun(box, g_movedRuns[0].box, g_movedRuns[0].n)) d = -64.f;`
`else if (general && gpuscale::InMovedRun(box, g_movedRuns[1].box, g_movedRuns[1].n)) d = 64.f;`
`else if (!general) d = ...(as now); else d = ...(as now);`. The scissor code after it stays (it already handles d = +-64).
The InKeptRun line stays first (a kept run wins).

### LOCAL TASK A3 - tests: native/tests/test_gs_scale.cpp, new TEST after line 159 (imitate `centred_message_glyphs_form_a_kept_run`, line 129)
`TEST(side_string_reaching_the_dead_zone_moves_whole)`, using gpuscale::HudBox:
- L[16]: `L[i] = {84.f + i * 7.5f, 90.f + i * 7.5f, 352.f, 366.f}` (84..202.5; glyph 0 centre 87 -> -64, glyph 15 centre 199.5 -> 0).
  `CHECK(gpuscale::MoveRuns(L, 16, out, 4, 512.f, -64.f) == 1)`; `CHECK(out[0].x0 == 84.f && out[0].x1 == 202.5f && out[0].y0 == 352.f && out[0].y1 == 366.f)`;
  `CHECK(gpuscale::MoveRuns(L, 16, out2, 4, 512.f, 64.f) == 0)`; `CHECK(gpuscale::KeepRuns(L, 16, out2, 4, 512.f) == 0)`;
  `CHECK(gpuscale::InMovedRun(L[15], out, 1))`; `CHECK(!gpuscale::InMovedRun(HudBox{84.f, 90.f, 372.f, 386.f}, out, 1))` (next row);
  `CHECK(!gpuscale::InMovedRun(HudBox{100.f, 200.f, 352.f, 366.f}, out, 1))` (not glyph-sized).
- R[16]: `R[i] = {310.f + i * 7.5f, 316.f + i * 7.5f, 352.f, 366.f}` (310..428.5): `MoveRuns(R,16,out,4,512.f,64.f) == 1`, `MoveRuns(R,16,out,4,512.f,-64.f) == 0`.
- 6 glyphs `{70.f + i * 11.f, 80.f + i * 11.f, 150.f, 170.f}` (all move alike): `MoveRuns(..., -64.f) == 0`.
- the 18 centred glyphs of line 133 (`{110.f + i * 15.f, 122.f + i * 15.f, 150.f, 175.f}`): `MoveRuns` == 0 for -64 and for +64.
Validate: `pwsh tools/build.ps1 -Preset dev` (all pass); visual: a long song title in a race moves whole with its panel.

## (b) Track Select / Car Select: items and text past the band are drawn in the 16:9 sides
Evidence: 22-10-35/22-10-41 (Track Select): the track carousel ends with its arrow at px 2030..2075 (col 406..415), then black to 2240,
then three more thumbnails at px 2240..2560 (cols 448..512) - items the game keeps off screen (hidden by the 4:3 screen edge), out of line
with the carousel (gap). The LOCKED popup's text "Complete Championship Event 1 to" runs past the panel's edge (2240) to px 2560; same on
Car Select 22-10-22 ("...Even" cut by the frame). Race Results 22-09-10: a column of "0" at px 2530..2560 (cols 506..512), same kind.
Cause (code): FrontEndClip (gs_gpu.cpp:2280) clips front-end primitives at column 447. The front end's usual scissor is 64..575 (run log:
337,500 of 452,382 "fe:" primitives; the rest are 0..512 clears), which passes `sx0 62..66 && sx1 >= 448`. The exemption
`IsRightSlideIn` (gs_scale.h:199, commit f3d2d0f, meant for row bars/panels 220..320 wide sliding in) accepts ANY primitive with
xa >= 100, xb > 448.5, width <= 320, height 4..60 - a 22-column thumbnail at 452..474 or a 12-column glyph at 440..452 qualifies, so it is
left unclipped (scissor to 511). UiAnchor does not take them first (xb > 456: no group, UiAnchorMode None).
Inference, not yet logged on Track Select itself: the "cut" first thumbnail at px 2240 is consistent with the game's own black fade
mask ending at col 448. Confirm with an HP2_HUD_LOG_ALL capture ("fe:" lines with x >= 448, scis 64..575).

### LOCAL TASK B1 - gs_scale.h lines 196-201 (IsRightSlideIn)
Current code:
```cpp
// A right slide-in of the front end (a panel or row bar up to 320 columns wide and 4..60 high, coming from the right and resting
// at 447): while any part is past the band's edge (448.5: a row bar resting at 448..456 neither pops its clip on and off) it
// enters from the frame's real right edge instead of being clipped at 447.
inline bool IsRightSlideIn(float xa, float xb, float ya, float yb) {
  return xa >= 100.f && xb > 448.5f && xb <= 560.f && xb - xa <= 320.f && yb - ya <= 60.f && yb - ya >= 4.f;
}
```
Required: add `&& xb - xa >= 64.f` (a panel/row bar is at least 64 columns wide; glyphs <= 40 and carousel thumbnails ~22-30 are not
slide-ins and stay clipped at 447, as the 4:3 screen edge hid them). Extend the comment: "(64 columns at least: text glyphs and the
Track Select carousel's thumbnails past the band are not slide-ins)". Nothing else changes.
Tests (test_gs_scale.cpp, extend `right_slide_in_is_unclipped_from_the_band_edge_on`, line 327; the 5 existing CHECKs must still pass):
`CHECK(!gpuscale::IsRightSlideIn(452.f, 474.f, 378.f, 400.f));` (carousel thumbnail past the band)
`CHECK(!gpuscale::IsRightSlideIn(440.f, 452.f, 233.f, 248.f));` (LOCKED text glyph across the edge)
`CHECK(gpuscale::IsRightSlideIn(380.f, 452.f, 100.f, 130.f));` (72 wide: still a bar)
`CHECK(!gpuscale::IsRightSlideIn(400.f, 452.f, 100.f, 130.f));` (52 wide)
Validate: build dev + tests; visually Main Menu/World Racing row slide-ins still enter from the right edge (f3d2d0f behaviour), Track
Select shows nothing right of px 2240 except edge strips, LOCKED text cut at the panel edge.

## Open item (not specified: needs a capture first)
Track Select: the blueprint grid and the track picture stop at the band (sides plain black) while the red rule at row 112 runs to
the left edge; the main menu mirrors its grid to the edges (FeGrid). Either this screen's grid layer fails FeGrid's gate (xa 62..66,
xb 440..456, rows 0..448, z <= 0.05, n <= 6, clamp/size via FeMirrorLayer, g_feBgPhase) or it is drawn after the picture. Capture: copy
the owner's saves\mc0 into the test fixture (his card reaches Track Select via World Racing / Hot Pursuit -> Quick Race), run
native-test with HP2_HUD_LOG_ALL=1, grep "fe:.*y 0.0..448" and "grid:" lines on that screen. Not related to 4de0674.
Out of scope: Race Results "Tot | al NFS Points" split (corner-group box holds part of the string, gs_gpu.cpp:2194).
