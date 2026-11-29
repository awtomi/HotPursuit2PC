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

## Addendum 3 (2026-11-29): the front end (blueprint screens) anchored too
`UiAnchor` now also runs on front-end screens (told by 10 or more band-clipped, non-HUD quads in a drawn frame, kept for 3 drawn
frames: `FeActive`; a "drawn frame" is a present that followed drawing, the display's repeated presents do not count). What
changed against addendum 2:
- **Side bars follow.** With the front end anchored the content *is* the band by construction, so `ReadBars` feeds the side-bar
  state the area (columns 1/8..7/8) instead of the measurement (`gpu::FrontEndAnchored`), which the anchored strips reaching the
  frame's edge would have turned into "full picture, no bars". `PSBars` keeps the picture where it shows something past the band
  (`over`, softly keyed on its brightness) so a logo or text moved into the bar area is not painted over; the matched-edge bars
  and the flat-edge colour (ADR 0019) fill the rest. A front-end element the game draws past the band that was not anchored
  (loading leftovers, the glow copy of the selected line, slide-ins from the right) is clipped to the band (`FrontEndClip`),
  which is what the old bar clamp did.
- **Corner groups.** Logo, now-playing banner ("Fever for the Flava / Hot Action Cop / EA GAMES TRAX"), Help / next prompts: the
  small elements of a frame are joined into groups (`gpuscale::UiCornerGroups`, same row, gaps <= 10 columns); a group in a corner
  of the band moves out by 64 columns as a whole (previously per element: a text line split in two). Groups come from the
  previous drawn frames and stay 8 drawn frames (the game draws some elements every other frame); a group is matched with a
  dilated box (32 columns) so a slide-in, which moves between frames, keeps its decision; an element wholly left of the band in a
  corner row counts too, so the banner slides in from the real screen edge on the same path as before, shifted by 64.
- **Strips instead of stretching.** An element touching the band's edge (header bar, rule, row stripe, panel) is kept as it is
  and a strip is added beside it out to the frame's edge, mapped from its own geometry with the texture coordinate held on the
  edge texel column (`QueueStrip`): a first version that continued the coordinates showed the neighbouring atlas texels (the
  NFS logo grew a garbled copy of itself). A strip is made only where the texture is flat across x there (`EdgeUniform`: the edge
  column equals the one 6 texels inside it, row by row, tolerance 64 for textures up to 128 wide, 40 above): vertical gradients and
  fills extend, pictures, logos and art with a bevel at the edge stay as the game drew them (the "Main Menu" header bar, the
  track photo, the logo). Pause and options pages extend to the screen edge; most blueprint headers do not.
- Diagnostics: `HP2_HUD_LOG_ALL=1` with `HP2_HUD_LOG=<file>` (`fe:`, `ui:`, `group:`, `off:`, `edge:` lines), and
  `HP2_UI_NOEXTEND`, `HP2_UI_NOGROUPS`, `HP2_UI_NOCLIP` switch the three parts off one by one.
Evidence (16:9 unless noted, `.cache/native/test/`): main menu / World Racing / loading `2026-11-29 112855`; banner slide-in sequence
`2026-11-29 112519` (shots 0.30..1.95); options `2026-11-29 114035` (4:3 baseline `2026-11-29 114044`); title screen with the
banner and PRESS START strip `2026-11-29 113959`; pause, options page, Starting Grid, countdown and race `2026-11-29 114102`.
Not verified: car select / garage and results screens (no scripted path reached them), a position-change message, the main-menu
items' slide from the right (they are clipped at the band edge, not from the frame's edge).
