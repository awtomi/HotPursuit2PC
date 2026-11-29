# ADR 0023 - Anisotropic texture filtering and a soft smoke edge

## Context
Ground and road looked blurry with a texture pack. The shader samples textures by hand (`T.Load`): game textures at level 0
only (the game's MIPTBP/MXL/K are not decoded), pack textures (ADR 0018) through `HdSample`, which chose its mip level from
the LONGER side of the pixel's footprint. A road at a grazing angle has a long, thin footprint, so that level is far too
coarse across the thin side: the surface smears into the distance. Near the camera the softness is the source resolution
(magnification), which only a better pack fixes.
Smoke and dust: texture alpha up to 4/128 counts as transparent when blending (the haze cut, to stop stacked square outlines);
the step left a hard contour at the particle's edge that shows at high resolution.

## Decision
- `HdSample` is anisotropic: the level follows the SHORT side of the footprint and up to N taps along the long side cover the
  rest (`gpuscale::AnisoPlan` is the same rule in C++, tested). Setting "Anisotropic filtering" Off / 2x / 4x / 8x / 16x,
  default 16x (`anisotropic` in hp2native.ini, `HP2_ANISO=0..4`), F1 menu and launcher, six languages. Off reproduces the old
  filter exactly. Only texture-pack textures have mip levels, so only they change; flat 2D quads and the HUD are unaffected
  (their footprint is round).
- The haze cut becomes a ramp: alpha <= 4 is still 0, 4..12 ramps in (`t.a * saturate((t.a - 4) / 8)`), so the edge of a
  particle has no step. The blend rounding bias and the other flicker fixes are untouched.

## Not done
Mip chains for game textures (needs MIPTBP decoding; the game's own K bias would also make roads softer, not sharper).

## Update 2026-11-29: the haze ramp is removed
The ramp ran on the filtered texel before the vertex-alpha modulation. On the GS a texel alpha of 4 under a vertex alpha of 128
still blends floor((Cs-Cd)*4/128), which is not zero against a bright sky or road, so the cut shrank the puffs and left a hard
contour at 12. On HD pack replacements it also acted on the upscaled alpha, whose ringing in 4..12 showed as blotchy rings.
Now the cut (when enabled) acts on the final alpha after modulation, only when it is <= 3/128, and never on HD-sampled textures
(`hd.x == 0`). Default is off (exact GS blend plus the floor bias). `HP2_SMOKE_HAZE=3` cuts everywhere, `=2` only on the right
half (A/B), `=1` or unset is off.
