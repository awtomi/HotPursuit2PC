# ADR 0020 — Live 16x internal resolution, fit guard and fallback

- **Status:** Accepted (2026-11-28)
- **Depends on:** ADR 0014 (GPU renderer), ADR 0013 (presenter)

## Decision

- **16x is a live choice** (Internal resolution: 1x, 2x, 3x, 4x, 6x, 8x, 16x; ini `resolution=6`, `HP2_RES=6`,
  `HP2_GPU_SCALE=16`). The default stays 4x, and the launcher's recommendation per screen is unchanged.
- **Fit guard** (`gs_scale.h`, unit test `test_gs_scale`): a target is (fbw x 64) x 1024 GS pixels times the scale and a
  Direct3D 11 texture side is at most 16384 pixels (8192 on feature level 10; inclusive). The scale is the same for
  every target (they sample each other), so when a target does not fit (fbw 64 is 4096 wide: 4x fits exactly, 8x and 16x
  do not) every target is recreated at the largest listed scale that fits. A failed allocation (target, or depth
  buffer through the next frame's `SetScale`) steps down the list the same way; at 1x a target that cannot be made draws
  nothing instead of using a null texture. A failed texture, render-target view, shader view or depth view all count as
  a failed allocation (any failed HRESULT, E_OUTOFMEMORY included; `gpuscale::Allocated`).
- **The cap is session-wide on purpose.** One target that is too wide (or one allocation that fails) lowers the scale
  for every target for the rest of the session, until the player changes the Internal resolution setting (which tries
  the new choice in full again). The scale must be the same for all targets (they sample each other), and raising it
  again mid-session would mean recreating everything just as a heavy scene returns.
- **The fallback is always logged.** `gpu::TakeScaleNotes()` hands over the notes (cleared on read) and `main.cpp`
  writes each once to `native.log` as `gpu: 16x does not fit (fbw 64: 65536 px wide), using 4x`, every refresh and
  whether or not the perf lines are on. The perf line keeps only `scale Nx`.
- **Launcher gate:** the launcher asks DXGI for the dedicated video memory of the adapter the game uses (the default,
  first adapter, the same one `D3D11CreateDevice(nullptr, ...)` picks). Under 6 GiB, "Extreme (16x)" is shown greyed
  and cannot be chosen, with the reason "needs 6 GB video memory". An ini that already holds 16x is kept and shown as
  is; the game's allocation fallback above handles the shortfall.
- **Upload into targets** (`Uploaded`) scales the CPU copy in bands of about 64 MB (and repeats each scaled row with
  `memcpy`) instead of one NxN array (a 640x448 upload at 16x would be about 290 MB).
- **Present downsample:** up to 8 times the window the box filter is the same code as before (up to 4 x 4 bilinear taps;
  a bilinear tap covers 2 texels, so 4 taps cover a ratio of 8). Above 8 (16x on a window smaller than 1280 wide) it takes
  ceil(ratio / 2) taps per axis, up to 8 x 8, so the footprint stays covered instead of aliasing.
- **Memory:** targets keep their fixed 1024 GS rows (they are created before their final height is known, so a smaller
  height is not safe; 16 x 1024 = 16384 fits exactly). A colour target is 4 bytes per pixel and a depth buffer 4 more:
  at 16x a 640-wide target is 10240 x 16384 = 640 MiB colour plus 640 MiB depth. A race with the usual ten targets
  (two of them 512 wide, ~1 GiB each pair at 16x, plus eight smaller ones) needs about 4 GiB of video memory at 16x,
  about a quarter of that at 8x. Cards without it fall back through the allocation check, or page into system memory.

## Why not live 32x / 64x

The visible 640x448 colour plus depth is about 590 MB at 16x, 2.3 GB at 32x and 9.4 GB at 64x, before the full 1024-row
targets and the self-sampling copies; the pixel work is 16x, 64x and 256x that of 4x. Beyond 16384 pixels a live picture
would have to be rendered in tiles, replaying each frame per tile with render-to-texture feedback between tiles
(targets sample each other), which the renderer does not support. A possible later option: a **tiled screenshot of one
frozen frame** (replay that frame per tile, offline, no frame-rate demand).
