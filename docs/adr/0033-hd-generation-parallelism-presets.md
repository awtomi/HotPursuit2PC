# ADR 0033: HD texture generation parallelism and hardware-usage presets

Status: accepted (v0.5.0). Builds on ADR 0026.

## Context
Generating HD textures from the disc was slow on strong PCs because the stages worked one texture at a time, and players had no way to
trade speed for heat, noise or a free machine.

## Decision
- The `hp2-texup` pipeline is parallel (CPU worker pool; Real-ESRGAN gets batches of textures sized by a video-memory budget,
  `ToolEstimateBytes`, every group holds at least one item). Every texture is made on its own and written under its own name, so the
  post-tool pipeline is deterministic: the same bytes whatever the usage and thread count (`--threads N` overrides).
- **Hardware Usage** (`native/src/hd_gen_usage.h`, `[textures] hd_gen_usage`, `--usage`, launcher dropdown): Maximum (90%), High (75%),
  Balanced (60%, default), Moderate (45%), Low (30%), Background (15%). Each is a pure function of core count and video memory: CPU
  threads, VRAM budget per batch (1 GiB is left for Windows), Real-ESRGAN `-j load:proc:save`, tile `-t`, and process priority
  (normal, below normal, idle).
- Tile policy (measured 2026-12-01, realesrgan-ncnn-vulkan, realesrgan-x4plus, -s 4 -j 1:2:2, synthetic RGBA textures with gradients,
  hard edges and alpha): an explicit `-t` changes the output. 256x256 vs `-t 0`: `-t 256` differs in 975,447 bytes (max 38), `-t 128`
  in 1,448,664 (max 93), `-t 96` max 58, `-t 160` max 104 (alpha too); 512x512: every explicit tile differs, max 161 including
  alpha. `-t 200` was bit-identical to `-t 0` on this GPU (the tool's automatic choice) but that depends on the card. Decision: all six
  presets use `-t 0`; hardware load is controlled only by `-j load:proc:save`, the VRAM-sized batches, CPU threads and the Windows
  priority class, so the generated textures are the same whatever the preset. Unit test `test_hd_gen_usage` enforces `tile == 0`.
  Caveat: `ToolEstimateBytes` with tile 0 counts the whole texture, a safe over-estimate.

## Consequences
Presets are unit-tested as pure functions. The launcher shows the resulting threads and VRAM budget under the dropdown. Changing the
preset does not regenerate existing textures.
