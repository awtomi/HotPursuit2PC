# ADR 0051 - The HD filter is chosen by itself: the GPU's sampler for the 3D world from 6x (amends 0023)

## Context
Races at 8x with an HD texture pack had about 50 frames over 33 ms per race. The cause was the GPU cost of the shader's HD filter
(`HdSample`, ADR 0023): every 3D mesh asked for 16 taps along the long axis of the pixel's footprint, each a manual bilinear of
4 loads on up to two mip levels. The GPU's own sampler (`hd_filter = 1`, L10) does not have those frames, but it was a setting
for weak GPUs only, and it gave meshes only `16 / scale` anisotropy (2x at 8x).

## Decision
- `hd_filter` has three states. No key in hp2native.ini (the game never writes it): automatic. `0`: the shader's filter. `1`: the
  GPU's sampler. `HP2_HD_FILTER` wins over the ini, as before; `-1` means automatic.
- Automatic uses the GPU's sampler only when all of these hold: the draw scale is 6x or more; the draw is a triangle with mip
  levels; a vertex is below the far end of depth (the 3D world; the HUD and the menus are drawn at Z >= 0.99, `IsHudFarZ`); the
  texture does not use a region wrap. Everything else is sampled as before.
- MaxAnisotropy of those meshes is 16, the same figure the shader used, under `hd_filter = 1` too (it was `16 / scale`).
- The asphalt LOD bias is unchanged.

## Why these choices (measured 2026-12-24, report `.cache/compare-nfshp2/49-hd-filter-fix.md`)
- **Depth, not texture coordinates, separates the 3D world from the HUD.** The game draws its HUD, text and pause menu with STQ
  coordinates too. A tinted build showed it: the first version of this change sent them to the GPU's sampler.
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
- The picture of the 3D world changes by a fraction of a grey level on average; HUD, text and pause menu are the same.
- Alpha-tested edges differ by a few pixels, so the game's depth read-back for the sun glare reads slightly different values: a
  replay recorded with the other filter (ADR 0050) reports a RAM difference from the race start, as a change of internal
  resolution does. Loop counter, times, seeds and all cars stay equal.
- Below 6x nothing changes. A GPU that is too slow at 4x can still set `hd_filter = 1`.
