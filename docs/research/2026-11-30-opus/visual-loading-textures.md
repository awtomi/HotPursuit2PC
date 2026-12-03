# Loading-screen 16:9 edges + "strange textures" in the owner's capture (Opus investigation, 2026-11-30)
Base: main db55921. Investigation only; Sonnet implements. One test run: `.cache\native\test\2026-11-30 115521`
(FastBoot, cross every 4 s, HP2_HUD_LOG + HP2_SCREEN_LOG; HUD log kept in the investigator's scratchpad only).

## Task 1 - Loading screen side extension
### Evidence
- HP2_SCREEN_LOG: the race loading screen has an empty screen name (`""`, cur 00000000) at game s 46.2-47.4 and from 50.2
  (menu reached at 40.1). Title is `"Title Screen"`.
- HUD log, every loading frame (clock 2800, 2801 ...), in order:
  1. `ui: mode 0 x 0..512 y 0..448 tex 0` - the frame is cleared black edge to edge (as on the title);
  2. `ui: mode 1 x 64..448 y 261..283 tex 1` (x2) - the bar with "Loading" (scissor 64..447), glyphs at y 263..283;
  3. `ui: mode 1 x 64..448 y 75..259 tex 1` (x2) - a big picture across the whole band, rows 75..259, scissor 64..575.
- That is the Press Start layout exactly (gs_scale.h:225 `TitleBandPicture`: x0<=64.5, x1>=447.5, height 100..220,
  texture >=256x256), but the title branch in `UiAnchor` is gated on the screen name:
  gs_gpu.cpp:2178-2180 `g_screenHash == kTitle`. On the loading screen the branch is skipped, the next line
  (gs_gpu.cpp:2191, `!EdgeStripAllowed` for a >=256x256 picture) returns with no strip, `g_gridSeen` is never set, so the
  ADR 0019 matched side bars (blurred mirror) are drawn beside a black band: the "not integrated" bars. The 261..283 bar
  already gets its strips through the generic Stretch path (same as on the title).
- Press Start and Loading therefore differ only in this gate; no CLUT/gradient/blend difference is involved.

### Patch spec (gs_gpu.cpp only, ~4 lines)
At gs_gpu.cpp:2178-2180 replace the gate:
```cpp
  static const std::uint32_t kTitle = screenstate::Hash("Title Screen");
  static const std::uint32_t kNoScreen = screenstate::Hash("");  // the race loading screen: no front-end screen is current
  static const bool noTitle = std::getenv("HP2_UI_NOTITLE") != nullptr;  // (title/loading picture as before: side bars beside it)
  static const bool noLoading = std::getenv("HP2_UI_NOLOADING") != nullptr;  // (loading screen only, as before)
  const bool bandScreen = g_screenHash == kTitle || (!noLoading && g_screenHash == kNoScreen);
  const bool title = !noTitle && m == UiMode::Stretch && tex.pix && bandScreen && gpuscale::TitleBandPicture(xa, xb, ya, yb, tex.w, tex.h);
```
Keep lines 2181-2190 unchanged (EdgeUniform on both edges, two QueueStrip, scissor 64..447, `g_gridSeen`). Add inside the
`if (title)` block, before `QueueStrip`, one HudLogFile line: `"title-band: screen %08x tex %ux%u cl %.1f cr %.1f"`.
Why it cannot regress Press Start / pause: Title Screen takes the identical path (gate is an OR). Pause has its own name
("Pause Menu"/pages), its panel is a band panel (`m == None`, gs_gpu.cpp:2166) and no >=256x256 picture spans 64..448 at
rows 75..259; the race HUD/mirror/Starting Grid backgrounds are GPU targets (`tex.target` returns at :2122). If the loading
picture's edge columns are not flat, `EdgeUniform` fails and the old behaviour (side bars) stays - fail-safe.
Comment at gs_scale.h:218-224 (TitleBandPicture): add "also the race loading screen (same layout, no screen name)".

### Validation
- `pwsh tools/build.ps1 -Preset dev` (all tests). Add to native/tests/test_gs_scale.cpp: TitleBandPicture(64,448,75,259,512,256)
  true; (64,448,261,283,128,32) false (bar); (64,448,0,448,512,512) false (grid layer).
- One run: native-test.ps1 `-Until 52 -FastBoot -Press "cross@2-2.3,cross@6-6.3,..."` (as above) `-ShotAt "6.5,7,10.5,11"`
  (shot times count from the menu) with `HP2_HUD_LOG`: expect `title-band:` lines on loading frames and shots where the
  sides are the frame's black, picture + bar rules continuing to the edges (seam metric <3/255 per row at GS 446..450 cols,
  as v041-verification.md). Regression shots: title (no FastBoot, ShotAt 18) and pause (L1 start@100, shot 110) identical
  to `.cache\showcase\v0.4.2-regress\2-title-after.png` / `3-pause-16x-sheet.png`.

