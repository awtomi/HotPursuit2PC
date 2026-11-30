# ADR 0025 - Scale display and memory budgets

## Context
The launcher currently shows only the internal resolution scale (e.g., "4x") but not the HD texture pack scale, which defaults to 4x independently. Users cannot see or adjust these scales separately, leading to confusion about texture quality. Additionally, VRAM and RAM budgets are fixed at launch with no user control, and an upload-failure accounting bug causes memory drift.

## Decision
- **Display both scales**: Show internal resolution (e.g., "4x") and HD texture scale (e.g., "8x") separately on the home screen. The HD scale is derived from the prepared cache's `MainScale()` or "off" if no pack exists.
- **Memory budget controls**:
  - Add `[textures] hd_scale` (2/4/8) and `[memory]` keys for VRAM (`hd_vram_mb`) and RAM caches (`ram_cache_mb`), with Auto defaults.
  - Clamp budgets using `hw_budget.h` functions: `ResolveHdBudget()` and `ResolveRamCaches()`, respecting hardware limits (8x HD scale also needs a dGPU with >= 6 GiB, Direct3D 11 and free disk).
- **Bug fix**: Move `g_hdBytes += hd.bytes` after the `CreateTexture2D` success check in `gs_gpu.cpp:832-843`. Track failed uploads in `g_hdFailed` to avoid re-decoding.
- **UI changes**:
  - Textures page adds ‹ › option rows for HD Scale (greyed if hardware unsupported), Video Memory, and RAM Caches with Auto values shown.
  - Presets write memory keys; Ultra uses "largest choice" allowed on the PC.
  - Confirmation dialog for `--upgrade` when changing HD scale.

## Consequences
- Users can now see and adjust scales/memory budgets, improving control over texture quality and performance.
- Budgets are clamped to safe values based on hardware (8x HD scale needs >= 6 GiB of video memory).
- Upload-failure bug fixed prevents memory drift from failed textures.
- Disk space requirements increase with higher HD scales (e.g., 17 GB for 8x vs. 4.36 GB for 4x).

## Measurements (2026-11-30)
- Estimates from docs research (launcher-scale-memory): render targets 96 MB at 4x, 384 MB at 8x, 1.5 GiB at 16x (`TargetsEstimate`); a 512x512 texture at 8x is 4096^2, 22 MB as BC7 (85 MB RGBA8); first upload about 10 ms (4x: 2.56 ms).
- Game run (2026-11-30, 8x, 16 GB card): native.log `memory: HD budget 6078 MB (setting 0, max 11612), RAM caches 512/256 MB (setting 0)`; `[status] draw_scale=8` written to hp2native.ini. Not measured yet: an 8x pack, the `hd_vram_mb` setting and the env override in a run.

## Tests Added
- `test_hw_budget.cpp`: `TargetsEstimate`, `HdVramMax`, `ResolveHdBudget`, `ResolveRamCaches`, `AutoMipSkip`, `LargestChoice`, Ultra preset flags.
- `test_tex_cache.cpp`: `Status.byScale` and `MainScale()`.
- Launcher `--selftest` screens `textures-memory` and `textures-memory-lowvram`.
