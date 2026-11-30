# HD textures without Collect: methods B (disc), A (real time), B+A — closed plan (2026-11-30, Opus architect)
Input: no-collect-hd.md. Prototype (throwaway, git-ignored): `.cache\research\hdtex\` (`hdtex2.cpp` = reference decoder + oracle,
`common.inc` = TPK parser + GS layout + Hash copy, `build.ps1 hdtex2`). Game files read in place, nothing copied or committed.

## 1. Evidence: the 0xB0300001 format is cracked; 99.9 % of a real Collect dump is reproduced
- **Container** (EA "TPK", bChunk: u32 id, u32 len, payload): `B0300001 {30300002 info (0x54: name "HUD", path "Global\HudTextures.tpk"),
  30300003 records (N x 0xA4), 30300004 data}` then `B0300100 {30300101..103}` (small, purpose unverified, not needed).
  Data payload: 0x11 padding to a 128-byte boundary; every offset is relative to that aligned base.
- **Record (0xA4)**: +0x08 name[24]; +0x20 u32 name hash; +0x24 u16 w, +0x26 u16 h (real size); +0x30 data off; +0x34 palette off;
  +0x38 data size (with mips); +0x3C palette size (4 x entries: every palette on the disc is CT32); +0x40 u32 hash of the record
  whose texels this one reuses (palette variant) or 0; +0x44 level-0 bytes; +0x48 u8 log2 TW, +0x49 log2 TH, +0x4A GS PSM
  (0x14 T4: 12806, 0x13 T8: 1392, 0x00 CT32: 23 records). +0x28/+0x2C/+0x4C.. (format flags, mip table) unverified, unused.
- **Where**: 67 `texture-pack` files plus one TPK embedded in `FRONTEND\FRONTB.BUN/.LZC`, `GLOBAL\GLOBALB.*`, `GLOBAL\INGAMEB.*`
  (BUN and LZC hold the same content). `TRACKS\TRACKB*` bundles and `CARS\*\GEOMETRY.LZC` hold no textures (scan of every file).
  14221 records -> **3274 unique keys** (2659 full + 615 crop), 113.2 M texels (432 MB RGBA at 1x). Decode + hash of all: 4 s.
- **Decode rule (deterministic, no oracle)** — GS memory model = gs.cpp:93-202 tables:
  - indexed (T4/T8) with w == TW, h == TH and at least one page of its format (w >= 128, h >= 64 T8 / 128 T4): the data is a
    CT32 image of (w/2) x (bytes/4/(w/2)) written at BW = TBW/2, read back as T4/T8 with TBW = TW/64;
  - everything else (smaller, non-power-of-two such as the 512x320 car skins, CT32): written as itself, TBW = max(1, TW/64);
  - T8 palette = entry `Swap34(e)` of the stored 256 (CSM1 bits 3/4, gs.cpp:1011-1013); T4 palette linear 16. RGBA = palette value
    as stored (GS alpha 0..0x80), i.e. exactly what gs.cpp:1338-1350 feeds texpack::Hash (texture_pack.cpp:251).
- **Oracle** `D:\Claude Files\WIP\downloaded build\textures\dump` (3945 PNG, hash = file name; Python/C++ Hash re-verified on it):
  **3942 / 3945 = 99.92 % reproduced**: 805 by full key, 3137 by crop key; 3 misses (256x512). Earlier rules gave 20.5 %.
- **Key finding (affects every method, also today's Collect)**: 324 disc textures are smaller than TW x TH (512x320 car skins in
  512x512, 128x80 in 128x128, HUD gauges 104x40 in 128x64...; 82 shapes, all multiples of 8, TW/TH = next power of two). The GS
  hash covers the whole TW x TH, so it includes whatever VRAM holds below/right of the image: the 3137 dump files above are only
  **62 distinct textures** (1318 "512x512" files = 28 skins). Such keys are unstable: a pack hits only when the garbage repeats.
  Fix = **crop key**: `Hash(top-left w x h, w, h)`. A non-power-of-two size can never collide with a real GS key.

## 2. Architecture
- **B (default)** launcher job "Generate HD Textures": `hp2-texup --extract <disc> textures\disc` (1x originals as
  `<key>-<w>x<h>.png`, crop keys carry the real size) -> existing upscale `hp2-texup textures\disc textures\replace\disc --scale N`
  (Real-ESRGAN `auto` when found, else Lanczos) -> existing `--prebuild` (BC7 cache, ADR 0024). One progress bar (5/80/15 %).
- **A** runtime: unknown key, used for kDumpAfter refreshes (the Dump gate, texture_pack.cpp:301-316, so videos/one-frame images
  are skipped) -> CPU worker upscales (Flat: own edge-directed EPX/Scale2x-family filter iterated to the scale, written from the
  algorithm; xBRZ is GPL-3 and ScaleFX's licence is unverified, so neither is copied. Photo: Lanczos + unsharp. Alpha: bilinear,
  as hp2-texup:257-258) -> RestoreHiddenColour/SeamlessWrap/BuildMips -> BC7 (bc7.cpp) -> existing pending path swaps it in.
  CPU, not GPU: reuses upscale.cpp/bc7.cpp bit-for-bit with B's fallback, adds no shader/readback, never competes with the frame's
  GPU work; inputs are <= 1024^2, latency hidden by "draw original until ready". Workers: clamp(cores/4, 1, 2), below normal.
  Scale = min(hd_scale, 4) (8x only through B). Optional persist to `textures\replace\auto\` (not for crop shapes: unstable keys).
- **B+A hybrid**: B's files + A for what is missing (palette swaps decided at run time, DYNTEX, runtime images).
- **Lookup order** (runtime): full key -> crop key (only when TW x TH is a shape in the replacement set) -> A queue (if on).
  Crop replacements are padded to TW x TH x scale by repeating the last row/column (RGBA) or block row/column (BC7) per level.
- **CLUT correctness** (TEX0/TEX2/TEXCLUT, CSA/CSM, TEXA): keys are always the decoded RGBA after gs.cpp's exact CLUT path
  (LoadClut 1018-1080, ReadClutEntry CSM1/CSM2 1001-1016, ClutLookup CSA + CT16/TEXA 1097-1102); a replacement only ever
  replaces identical texels, so a swap/animated CLUT is a different key (B: none -> A or original), never a wrong colour. B
  reproduces only CT32 palettes (all on the disc; TEXA-free, gs.cpp:1383); the extractor skips a 16-bit palette with a log line.

## 3. Changes (file:line at HEAD 26c4f6d)
**assets-pipeline (format, no native deps)**
- NEW `include/hp2/gs_layout.h` (header-only): kBlk32/kCol32/kBlk16/kCol16/kColWord tables, `PageOffset(kind,x,y)`,
  `PixelAddress(kind,bp,bw,x,y)` — copied from native/src/gs.cpp:93-202 (same values; test vectors pin them).
- NEW `include/hp2/tpk.h` + `src/tpk.cpp`: `struct TpkTexture {name, nameHash, w, h, tw, th, psm, dataOff, palOff, dataSize,
  palSize, sharedWith}`; `std::vector<TpkTexture> parse_tpk(ByteView file, size_t chunkOff)`; `std::vector<size_t> find_tpks(ByteView)`
  (top-level B0300001 chunks); `bool decode_tpk_texture(ByteView, const TpkTexture&, std::vector<u32>& rgba)` = §1 rule (decode
  into a 4 MiB scratch with gs_layout; reject PSM other than 0x00/0x13/0x14, palSize != 4*entries, out-of-range offsets).
- `CMakeLists.txt`: add src/tpk.cpp. `README.md` table: "Format decoders: textures (TPK) done".
**hp2-texup (extract)**
- `native/src/texup_main.cpp:84-92`: new branch `--extract <disc root> <out folder> [--progress] [--oracle <png folder>]`:
  `hp2::ZFileset::open` -> entries of kind texture-pack/bundle/bundle-lzc (skip duplicates, lzc_decompress) -> find_tpks ->
  decode -> key = `texpack::Hash(rgba, w, h)` (full when w==TW && h==TH, else crop, same call) -> dedupe -> `WritePng(out /
  DumpName(key,w,h))` with AlphaToFile (as texture_pack.cpp:319-323), threads = hw cores-1. Writes `out\manifest.ini`
  `[extract] version=1 count= disc=<size of ZZDATA.BIN + FNV of ZDIR.BIN> crop_shapes=<n>`; skips everything when it matches.
  `--oracle`: prints `oracle: <hit>/<total> full <n> crop <n>` (§1 method; developer validation only). Progress lines as today.
- `native/CMakeLists.txt:22`: `target_link_libraries(hp2-texup PRIVATE hp2_build_flags hp2assets ole32 windowscodecs)` (+bcrypt if
  the link asks); same for test_texture_pack (line 24).
**Runtime (texture_pack / gs_gpu)**
- `texture_pack.h`: line 4 comment (dump = HP2_TEX_DUMP only); add `enum class Method {Disc, Realtime, Hybrid}; Method CurrentMethod();`
  `struct CropKey {u64 hash; u32 w, h; std::shared_ptr<const u32[]> texels;}; bool FindCropKey(const u32* rgba, u32 tw, u32 th,
  CropKey& out);` and extend `Find(..., u32 padW = 0, u32 padH = 0)` (39-46); `void PadToFull(Image&, u32 padW, u32 padH)`.
- `texture_pack.cpp:119-165` Init: delete 124-125 (`collect` ini); read `[textures] hd_method` (disc|realtime|hybrid, default disc;
  env HP2_HD_METHOD wins); ScanReplace results filtered: Disc -> skip paths under `replace\auto\`; Realtime -> skip `replace\disc\`;
  build `g_cropShapes: unordered_map<u64 (tw<<32|th), vector<pair<w,h>>>` from entries whose file name size is not a power of two
  (parse `-<w>x<h>` after the hash; TW/TH = next power of two); `g_auto = method != Disc && env HP2_TEX_AUTO != 0`;
  `g_active = g_dump || !g_entries.empty() || g_auto`; start `AutoWorkers()` when g_auto.
- `texture_pack.cpp:177-226` Load: after BuildMips/DropTopLevels, `if (padW) PadToFull(*img, padW, padH)`; texcache::Load path
  (178-190) likewise for BC7 (block rows/cols replicate; dims are multiples of 8 so every level is block-aligned).
- `texture_pack.cpp:337-385` Find: `None` + g_auto -> `AutoRequest(hash, w, h, original, padW, padH, refresh)`: reuse the
  kDumpAfter first-use gate (factor out of Dump 304-316 into `SeenLongEnough(hash, refresh)`), create Entry{state Queued,
  autoMade=true}, queue on the auto workers (not g_queue: PNG loads must not wait behind upscales); job result -> Entry Loaded
  (format 1 BC7) or Failed; persist if `[textures] realtime_persist` (default 1) and (w,h) not a crop shape and not padded:
  `WritePng(root\replace\auto\DumpName(hash,w,h) at scale)`. Counters: `autoQueued, autoMade, autoNs, cropHits` in StatsText (402).
- NEW in `native/src/upscale.h/.cpp`: `Filter::Edge` (EPX-family 2x rule applied log2(scale) times, alpha-aware, own code) and
  `void Sharpen(std::vector<u32>& bgra, u32 w, u32 h, float amount)` (3x3 unsharp, clamped).
- `gs_gpu.cpp:292-304` GpuTexture: add `u32 padW = 0, padH = 0; std::shared_ptr<const u32[]> cropKeep; bool autoMade`.
- `gs_gpu.cpp:992-1002`: after `e.hash = HashCounted(...)`: `if (!texpack::Has(e.hash)) { texpack::CropKey c; if
  (texpack::FindCropKey(t.pix.get(), t.w, t.h, c)) { e.hash = c.hash; e.w = c.w; e.h = c.h; e.padW = t.w; e.padH = t.h;
  e.cropKeep = c.texels; } }` (Dump keeps the full hash: call Dump before this block). FindCropKey copies each candidate crop to a
  thread_local buffer and hashes it only for TW x TH in g_cropShapes (a new GpuTexture only; races reuse buffers).
- `gs_gpu.cpp:807-861` Replace: pass `e.cropKeep ? e.cropKeep : e.keep`, `e.padW`, `e.padH` to Find (814); throttle images with
  `autoMade`: at most 2 such uploads per refresh (`g_autoUploads`, reset next to `texpack::FrameEnd()` at 2583), else stay pending.
**Prepared cache**
- `tex_cache.cpp:36-59` ScanReplace: precedence by folder instead of "later wins": user files (replace root/other folders) >
  `disc\` > `auto\` (rank from the first path component under replaceDir). Header comment tex_cache.h:70 updated.
- `tex_cache_build.cpp:154-157`: originals also from `texRoot\disc` (B's 1x PNGs) — needed by CheckReplacement/RestoreHiddenColour.
**Launcher**
- `tasks.h:61` Job: rename `Textures` -> `HdGenerate`; keep `TextureCache` (auto-prepare after a game run). Delete 89-90
  (Collect*). Replace 86-100 with `bool StartHdGenerate(Progress&, const Paths&, const fs::path& disc, const fs::path& esrgan,
  unsigned scale, bool force, void* window, unsigned done, const fs::path& texturesFolder = {});` `bool ClearHdTextures(const
  Paths&, std::wstring& message);` `struct HdState {int method; int scale; int count; bool generated; bool extracted;};
  HdState ReadHdState(const Paths&);` (reads `textures\replace\disc\generated.ini` `[generated] scale count disc extractor`).
- `tasks.cpp:542-548` delete Collect functions. `tasks.cpp:650-692` StartTexturePack -> StartHdGenerate: 3 RunTexup phases
  (`--extract "<disc>" "<tex>\disc"`, `"<tex>\disc" "<tex>\replace\disc" --scale N [--force when scale changed] --filter ...`,
  `--prebuild "<tex>"`), fractions 0-0.05/0.05-0.85/0.85-1, statuses "Reading your disc", "Making HD textures: x of y", "Preparing";
  on success write generated.ini. Cancel = kill + CleanTexturePackTemp (558) + remove cache .part (as 727-733); resumable.
  ClearHdTextures: deletes only regenerable content (`disc\`, `replace\disc\`, `replace\auto\`, the prepared cache file); user files
  in `replace\` root and `archive\` untouched (decision for Tomi: repo rule "never delete" vs freeing GBs; alternative = archive).
- `main.cpp:81` ids: drop kTexCollect/kTexMake/kTexPrepare; add `kTexMethod, kTexGenerate, kTexClear` (keep kTexFolder, kTexOpen,
  kTexScale, kTexVram, kTexRam). `main.cpp:152-158` state: drop `collect, texDumped, makeScale`; add `HdState hd`.
- `main.cpp:543-548` RefreshTextures: `g.hd = ReadHdState(g.paths)`; drop collect/dump counts.
- `main.cpp:864` help line: "Choose how HD textures are made: from your disc (before playing), in real time, or both."
- `main.cpp:1310-1410` PaintTextures (same Section/row/sideRow/ZoomItem/Button helpers, same 16 px insets, right column 1330-1349
  unchanged): Section "Method" y154, option row kTexMethod y180 `‹ From Your Disc | Real Time | Both ›`, Body y214 (one sentence
  per method); Section "Upscaler" y262, row kTexFolder y288, Body y322; Section "HD Textures" y376, status y402 ("3274 textures from
  your disc · 4x · prepared (2.4 GB)" / "Not generated for 8x yet" / "Real time: made while you play"), buttons y436 [Generate HD
  Textures | Generate Again at Nx] [Clear HD Textures] [Open Textures Folder]; busy: PaintJob + Cancel (1370-1372) at y436; note y496.
- `main.cpp:2160-2175` ChangeOption: kTexMethod cycles 0..2, writes `[textures] hd_method`; kTexScale unchanged (generated scale
  shown stale by status). `main.cpp:2278-2302` Activate: kTexGenerate -> StartHdGenerate(force = g.hd.generated && scale !=
  g.hd.scale); kTexClear two-press confirm via g.armed (as 2285-2291). `main.cpp:2559-2573` JobDone: HdGenerate replaces Textures.
- Wizard: after a successful Prepare (`main.cpp:2553-2595` path) and hd_method != realtime: start StartHdGenerate automatically
  (cancellable; Home status cell shows progress; Play while it runs asks once "Stop making HD textures and play? (resumes later)").
  After a game exit with method != Disc and `texcache::Check` not up to date: start StartTextureCache quietly (auto\ files).
- `main.cpp:2804-2884` screens: replace textures-* entries by `textures-disc`, `textures-generating`, `textures-realtime`,
  `textures-both`, `textures-clear-armed`. `native/src/i18n.cpp:339,351,928`: remove Collect strings; add the new ones (6 languages).
- Docs: ADR 0018:186 superseded note; README/GETTING-STARTED HD section; CHANGELOG.

## 4. Settings and invalidation
| Key (`hp2native.ini`) | Values | Default |
|---|---|---|
| `[textures] hd_method` | disc, realtime, hybrid | disc |
| `[textures] hd_scale` (ADR 0025) | 2, 4, 8 (8 gated) | 4 |
| `[textures] realtime_persist` | 0/1 | 1 |
| `[textures] collect` | removed (ignored; `HP2_TEX_DUMP=1` stays, developer only, not in the UI) | - |
- Scale change: generated.ini scale != setting -> status "Generate again at Nx"; hp2-texup with `--force` overwrites replace\disc
  (regenerable: no archive); `replace\auto\` at the old scale is removed by the same job; prebuild rebuilds (old entries reused when
  the PNG stamp is unchanged). Method change: only the runtime's scan filter changes; nothing is rebuilt; switching to disc/hybrid
  without generated output for the scale shows the Generate prompt. Disc changed (manifest `disc` differs) -> extract runs again.

## 5. Tests (dev preset must stay green)
- `assets-pipeline/tests/test_assets.cpp`: synthetic TPK (2 records + shared-palette record) parse; gs_layout vectors (pins against
  gs.cpp values: CT32/T8/T4 addresses of (0,0),(127,63),(5,9)); CT32-transfer vs native rule on a 128x128 T4 and a 64x64 T4;
  Swap34 palette; crop flag for 512x320.
- `assets-pipeline/tests/test_dump.cpp` (owner disc only): 14221 records, PSM histogram 12806/1392/23, 3274 unique keys
  (2659 + 615), 82 crop shapes; optional `HP2_TEX_ORACLE` dir -> hit rate >= 99 %.
- `native/tests/test_texture_pack.cpp`: crop key == Hash of the copied crop; FindCropKey only for known shapes; PadToFull RGBA and
  BC7 (level sizes, repeated rows); ScanReplace precedence user > disc > auto; method filter; auto request Pending -> Ready with
  HP2_TEX_SYNC (scale = min(hd_scale,4), format BC7); no persist for crop shapes; Filter::Edge keeps a flat 2-colour image 2-colour.
- `native/tests/test_tex_cache.cpp`: originals found in `disc\`.

## 6. Validation
1. `pwsh tools/build.ps1 -Preset dev` (all tests). 2. `hp2-texup --extract "<ROM>" .cache\hdtex\disc --oracle "D:\Claude Files\WIP\
downloaded build\textures\dump"` -> >= 3942/3945. 3. Launcher on an empty textures folder: Generate at 2x Lanczos, then 4x
(ESRGAN if present); times and sizes into ADR 0026. 4. `tools/native-test.ps1` forest + car select + HUD, each method: native.log
`texture pack:` line shows replaced > 0, `cropHits` > 0 (car skins, gauges), disc method `autoQueued` = 0, hybrid autoQueued
small; perf stats max frame time not above the Collect-era baseline; screenshots (F12) of car skins at 4x with no dark seams.

## 7. Risks
- Crop textures sampled with bilinear at the real edge read one replicated texel (as clamp) — visually equal; verify car skins.
- Disk: 4x ≈ 1.8 G texels -> replace\disc PNG several GB + BC7 cache ≈ 2.4 GB; 8x ×4 (existing 20 GB gate stays).
- ESRGAN time on weak GPUs (113 M input texels): job is resumable; Lanczos path minutes.
- Pure A without B keys garbage-padded textures by full hash (no crop table): upscaled each variant in memory; not persisted.
- Unverified TPK fields (+0x28, +0x2C, +0x4C, B0300100): unused; a later disc variant would show in the oracle/test_dump counts.

## 8. ADR 0026 outline — "HD textures from the disc and in real time (no Collect)"
Context (Collect needed play; 75 % of a dump was VRAM-garbage variants) · Decision (B default from TPK, crop keys, A runtime CPU
upscaler, hybrid, ini keys, Collect removed / HP2_TEX_DUMP dev only, folder precedence, Clear semantics) · Format appendix (§1)
· Consequences (first race in HD, disk/time numbers, A limits, licences: no xBRZ) · Measurements (oracle 99.92 %, extract time,
generate times per scale, in-game counters).
