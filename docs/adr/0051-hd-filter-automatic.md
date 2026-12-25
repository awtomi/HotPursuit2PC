# ADR 0051 - The HD filter is chosen by itself: the GPU's sampler for the 3D world from 6x (amends 0023)

## Context
Races at 8x with an HD texture pack had about 50 frames over 33 ms per race. The cause was the GPU cost of the shader's HD filter
(`HdSample`, ADR 0023): every 3D mesh asked for 16 taps along the long axis of the pixel's footprint, each a manual bilinear of
4 loads on up to two mip levels. The GPU's own sampler (`hd_filter = 1`, L10) does not have those frames, but it was a setting
for weak GPUs only, and it gave meshes only `16 / scale` anisotropy (2x at 8x).

## Decision
- `hd_filter` has three states. No key in hp2native.ini (the game never writes it): automatic. `0`: the shader's filter. `1`: the
  GPU's sampler. `HP2_HD_FILTER` wins over the ini, as before; `-1` means automatic.
- Automatic uses the GPU's sampler only when all of these hold: the draw scale is 6x or more; the primitive is a triangle with mip
  levels; the texture does not use a region wrap; every vertex is below the far end of depth (Z < 0.99, `IsHudFarZ`); and it is not
  a front-end menu draw, i.e. not (q exactly 1 on every vertex and the front end's depth buffer, ZBUF base 0x100 as PSMZ16S,
  `IsFrontEndDepth`) (`AsksForQ`, `HdTapsForFrontEnd`). Everything else is sampled as before. q is read only when the depth buffer is the
  front end's, in a function of its own that is not inlined into the per-primitive path: GS set-up measured as before (report).
  An earlier form that checked inside that path cost about 0.3 ms per refresh (8x replay).
- MaxAnisotropy of those meshes is 16, the same figure the shader used, under `hd_filter = 1` too (it was `16 / scale`).
- The asphalt LOD bias is unchanged.

## Why these choices (measured 2026-12-24, report `.cache/compare-nfshp2/49-hd-filter-fix.md`)
- **The kind of texture coordinate does not separate the interface from the 3D world.** The game draws its HUD, text and menus
  with STQ coordinates too. A tinted build showed it: the first version of this change sent the HUD to the GPU's sampler.
- **Menu correction.** The committed second version tested depth only, on the premise that HUD and menus are drawn at Z >= 0.99.
  That holds for the race HUD and the pause menu, not for the front-end menus: their Z is 0x100 or 0xFFE600..0xFFFE00 (about
  1/256 and below), so their art and text had moved to the GPU's sampler (up to 43 levels of difference at 8x). A log of every
  qualifying draw (menus, races on tracks 11 and 13, police, pause, results, options) showed: menu art and text have q exactly 1
  on every vertex; 3D meshes have q = 1 / distance (0.007 to about 1100), also the car in Select Car.
- **q = 1 alone is not enough, and Z does not help.** The race's mirror frame and its particles (dirt, sparks, smoke) have q = 1
  too; the mirror frame's Z (0xFFFF00) is a menu layer's, and particles span that range. ZBUF separates them: every front-end
  q = 1 draw uses a PSMZ16S buffer at base 0x100, no race q = 1 draw does (PSMZ24 at 0x100, or PSMZ16S at 0x1AE in the mirror
  view). A first form of this rule without ZBUF moved the mirror frame and particles back to the shader and was dropped.
- Depth is still needed: the HUD's map is tilted (q 0.0036 to 0.0074) at Z = 0.999999.
- **Anisotropy 16.** At 8x the 3D world is magnified almost everywhere. With the GPU's sampler, 4, 8 and 16 gave the same picture
  to the third decimal; 2 differed slightly on the far road and the guard rail; mip level 0 alone gave the same picture as the full
  chain. So the figure is not a cost or quality lever here; 16 keeps what the shader asked for where a footprint does exceed a
  texel.
- The mipmapped sampler does not use the shader's premultiplied-alpha weighting (ADR 0024). On the captured views (grass, foliage,
  trees, guard rail) no fringe was found.

## Result (track 11 race, live, 8x, 6 runs each)
Old filter 35 to 72 frames over 33 ms per race (one further run, disturbed from outside, 664); automatic 0 in all six, maximum
30 ms, apart from the autopilot's own frame. Full race with result screens: 96 to 4; result screens 55.8 to 59.9 fps. Track 13:
194 and 78 to 20 and 2, so a heavy event can still drop frames there. At 4x the captured frames are byte-identical to before; at
6x the differences are about 1.5 times those at 8x, not visible in the side-by-side crop of the far road.

## Consequences
- The picture of the 3D world changes by a fraction of a grey level on average; HUD, text, the pause menu and the art of the menus
  are the same. 3D scenes shown inside menus (the car in Select Car, the scene behind the pause menu and behind the result tables,
  and what shows through their translucent panels) are filtered like the race.
- Alpha-tested edges differ by a few pixels, so the game's depth read-back for the sun glare reads slightly different values: a
  replay recorded with the other filter (ADR 0050) reports a RAM difference from the race start, as a change of internal
  resolution does. Loop counter, times, seeds and all cars stay equal.
- Below 6x nothing changes. A GPU that is too slow at 4x can still set `hd_filter = 1`.
