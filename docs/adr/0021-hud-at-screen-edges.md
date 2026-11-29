# ADR 0021 - Race HUD at the screen's edges (16:9)

## Context
The 16:9 patch (ADR 0015) squeezes the race HUD's positions and sizes by 0.75 around the centre of the 512-column frame, so
at 16:9 the HUD floats 64 columns (12.5 %) away from each side of the screen. At 4:3 the physical distance to the edge is
smaller.

## Decision
The GPU renderer moves the HUD's quads out horizontally by the squeeze's margin D = frame width / 8 = 64 columns
(`gpuscale::HudEdgeShift`, gs_scale.h; `HudEdges` in gs_gpu.cpp). Setting "HUD at screen edges" (default On, `hud_edges` in
hp2native.ini, `HP2_HUD_EDGES=0/1`), 16:9 pictures only; 4:3 modes are untouched.

- **Which prims:** frame FBW 8, depth mask set (ZBUF.ZMSK = 1: the HUD does not write depth, the 3D world does; the HUD is
  still depth-tested, so "no Z test" does not tell), not a render target, and every vertex at the far end of the depth
  range (Z >= 0.99 of 2^32; the HUD is drawn at Z = 0xFFFFFFFF-ish, GEQUAL). This holds for any shape: rectangles, the
  minimap's rotated track and rival markers, the tachometer's needle. The 3D world that does not write depth either (smoke,
  skid marks, glass) has the Z of its place in the scene (measured <= 0.004). Q, prim type and alpha registers do not tell
  (3D billboards have constant Q too). An earlier version only moved sprites and right-angled rectangle halves, so rotated
  pieces stayed behind.
- **Which side:** the quad's centre. Left of column 180: -D. Right of column 330: +D. In between (the rear-view mirror, its
  frame and rev bar; 187..325) and quads spanning the zone or lying outside the squeezed band [64, 448]: no move, so the mirror
  and strings are never split. Only vertex X changes (UVs and glyph growth, ADR notes of 763b303, are unaffected); the
  scissor of a moved quad is widened by D (the game clips the HUD to the squeezed band).
- **Race signal (no guest variable needed):** within the last 250-500 ms the frame had 20+ depth-writing, depth-tested (GEQUAL),
  textured prims with a scissor starting at column < 8 reaching outside the band (the 3D world; the front end's backdrop is
  scissored from column 64), a mirror blit, and no quad covering the whole band (the pause menu's dimming, which keeps the 3D
  picture and shows the logo at the top left). The signal holds for 600 ms after it last held (the sun filling the view
  must not make the HUD jump back into the squeezed band).

## Consequences
Heuristic: a new HUD element placed inside 180..330 does not move. Elements centred in the dead zone stay squeezed.

## Addendum: the game's letterbox (setting "Letterbox to screen edges (16:9)", HP2_LETTERBOX_WIDE)
The pre-race camera and the countdown (and the Starting Grid screen) draw black bars over a complete 3D picture: two 64x64-textured
quads (x 64..467, rows 0..83 and 364..447) and an 8-row edge strip at each, all at the far end of depth with ZMSK 1, in a 512-column
frame. Revision 2026-11-29: the first version dropped them in a 16:9 picture (setting "Remove letterbox"); the owner prefers the
cinematic bars. In a 16:9 picture with the setting on (default) `gpu::Letterbox` still recognises exactly those primitives, but now
`ExtendToEdges` moves their band-edge vertices (x <= 70, x >= 440) to columns 0 and 512 and widens the scissor to the whole frame,
so the bars run to both screen edges. With the setting off they stay as wide as the 4:3 band. The old setting key `no_letterbox`
and the variable `HP2_NO_LETTERBOX` are gone (`letterbox_wide`, `HP2_LETTERBOX_WIDE=0|1`); the default is on either way.

## Addendum: menu screens, centred messages, soft HUD text (2026-11-29)
- The pause menu, its sub-pages and the Starting Grid draw their text and bars at the far end of depth in the 512-column frame, so
  the HUD discriminator took them for race HUD and sent the pieces right of column 330 (option values, "Cancel", the pulsing
  copy of the selected line) to the right edge and those left of 180 to the left, splitting words. These screens draw a
  full-height flat panel over the squeezed band (x ~64..448, >= 150 rows: `gpuscale::IsBandPanel`); the race HUD has none.
  Once one is drawn, nothing is moved for that frame and the next 3 presents, and the panel itself is stretched to the whole
  frame (no 4:3 stripe in a 16:9 picture).
- Strings of centred text in a race ("You took 7th place"): glyph-sized HUD primitives of a frame are joined into runs (same
  row, gaps <= 10 columns, >= 3 members); a run whose box as a whole would not move (centred) keeps all of its glyphs in the next
  frame (`gpuscale::KeepRuns`, `InKeptRun`), so wide messages are not split by the per-glyph rule. The mirror's frame and the
  HUD's bars are not glyph-sized and never join. (Unverified in a live race: no position change occurred in the scripted runs.)
- HUD sharp bilinear: the blend at texel boundaries is `HP2_HUD_SOFT` output pixels wide (default 3; 1 was the old, blocky
  look at 8x), so scaled text edges are rounded instead of stair-stepped.
- `HP2_HUD_LOG=<file>` writes every primitive wider than 250 columns (diagnostic).

## Addendum 2 (2026-11-29): menu screens anchored to the 16:9 frame (`UiAnchor`)
The game lays its 2D screens out in the squeezed band (columns 64..448, menu panels reach 454). On a menu screen over the 3D
picture (the pause menu and its pages, the quit confirmation, the Starting Grid: told by the band panel of the previous addendum,
`UiFrameNow`) each flat element is placed from its own 4:3 box (`gpuscale::UiAnchorMode`, pure, unit-tested; sprites and the
triangle halves of axis-aligned quads): a quad touching the band's left and/or right edge runs on to the frame's edge on that
side (panel, header bar, red rule, row stripes, bottom line); a small element in a corner (the NFS logo, "next" / "Help"
prompts) moves out by the 64-column margin to the same corner of the frame; everything else (centred titles, lists, option
values, text inside panels) stays, so panels keep their inner margins and centred content stays centred. The decision uses
only the element's own box, so every frame gives the same answer (no per-frame state, no flicker; a panel that slides in
across the band edge would snap, none was seen). Gated by the existing "HUD at screen edges" setting (16:9 only).
Evidence (before: 4:3 `HP2_ASPECT=1`, `.cache/native/test/2026-11-29 083713`; after 16:9: `2026-11-29 083540`, pause `shot_78.5`,
quit confirmation `shot_85`, Starting Grid `shot_9`; options page `2026-11-29 083333/shot_84.png`).
Not covered, on purpose: the front-end's blueprint screens (main menu, Quick Race lists, loading, car select...). They are 4:3
artwork inside the band with the matched side bars of ADR 0019, whose content measurement clamps anything drawn past the band
(a first try that moved their corner texts and logo cut them off at the band edge). Anchoring those needs the side-bar
logic to follow the moved elements: open. `HP2_HUD_LOG=<file>` also logs every anchored element (`ui:` lines, mode 1 stretch,
2 extend left, 3 extend right, 4 shift left, 5 shift right).
