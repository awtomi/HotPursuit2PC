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
- Caveat: an explicit `-t` tile (High and lighter) may change Real-ESRGAN's own output slightly at tile borders compared with its
  automatic tiling (Maximum uses `-t 0`). That is the tool's behaviour, not ours; only what happens after the tool is guaranteed
  deterministic.

## Consequences
Presets are unit-tested as pure functions. The launcher shows the resulting threads and VRAM budget under the dropdown. Changing the
preset does not regenerate existing textures.