## Task 2 - Strange textures (owner capture `downloaded build\screenshots\Hot Pursuit 2 2026-11-30 11-15-45.png`, race; also 11-15-57 pause, 11-15-17 Starting Grid)
### Diagnosis
1. **Sky seam (the defect):** a vertical, slightly slanted discontinuity in the clouds at screen x 2214..2232 (of 2560),
   rows 0..700 (column-difference peak 574 vs ~100 around it); also visible in the 11-15-57 pause shot. Not a band edge
   (slanted, varies with row): it is the u-wrap of the repeating sky texture `5A5C4DC6A8D4CD51-512x256` (dumped at 11:15:08,
   replaced by `textures\replace\5A5C4DC6A8D4CD51-512x256.png`, 2048x1024, 2026-11-28). Measured per row (RGB sum):
   original wrap step (col 0 vs col 511) 16.6 vs inner step 16.0 - seamless; HD replacement wrap step 21.4 vs inner step
   2.6 - an 8x jump. The upscaler (Real-ESRGAN via hp2-texup, texup_main.cpp:226-285) pads edges by clamping, so a
   tiling texture's HD copy no longer tiles. Edge brightness is equal (left 134/136 vs right 138), so it is detail, not tone.
   Not BC7 (bc7.cpp modes 5/6 checked: bit layout and anchor handling correct; blocks never straddle the wrap) and not the
   decoded-texture cache or CLUT. Every tiling replacement in the pack is exposed to the same seam (roads, rock, grass).
2. **Starting Grid blocky rectangles (11-15-17):** the background is the game's own blurred copy of the 3D frame; log at the
   time: `not rendered: texture 15913/14 512x512 from GPU-drawn memory` (PSMT4 view of target memory, sampled from stale CPU
   GS memory). The same blockiness is in `.cache\showcase\v0.4.0\06-starting-grid.png`: pre-existing, not from the BC7 cache;
   out of scope here (separate target-reinterpretation work).
3. Observation from the test run (not owner's): `.cache\native\test\2026-11-30 115521\shot_34.png` shows the race sky black
   for a moment (canyon track, 13 s into the race). Unverified; worth a follow-up run with HP2_TEX_TRACE.

### Patch spec - make HD copies of tiling textures tile again
A. texture_pack.cpp (next to RestoreHiddenColour, :480) + texture_pack.h (:87) - new
`bool SeamlessWrap(Image& img, const std::uint32_t* original);` (original = w x h at 1x, img = level 0 at img.scale):
- Per axis (x, then y): over all rows (cols), mean RGB |o[0]-o[n-1]| = W0 and mean of |o[0]-o[1]|,|o[n-2]-o[n-1]| = I0
  (original, n = w or h); same on the HD image = Wh, Ih. Original tiles when `W0 <= 1.5f*I0 + 4`; HD broken when
  `Wh > 2*Ih + 4` (sky: 21.4 > 9.2 yes; 4805DA mountains: 8.4 > 10.4 no).
- Fix that axis: k = min(2*scale, N/8) texels; per row, m = (h[0]+h[N-1])/2 per channel (R,G,B,A); for i in 0..k-1,
  f = 1 - i/k: h[i] += (m - h0)*f, h[N-1-i] += (m - hN)*f (h0/hN = the original edge values, read before writing), round,
  clamp 0..255 (alpha 0..128 GS range, keep alpha unchanged if both edges' alpha equal). Return true if any axis changed.
- Call sites: texture_pack.cpp:205 block (after RestoreHiddenColour, with a Note "edges made to tile again"), and
  tex_cache_build.cpp:94 (`if (texpack::SeamlessWrap(img, original.data())) flags |= kRestored;` or a new flag bit).
- tex_cache.cpp:185-190 (unchecked prepared entries checked at runtime on their own-size level): if the original tiles on an
  axis and `own` (decoded 1x level) has wrap step > 2*inner + 4, `return Use::Png;` (the PNG path applies the fix).
- tex_cache.h:29 `kEncoderVersion = 2` so the owner's hd-pack.hp2tc is rebuilt (Prepare Textures, ~1 min); note in ADR 0024.
B. (follow-up, new packs) texup_main.cpp:231-232: for inputs that tile (same W0/I0 test), write the ESRGAN input wrap-padded
   by 16 px per side and crop 64 px (4x) from the result at :258-281. Optional; A already fixes existing packs.

### Validation
- test_texture_pack.cpp: 16x8 tiling gradient original + 64x32 "HD" whose last column is offset by 60: SeamlessWrap true,
  afterwards wrap step <= 2*inner+4, interior (cols k..N-k) unchanged; non-tiling original: returns false, image untouched.
- test_tex_cache.cpp: kEncoderVersion bump rejects an old header (existing test pattern).
- Offline check on a copy of the owner's pack (never the install): `hp2-texup --prebuild <copy> --check` then a race on a
  sky track; seam metric at the old seam column < 3x the neighbouring column difference. Dev tests 16/16.
