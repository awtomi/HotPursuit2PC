# ADR 0046: heavy dust at half internal resolution (on by default)

Status: implemented, on by default (the owner's decision, 2026-12-23); the player can turn it off.

## Context
With the car stuck, dust covers the screen with 130 to 180 layers of one alpha-blended batch. At 8x that batch alone takes 32 to
38 ms of GPU time (about 70 Gpix/s): the frame is limited by fill, whatever else is optimised. The owner wants 8x to stay.

## Decision
The runtime draws such a batch at half the internal resolution per side and lays it over the untouched full picture. Everything
else is drawn at the chosen scale. It is on unless `[graphics] lowres_dust=0` in hp2native.ini or `HP2_LOWRES_DUST=0` (the
environment wins over the ini). The player changes it in the F1 menu (Performance > Low-resolution dust, applied at once) or in
the launcher's Performance page; an existing explicit 0 is kept. The PlayStation 2 Native Edition profile draws at 1x, where no
batch qualifies.

- Qualifies: scale 4x or more (even), blend (Cs - Cd) * As + Cd, no depth write, no AFAIL second pass, 32-bit frame, RGB all
  written, not sampling a target, and more than 8 layers of its scissor rectangle (`lowres::kMinLayers` in `gs_lowres.h`;
  `HP2_LOWRES_DUST_LAYERS`). It was 30 until 2026-12-23: batches of 10 to 27 layers (wheel dust) still overran the frame.
- Passes (`gs_gpu.cpp`): depth shrunk keeping the nearest sample of each 2x2; background shrunk to the 2x2 average; the batch drawn
  over it with the same shader and constants while the alpha channel collects T, the share of the background still visible;
  composite `out = low + T * (full - lowBackground)`, bilinear. Where nothing was drawn the pixel comes out unchanged.

## Dust is never replaced by an HD copy
The two dust sheets (texture hashes `F2CF26028A5E2E6C`, 256x256, and `42023A0B4E5F21BD`, 128x128, sixteen puffs each) are kept
at the game's own texels whatever the HD setting (`texpack::KeepOriginal`). They are recognised by their texels, not by how they
are drawn, so light and heavy dust, every track and a pack made earlier are covered alike; a search of the disc's textures for
puff sheets found these two. With a 4x copy a dust run had about 310 frames over 33 ms
(8x, automatic resolution off), with the original about 70. Measured on the finished build, six runs with HD textures: 3 to 16
(old build the same day: 320); four runs without: 0. What is left with HD comes mostly at the dust's onset, where the GPU falls
behind with the HD road textures.

- Triangles whose three vertex alphas are 0 are left out of this pass (about one in ten of the dust's), when the pixel's alpha
  follows the vertex's (modulate, or no texture alpha). With this blend they add nothing, and the pass writes neither depth nor
  the frame's alpha, so the picture is the same; the full-size path draws them. `HP2_LOWRES_DUST_SKIP=0` draws them here too.

## Consequences
- The picture changes: dust edges against nearer objects are softer or blockier, and the cloud's rounding differs slightly.
- The batch does not write the frame's alpha. The perf line counts later readers of it in the same refresh (blends with Ad, the
  target sampled as a texture, read-backs).

## Test
`HP2_LOWRES_DUST_WINDOWS="100-120,130-150"` switches it on inside those game seconds (from the main menu), for pictures of one scene
with it off and on.
