# Launcher: scale display, HD texture scale above 4x, VRAM/RAM budgets (task 5, base db55921)
Investigation only (no source edited, no game run). Implementation brief for Sonnet; every claim has a file:line.

## 1. What "the scale" is today (two independent factors)
| Factor | Where | Values / default | Shown in launcher today |
|---|---|---|---|
| **Internal resolution** (render targets x N) | `overlay.cpp:33` (7 choices), `overlay.h:11` (default idx 3 = 4x), `gs_scale.h:11` `kScales{1,2,3,4,6,8,16}`, ini `[graphics] resolution`, env `HP2_RES` 0..6 (`overlay.cpp:105`) | 1x..16x; 16x greyed < 6 GiB VRAM (`launcher main.cpp:284-287`) | Home status cell `main.cpp:754` ("Quality (4x) · 60 fps · 16:9"), Settings row `main.cpp:879` |
| Runtime-lowered scale | auto_resolution step-down (`gs.h:67-72`, `main.cpp:525`), fit fallback `g_cap` (`gs_gpu.cpp:360-364,1587-1616`, ADR 0020: 16x on fbw 64 -> 4x) | `DrawScale()` (`gs.h:71`) | **not shown** (launcher cannot know) |
| **HD texture pack scale** (replacement PNG = N x game texture) | Made by `hp2-texup` with **hard-coded `--scale 4`** (`launcher/src/tasks.cpp:659`); engine accepts 1/2/4/8/16 (`texture_pack.cpp:416-421` `ReplacementScale`), stored per entry in the BC7 cache (`tex_cache.h:59` `IndexEntry::scale`), sent to the shader as `hd[0]` (`gs_gpu.cpp:837`) | 4x for every launcher-made pack; texup allows 2/4/8, 8 only with Lanczos (`texup_main.cpp:106-107`) | **not shown** (`PaintTextures` counts only, `main.cpp:1142-1148`) |
So the "4x" the owner sees is the internal resolution; the HD pack is *also* 4x, by coincidence of defaults. Both must be shown.

## 2. Current memory values
- **L3 HD VRAM budget**: `hw::HdVramBudget` (`hw_budget.h:37-41`): dGPU >= 1 GiB -> 38 % of DedicatedVideoMemory (8 GB card = 3.0 GB, 4 GB = 1.5 GB); iGPU -> shared/4 clamped 256 MB..1 GiB. Read once in `HdBudget()` (`gs_gpu.cpp:856-874`); `HP2_HD_BUDGET_MB=n` overrides (0 = unlimited). Eviction LRU to 90 %, 3 frames protected (`hw_budget.h:47-60`, `gs_gpu.cpp:879-895`). Reported in perf line (`gs_gpu.cpp:2753`, evicted count) and stutter.log VRAM line (`gs_gpu.cpp:2487-2535`).
- **L4 RAM caches**: `hw::RamCacheBudgets` (`hw_budget.h:28-33`): 128/64 MB (<= 4.5 GB RAM), 256/128 (<= 8.5 GB), 512/256 above. Used at static init `gs.cpp:1182-1187` (`kTexBudget`, `g_contentCache`); `HP2_FIXED_CACHES` forces 512/256. No ini key.
- **Pack RAM**: no RAM tier: decoded `texpack::Image` lives only until upload; an evicted replacement is re-read from the BC7 cache/PNG (`gs_gpu.cpp:876-878`); the OS file cache covers re-reads. Mip skip `[textures] mip_skip` 0..3 (`texture_pack.cpp:53,123-124`).
- Launcher hardware read: `ReadVideoMemory` (`main.cpp:314-339`) has DedicatedVideoMemory, RAM, cores, FL; **not** SharedSystemMemory.

