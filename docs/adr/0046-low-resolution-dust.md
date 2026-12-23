# ADR 0046: heavy dust at half internal resolution (optional)

Status: implemented, off by default, pending the owner's judgement of the picture.

## Context
With the car stuck, dust covers the screen with 130 to 180 layers of one alpha-blended batch. At 8x that batch alone takes 32 to
38 ms of GPU time (about 70 Gpix/s): the frame is limited by fill, whatever else is optimised. The owner wants 8x to stay.

## Decision
`[graphics] lowres_dust=1` in hp2native.ini (or `HP2_LOWRES_DUST=1`) draws such a batch at half the internal resolution per side and
lays it over the untouched full picture. Everything else is drawn at the chosen scale. Off unless set.

- Qualifies: scale 4x or more (even), blend (Cs - Cd) * As + Cd, no depth write, no AFAIL second pass, 32-bit frame, RGB all
  written, not sampling a target, and more than 30 layers of its scissor rectangle (`gs_lowres.h`; `HP2_LOWRES_DUST_LAYERS`).
- Passes (`gs_gpu.cpp`): depth shrunk keeping the nearest sample of each 2x2; background shrunk to the 2x2 average; the batch drawn
  over it with the same shader and constants while the alpha channel collects T, the share of the background still visible;
  composite `out = low + T * (full - lowBackground)`, bilinear. Where nothing was drawn the pixel comes out unchanged.

## Consequences
- The picture changes: dust edges against nearer objects are softer or blockier, and the cloud's rounding differs slightly.
- The batch does not write the frame's alpha. The perf line counts later readers of it in the same refresh (blends with Ad, the
  target sampled as a texture, read-backs).

## Test
`HP2_LOWRES_DUST_WINDOWS="100-120,130-150"` switches it on inside those game seconds (from the main menu), for pictures of one scene
with it off and on.
