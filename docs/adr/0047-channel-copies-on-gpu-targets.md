# ADR 0047: channel copies through 16-bit views, on the GPU's targets

Status: accepted.

## Context
On an arrest the game shows a black-and-white camera picture of the running scene. It makes it in two steps every frame:

1. The green of the finished frame is copied into the alpha of the other frame buffer. Both 32-bit buffers are addressed as PSMCT16,
   one page (64 x 64) at a time, four strips of 8 x 64 per page: columns 0-7 of a 16-pixel block hold the low halves (R, G) of the
   32-bit pixels, columns 8-15 the high halves (B, A). FBMSK is 0x7FFF. 128 pages, 512 sprites.
2. That buffer is drawn over the frame as PSMT8H (index = alpha) through a grey palette. The scan line layer and the text follow.

Two things were wrong:

- Both renderers applied FBMSK to the raw 16-bit value. The register masks an 8-8-8-8 pixel, of which a 16-bit buffer keeps the upper
  5-5-5-1 bits: 0x7FFF leaves bits 9-15 (seven bits of alpha), not bit 15 alone. The software picture was black and white silhouettes.
  Another copy of the game uses 0x3FFF, which by this rule leaves exactly the alpha byte.
- The D3D11 renderer made one 16-bit target per page (256 targets, 518 MB at 8x) and read colours back about 130 times per frame.

## Decision
- `colorpack::FrameMask` converts the mask; both renderers use it.
- `channel_copy.h` recognises a sprite that copies whole strips of a PSMCT16 page onto whole strips. In a 32-bit page such a strip is a
  rectangle of 64 x 8 pixels, so `gpu::CopyChannel` does the copy between the 32-bit targets, at internal resolution, in the ordinary
  batches. Anything that does not match exactly (blend, scale, clipped strip, a byte masked in part, PSMCT16S) is drawn as before.
- A PSMT8H texture that is a 32-bit target is sampled from the target: the shader looks its alpha up in the palette
  (`IsIndexedTarget`). If a newer target lies over part of it, or it has too few rows, the read-back of ADR 0043 is used as before.
- The rule is about registers, not about the screen: nothing asks whether the player was arrested. The one exception is placement at
  16:9: a frame whose whole picture came from a target through a palette is neither race HUD nor menu (`RecodedFrame`), so its text
  keeps the game's places and its scan line layer fills the frame.

## Consequences
- During the arrest: no target per page, and at most one read-back per frame (a PSMT8 texture that wraps past the end of GS memory).
- The lowest alpha bit is written too, where the mask keeps it: at most one step of 255.
- The runtime still skips the game's race fog; its copies are of the same kind (mask 0x3FFF) but blend, and are not covered here.

## Test
`test_channel_copy` (rule, mask) and `test_gs_channelcopy` (the two steps above: GPU at 1x and 8x against the software GS).