## 3. Evidence for the limits
- Thrashing today: stutter-cache.md:32-38 — 16x race uses 4.5-5.0 GB of a 15.2 GB budget, pack 450-550 MB, RAM caches give 0.0-0.3 ms decodes/refresh: **raising budgets does not cure current stalls** (they are not cache misses). lowend-plan.md:18,29: one route = 197-199 replacements = 521-541 MB RGBA8 (~2.7 MB each). BC7 is 1 B/texel (ADR 0024:22) -> ~135 MB/route at 4x. So 4x packs never exceed the Auto budget on a >= 2 GB card; the controls matter for (a) 8x packs, (b) PNG path without prepared cache, (c) iGPUs (256 MB..1 GiB).
- Targets: ADR 0020:35-37 race ~4 GiB at 16x, 1/4 per halving; after stutter-cache sizing ~1.5 GB at 16x (stutter-cache.md:52). Estimate `T(s) = 1.5 GiB * s^2/256` (8x 384 MB, 4x 96 MB).
- Texture dims: PS2 textures <= 1024 per side (TW/TH 2^10). D3D11 limit 16384 FL11 / 8192 FL10 (`gs_scale.h:13`, `TextureLimit()` `gs_gpu.cpp:598`).
- Costs per 512x512 texture (the owner's pack: 784 of 1509 are 2048^2 at 4x, ADR 0024:6): 4x = 2048^2 BC7 5.6 MB w/ mips; **8x** = 4096^2 22 MB BC7 / 85 MB RGBA8; **16x** = 8192^2 85 MB BC7 / 341 MB RGBA8. Upload (ADR 0024:52) 4x worst 2.56 ms -> 8x ~10 ms (one frame at 60 fps, first use only) -> 16x ~40 ms (visible hitch every first use). Disk: cache 4.36 GB at 4x (ADR 0024:48) -> ~17 GB at 8x -> ~70 GB at 16x; build 58 s -> ~4 min (8x). PNG path 100-300 ms/texture (ADR 0024:7) -> 0.4-1.2 s at 8x.
- 6x/3x are **impossible** without a redesign: `ReplacementScale` power-of-two only, `BuildMips` halves `k>>=1` (`texture_pack.cpp:428`), mip skip shifts the scale (`:514`, `tex_cache.cpp:198`).
- Detail gain: a texture finer than the target is sampled at a lower mip; 8x textures only add detail at internal res >= 8x (closer surfaces at 6x).
**Safe max HD scale = 8x**, only with: prepared cache up to date (BC7), FL 11, dGPU >= 6 GiB (same gate as Extreme), >= 20 GB free disk. 16x: rejected (disk, 40 ms uploads, 1024-side textures hit 16384 exactly).

## 4. Bug found (fix with this task)
`gs_gpu.cpp:832-843`: `g_hdBytes += hd.bytes` happens **before** the `!hd.srv` check, and a failed `CreateTexture2D` (e.g. side > `TextureLimit()`, or out of memory) is not remembered, so the texture is re-decoded on every use and the budget drifts up. Fix: before creating, `if (img->w > TextureLimit() || img->h > TextureLimit())` -> `img` mip-skip until it fits (`texpack::DropTopLevels`-like, or reject); move `g_hdBytes += hd.bytes` after the srv check; on failure insert hash into `std::unordered_set<u64> g_hdFailed` checked at the top of `Replace` (`:807`).

## 5. Engine spec (pure rules in hw_budget.h, all clamping in one place)
Add to `hw_budget.h` after line 41:
```cpp
// Render targets + depth of a race at internal scale s (ADR 0020, stutter-cache: ~1.5 GiB at 16x after sizing by use).
inline std::uint64_t TargetsEstimate(int s) { return std::max<std::uint64_t>(64 * kMiB, 1536 * kMiB * static_cast<std::uint64_t>(s * s) / 256); }
// Largest HD budget the player may ask for: dGPU 75 % of its memory minus the targets; iGPU half the shared memory, <= 2 GiB.
inline std::uint64_t HdVramMax(std::uint64_t dedicated, std::uint64_t shared, bool integrated, int scale) {
  if (!integrated && dedicated >= kGiB) { const std::uint64_t room = dedicated / 4 * 3, t = TargetsEstimate(scale);
    return std::max<std::uint64_t>(256 * kMiB, room > t ? room - t : 0); }
  return std::clamp<std::uint64_t>(shared / 2, 256 * kMiB, 2 * kGiB);
}
// requestedMiB 0 = Auto (HdVramBudget); otherwise clamped to [256 MiB, max(Auto, HdVramMax)].
inline std::uint64_t ResolveHdBudget(std::uint64_t requestedMiB, std::uint64_t dedicated, std::uint64_t shared, bool integrated, int scale) {
  const std::uint64_t a = HdVramBudget(dedicated, shared, integrated);
  return requestedMiB ? std::clamp(requestedMiB * kMiB, 256 * kMiB, std::max(a, HdVramMax(dedicated, shared, integrated, scale))) : a;
}
// requestedMiB 0 = Auto (RamCacheBudgets); else texCache = request clamped to [128 MiB, max(Auto, RAM/8)], content = half.
inline CacheBudgets ResolveRamCaches(std::uint64_t requestedMiB, std::uint64_t ramBytes) {
  const CacheBudgets a = RamCacheBudgets(ramBytes);
  if (!requestedMiB) return a;
  const std::uint64_t cap = std::max(a.texCache, ramBytes ? ramBytes / 8 : 512 * kMiB);
  const std::uint64_t t = std::clamp(requestedMiB * kMiB, 128 * kMiB, cap);
  return {t, t / 2};
}
// Levels a replacement of hdScale loses when drawn at drawScale: finer than the target is never seen (with the player's skip).
inline unsigned AutoMipSkip(unsigned wanted, std::uint32_t hdScale, int drawScale) {
  unsigned k = 0; while (drawScale > 0 && (hdScale >> (k + 1)) >= static_cast<std::uint32_t>(drawScale)) ++k;
  return EffectiveMipSkip(std::max(wanted, k), hdScale);
}
```
Also extend `PresetValues` (`hw_budget.h:71-79`) with `int hdVramMb, ramCacheMb;` (0 = Auto). `PresetFor`: Minimum..High `0,0`; Ultra `-1,-1` = "largest choice allowed on this PC" (launcher resolves with `LargestChoice` below).
```cpp
constexpr int kVramChoicesMb[] = {0, 1024, 2048, 4096}, kRamChoicesMb[] = {0, 512, 1024, 2048};  // 0 Auto
inline int LargestChoice(const int* c, int n, std::uint64_t maxBytes) { for (int i = n - 1; i > 0; --i) if (static_cast<std::uint64_t>(c[i]) * kMiB <= maxBytes) return c[i]; return 0; }
```
Engine plumbing (precedence: env > ini > Auto):
1. `overlay.cpp:70`: move `IniPath()` out of the anonymous namespace; declare `std::wstring IniPath();` in `overlay.h` (namespace ui).
2. `gs.cpp:1182-1184` RamBudgets(): `HP2_FIXED_CACHES` -> `RamCacheBudgets(0)`; else `u64 mb = HP2_RAM_CACHE_MB ? atoll : GetPrivateProfileIntW(L"memory", L"ram_cache_mb", 0, ui::IniPath())`; `return hw::ResolveRamCaches(mb, hw::InstalledRam())`. (Static init: GetPrivateProfileIntW and GetModuleFileNameW are safe there.)
3. `gs_gpu.cpp:857-871` HdBudget(): keep `HP2_HD_BUDGET_MB` first (0 = unlimited, unchanged); else `mb = GetPrivateProfileIntW(L"memory", L"hd_vram_mb", 0, ui::IniPath())`; `return hw::ResolveHdBudget(mb, dedicated, shared, dedicated < hw::kGiB, std::max(1, g_wanted))` (`g_wanted` `:364` is set before the first EvictHd).
4. `texture_pack.cpp:168,210`: replace `hw::EffectiveMipSkip(g_mipSkip, scale)` by `hw::AutoMipSkip(g_mipSkip, scale, g_drawScaleAtLoad)` where `g_drawScaleAtLoad = gpuscale::kScales[settings.resolution]`, set in texpack init (`:121-125`) from `[graphics] resolution`; `[textures] mip_skip_auto=0` / `HP2_TEX_MIPSKIP_AUTO=0` turns it off. Effect: an 8x pack at 4x internal res costs 4x VRAM, not 16x.
5. Status for the launcher: from the once-per-second guard (`main.cpp:525` area) write `[status] draw_scale=<DrawScale()>` and `hd_evicted=<g_hdEvicted>` via WritePrivateProfileStringW **only when the value changed** (expose `u64 gpu::HdEvicted()`).
6. Log once at start in native.log: `memory: HD budget X MB (setting Y, max Z), RAM caches A/B MB (setting C)`.

## 6. hp2-texup / cache spec
- `texup_main.cpp:106`: allow `scale == 8` with esrgan/auto: model at 4x, then `texup::Upscale(rgb, w*4, h*4, 2, Lanczos)`; alpha `Upscale(..., 8, Bilinear)` (`:281-283` block; keep `Half` for 2).
- New `--upgrade`: a file in `replace\` whose PNG IHDR scale (`ReplacementScale`) is lower than `--scale` is remade; the old file is **moved** to `textures\archive\<k>x\` (outside `replace\`, never deleted; project rule). Hand-made files are upgraded too: launcher asks first (armed-confirm pattern `g.armed`).
- `tex_cache.h:104` Status: add `std::uint32_t byScale[5]` (1,2,4,8,16) filled in `Check` (`tex_cache.cpp:220` loop over `r.entries()`), plus `int MainScale() const` (the most common).
- `tasks.cpp:650,659`: `StartTexturePack(..., unsigned scale, bool upgrade)`; args `--scale <scale>` (+ `--upgrade`).

## 7. Launcher UI spec (hp2style: steel rows `st::Row`, amber focus bar, orange `Section`, diamond = recommended)
- **Home** `main.cpp:754`: cell text `F(L"Internal resolution {0}x  ·  {1} fps  ·  {2}")`; new cell below (y += 36): `HD textures {0}x  ·  video memory {1}` (scale = `g.texCache.MainScale()` or "off" if `replace=0`/no pack; memory = "Auto (3.0 GB)" or "2 GB"). If `[status] draw_scale` < chosen scale: append amber `(last race: {n}x, lowered automatically)`. Check with `--screenshot` that the 4th cell clears the panel bottom (`kPanelB=632`).
- **Settings** row value `main.cpp:879`: keep kQuality names (they already carry "(4x)").
- **Textures page** (`PaintTextures`, `main.cpp:1116-1189`): new right-column section `Scale and Memory` at `hx=934` (`:1130`), y 154, three option rows w=294, rh 30, 18 px: `HD Scale ‹ 4x ›` (2x/4x/8x; 8x greyed with reason "needs 6 GB video memory" / "needs Direct3D 11" / "needs 20 GB free disk" like `ExtremeLocked` `:287,914`), `Video Memory ‹ Auto ›` (kVramChoicesMb; choices above `HdVramMax` greyed: skip like `:1792-1793`), `RAM Caches ‹ Auto ›` (kRamChoicesMb vs `ram/8`). Under them, 15 px dim: `Auto = {X} MB here · max {Y} MB` and the active pack scale. The Collect help text now at `:1131-1132` moves to `PaintTicker` (`:671-675`) for `Page::Textures`. Widget ids: extend `:77` with `kTexScale, kTexVram, kTexRam` (rows 0..2, column 1 for left/right navigation). `ChangeOption` (`:1766`) handles them; writes `[textures] hd_scale`, `[memory] hd_vram_mb`, `[memory] ram_cache_mb`. Changing HD Scale with a pack present arms a confirm: "Make HD Textures again at 8x? Older files go to textures\archive." then Make runs with `--upgrade`; after it, the note asks for Prepare Textures (existing text `:1171`).
- `ReadVideoMemory` (`:322-324`): also store `d.SharedSystemMemory` in new `App::vramShared`. Launcher computes caps with the same `hw::` functions and `gpuscale::kScales[g.set.resolution]` (include `gs_scale.h`).
- Presets: `ApplyPreset` (`:254-264`) writes the two memory keys (Ultra: `LargestChoice(...)` of the caps); `CurrentPreset` (`:242-252`) compares them too. hd_scale is **not** in presets (it needs a remake).
- Self-test screens (`:2378-2392`): add `textures-memory` (8 GiB) and `textures-memory-lowvram` (vramGiB 2: 8x greyed, 4 GB greyed).

## 8. Tests to add
- `native/tests/test_hw_budget.cpp`: `TargetsEstimate(16)==1536 MiB, (8)==384, (4)==96, (1)==64`; `ResolveHdBudget(0,...)==HdVramBudget(...)`; 8 GiB dGPU @4x req 4096 -> 4 GiB; 4 GiB dGPU @4x req 4096 -> 3072-96 MiB; 8 GiB @16x req 4096 -> 4 GiB; iGPU shared 8 GiB req 4096 -> 2 GiB; req 100 -> 256 MiB; `ResolveRamCaches`: 16 GiB req 2048 -> {2048,1024} MiB, ~8 GiB (7.9) req 2048 -> RAM/8, ~4 GiB req 1024 -> max(128, RAM/8), 0 -> Auto; `AutoMipSkip(0,8,4)==1, (0,8,8)==0, (0,8,6)==0, (0,4,6)==0, (0,8,2)==2, (1,8,8)==1, (0,16,1)==4`; `PresetFor(Ultra).hdVramMb==-1`; `LargestChoice` on 2.9 GiB -> 2048.
- `test_tex_cache.cpp`: a cache with entries of scale 2 and 4 -> `Status.byScale`/`MainScale()`.
- `test_texture_pack.cpp`: `ReplacementScale(8192,8192,1024,1024)==8`; 6x rejected (`==0`).
- Launcher `--selftest` must pass with the new screens.

## 9. Validation
`pwsh tools/build.ps1 -Preset dev` (all tests); launcher `--screenshot textures-memory`, `textures-memory-lowvram`, `home`; one `tools/native-test.ps1` run (fresh exe, hash check) with `[memory] hd_vram_mb=1024`: native.log shows the `memory:` line with 1024 MB and perf line budget `1024 MB budget`; with `HP2_HD_BUDGET_MB=300` the env still wins; with an 8x pack (texup `--scale 8 --filter lanczos` on a few dumps) + Prepare: `hd[0]`=8 uploads succeed, worst upload in perf line < 16 ms, evictions counted. Never the user's install or ROM/.
