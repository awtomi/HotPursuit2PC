# Text sharpness: game menus and launcher (inspection, 2026-11-30)

HEAD 26c4f6d, release exe SHA-256 4B90A21532DE… (copied by native-test.ps1, hash checked), HP2_RES 5 (8x), 16:9, no texture
pack loaded (native.log has no pack lines). Output 3840x2160. Runs: `.cache\native\test\2026-11-30 163640` (A: front end to
Challenge/car select/Help/Transmission), `…163859` (B: title with PRESS START at shot_133, Main Menu, Hot Pursuit, Help,
Challenge), earlier `…154543` (Starting Grid 141, race HUD 152, Pause 171-179). Crops and metric scripts:
`.cache\research\text-sharpness\` (crop.ps1, edge.ps1, ewidth.ps1, launcher-en/, launcher-es/). Options/Audio/Display and
Memory Card were not reached in the two runs allowed (the down presses fell into a screen transition); they use the same
front-end font path as Main Menu (UiAnchor, game's bilinear), so they inherit its verdict.

## Finding: two filters for the same 1x fonts

The reference PRESS START is the game's own TEX1.MMAG=1 bilinear magnification (~4.8 output px per 1x texel at 8x->4K).
Luma across its left edge: `106 91 62 37 12 0` - one even ramp. Main-menu items (UiAnchor path, z < 0.99, never reach
HudEdges) are identical: `108 86 61 37 9 0`. Everything that HudEdges classes as HUD (frame width 512, far Z, depth mask)
instead gets `kHudSharpBit` (gs_gpu.cpp:2316) -> shader "sharp bilinear" (gs_gpu.cpp:194-197): nearest inside a texel and a
blend only `hd.w` = HP2_HUD_SOFT = 3 *internal* pixels wide (gs_gpu.cpp:1262-1263). Pause row: `9 35 58 | 64 68 | 100 143 171`
- a plateau inside every texel and two short ramps. On diagonals that is a staircase: the left edge of the italic "P" of
PAUSE moves 0.1-0.4 px per row and then jumps 1.9-2.6 px every 8-10 rows (edge.ps1); PRESS START's "P" advances
0.2-0.6 px every row (max jump 0.6). This is the owner's "letters too pixelated".

Second defect: the blend width is fixed in internal pixels, so its share of a texel shrinks as the scale grows: 3 px is 75 %
of a texel at 4x, 37 % at 8x, 19 % at 16x. The higher the owner's quality setting, the blockier the HUD and pause text.

| Screen | Status | Evidence (under .cache\native\test\) | Cause | Fix |
|---|---|---|---|---|
| Title / PRESS START, © line | approved (reference) | 163859\shot_133 (b133_ps.png) | game bilinear, not HUD | none |
| Main Menu, Hot Pursuit, Challenge, car select, Transmission | approved (= reference filter) | 163859\shot_142/148/174, 163640\shot_171 | game bilinear via UiAnchor | none |
| Options + Audio/Display, Memory Card notice | approved by path (not captured) | - | same UiAnchor path | none |
| Loading (logo + LOADING bar) | approved | 163640\shot_108, 154543\shot_139 | game bilinear | none |
| Help box (front end) | needs fix | 163640\shot_152 (a152_help.png) | band panel -> HudEdges -> kHudSharpBit | P1 |
| Starting Grid | needs fix | 154543\shot_141 (g141.png) | band panel -> sharp bit | P1 |
| Pause + its pages | needs fix (filter only; geometry of the approved extension untouched) | 154543\shot_179 (p179.png) | sharp bit, 3 px blend at 8x | P1 |
| Race HUD (Lap, times, position) | needs fix | 154543\shot_152 (h152.png) | sharp blend not scale-relative | P2 |
| HD-pack fonts | not tested (no pack) | - | hd.x > 0 takes HdSample, ignores hd.w | none |
| Launcher, all 27 `--screenshot` screens en/es + F1 overlay | approved | .cache\research\text-sharpness\launcher-*\ | see below | none |

No UV/half-texel bleed, CLUT halo or atlas-cell slivers were seen on any front-end glyph at 8x (Limits + glyph grow work);
no off-centre glyphs either. One cosmetic HUD detail: a dark rectangle corner above "Lap" (h152.png) is the glyph's own
outline texels, also present in the 1x picture - not a filter bug.

## Patch spec

### P1 - menu screens use the title's bilinear (gs_gpu.cpp:2316)
```cpp
-  if (sharp) st.scissor |= kHudSharpBit;  // (every HUD primitive, moved or not: sharp bilinear magnification, HP2_HUD_SHARP=0 off)
+  // (race HUD only: a menu screen - pause and its pages, Starting Grid, Help - keeps the game's plain bilinear, the title's
+  // PRESS START look; HP2_MENU_SHARP=1 brings the sharp filter back there)
+  static const bool menuSharp = std::getenv("HP2_MENU_SHARP") != nullptr;
+  if (sharp && (menuSharp || !UiFrameNow())) st.scissor |= kHudSharpBit;
```
UiFrameNow() (gs_gpu.cpp:1740) is already declared above HudEdges and is true for g_screenPause, a band panel in the last
3 presents (set at :2142 and :2321) and the front end. The first primitives of the very first pause frame (before its
panel) may still get the bit: one frame, invisible. kHudSharpBit stays honoured by StripScissor (gs_scale.h:214). No
change to positions, ExtendToEdges or UiAnchor: the approved pause extension (c855785) only changes texture filtering.

### P2 - HUD sharp blend scale-relative (gs_gpu.cpp:1262-1263)
```cpp
-      c.hd[3] = (st.scissor & kHudSharpBit) ? soft : 0.0f;
+      // (soft is tuned at 4x: the same share of a texel at every internal scale - a fixed 3 internal pixels left 37 % of a
+      // texel blended at 8x and 19 % at 16x, the HUD's letters turning blockier the higher the quality)
+      c.hd[3] = (st.scissor & kHudSharpBit) ? std::max(1.0f, soft * static_cast<float>(g_scale) / 4.0f) : 0.0f;
```
MakeKey/KeyMemo already key on the scale, so the constant follows a scale change. 4x identical; 2x/1x get 1.5/1 px
(the same texel share; if 1x must stay byte-identical use `g_scale >= 4 ? soft * g_scale / 4 : soft`). Owner A/B before landing: today `HP2_HUD_SOFT=6` at 8x
equals P2; `HP2_HUD_SHARP=0` previews plain bilinear everywhere (if the owner prefers it for the race HUD too, drop P2 and
make HP2_HUD_SHARP default 0 instead).

### Tests
native/tests/test_gs_scale.cpp has no shader coverage; add none for P1/P2 (GPU state). `pwsh tools/build.ps1 -Preset dev`
must stay green.

## Validation
1. Build dev (all tests), then one `tools/native-test.ps1` run (fresh exe, hash check, no HotPursuit2Native* running), title
   + race + pause as in 154543 (`HP2_PRESS` start on title, race, `start@X` pause, `-ShotAt` 133-equivalent, race, pause).
2. Metric (`.cache\research\text-sharpness\edge.ps1 <bmp> x0 x1 y0 y1`) on the italic left edge of PAUSE's "P"
   (4K window x 1318-1370, y 490-580 in shot_179 coordinates): today max per-row jump inside one edge 1.9-2.6 px with
   plateaus; pass = every jump <= 0.8 px (PRESS START reference <= 0.6). Row dump across a stem (as above) must show one
   monotone ramp with no interior plateau (no `58 64 68`-type step).
3. Regression: PRESS START crop and Main Menu crop byte-identical in edge profile to 163859\shot_133/142 (paths untouched);
   pause/Starting Grid geometry identical to `.cache\showcase\v0.4.2-regress\3-pause-16x-sheet.png` (only edges soften).
4. P2: race HUD "Lap" at 8x: interior plateau <= 25 % of a texel (~1.2 px at 4K) and same look as a 4x run scaled up.

## Launcher (no fix needed)
27 screens x en/es rendered with `--screenshot` (copies of release HotPursuit2Launcher.exe with a local hp2native.ini
`language=0/1`). Body text: GDI+ TextRenderingHintAntiAliasGridFit (main.cpp:1590/1637) - crisp grey-scale AA, no
fringes. Menu lettering: hp2style::Outlined (hp2_style.cpp:107-126) fills a GraphicsPath, so the text hint is irrelevant;
SmoothingModeAntiAlias + PixelOffsetModeHalf give clean edges with the round-join black pen. ZoomText (main.cpp:268-298)
scales the same path through the Graphics transform (vector, re-rasterised each frame): the focused 1.10x "Memoria de
vídeo" row has the same edge quality as unzoomed rows (L_zoom.png). Scale & Memory section (textures-memory, es) fully
legible, no ellipsis. The F1 overlay renders vectors at window size (overlay.cpp:364-382), not upscaled. Cosmetic only:
the "g" descender of the Settings title meets the red rule in launcher and overlay (design, not sharpness).

## A1 result 2026-12-07
`HP2_RES` 0..5 = 1x, 2x, 3x, 4x, 6x, 8x. Measured vertical stems (menu 'l' of Ultimate, 'L' of Lap) at 1x/4x/6x/8x in 16:9 and 4:3:
- Max edge jump 0.25 internal px (HUD 16:9 8x) = 0.03 px at 1x equivalent; 0 steps > 0.5 px per row.
- Item 4 (1.9-2.6 px) NOT reproduced in game-frame dumps (maybe window-output postprocess, or curved/diagonal glyphs, not measured).
- Constant edge offset between 1x and >= 4x: 0.2 px (1x units).
- The stem thickens ~0.4 px (1x) in the 4:3 HUD (hint: glyph grow, gs_gpu.cpp:1787-1830).
- Grid-scene samples are invalid (the text animates).
- A2 (gs_gpu.cpp changes) therefore NOT applied.
- Repro scripts: .cache/scratch/ui4k/a1 (run.ps1, measure.py).
