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

## Addendum: the game's letterbox (setting "Remove letterbox (16:9)", HP2_NO_LETTERBOX)
The pre-race camera and the countdown (and the Starting Grid screen) draw black bars over a complete 3D picture: two 64x64-textured
quads (x 64..467, rows 0..83 and 364..447) and an 8-row edge strip at each, all at the far end of depth with ZMSK 1, in a 512-column
frame, so the HUD discriminator above would also see them. In a 16:9 picture with the setting on (default) `gpu::Letterbox`
drops exactly those primitives before the HUD pass; the 3D underneath covers the whole frame (checked in shots, no stale rows).
4:3 keeps the bars. Not covered: replays and any other bar-like effect (not checked).
