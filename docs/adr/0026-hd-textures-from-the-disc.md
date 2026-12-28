# ADR 0026 - HD textures from the disc and in real time (no Collect)

Status: accepted (2026-11-30). Supersedes the Collect step of ADR 0018; builds on ADR 0024 (prepared cache) and 0025 (scale).

## Context
HD textures needed the player to play with "Collect Textures" on, then run two launcher jobs. 75 % of a real dump was
VRAM-garbage variants of 62 textures (the GS hash covers the whole power-of-two texture, including whatever the GS memory held
around a smaller picture). The disc holds every texture in its texture packs, and the GS decode of them is deterministic.

## Decision
- **Method B (default, "From Your Disc")**: launcher job *Generate HD Textures* (automatic after the game is prepared, one
  progress bar 5 % / 80 % / 15 %, resumable, cancellable; Play asks once before stopping it): `hp2-texup --extract <disc>
  textures\disc` (1x originals named `<key>-<w>x<h>.png`), then the existing upscale into `textures\replace\disc`
  (Real-ESRGAN `auto` when installed, else Lanczos), then `--prebuild` (BC7 cache, ADR 0024).
- **Crop key**: a texture smaller than its GS texture is keyed by the hash of its picture alone (`Hash(top-left w x h, w, h)`),
  the file name carries the picture's size (not a power of two, so it can never collide with a real GS key). At run time
  `FindCropKey` hashes the crop only for GS shapes some file was made for; the replacement is padded to the GS size by repeating
  its last row/column (BC7: block row/column).
- **Method A ("Real Time")**: a CPU upscaler for textures with no file, started once a texture has been in use for `kDumpAfter`
  refreshes (videos / one-frame images are skipped), `clamp(cores/4,1,2)` below-normal workers. Flat art (`Classify`): our own
  edge-directed 2x rule (EPX/Scale2x family, written from the idea; no xBRZ - GPL-3, no ScaleFX - licence unverified) iterated to
  the scale; photographic: Lanczos + 3x3 unsharp; alpha: bilinear. Then the same checks as a file (RestoreHiddenColour,
  SeamlessWrap), mips, BC7 (bc7.cpp). The original is drawn until the image is ready; at most 2 such images are uploaded per
  refresh. Scale = min(`hd_scale`, 4). Persisted to `textures\replace\auto\` (`[textures] realtime_persist`, default 1), except
  for GS textures of a crop shape (unstable keys). CPU, not GPU: no shader, no readback, nothing competes with the frame's GPU work.
- **Hybrid ("Both")**: B's files plus A for whatever they miss.
- **Settings** (`hp2native.ini`): `[textures] hd_method` = disc | realtime | hybrid (default disc; env `HP2_HD_METHOD`),
  `hd_scale` 2/4/8 (A caps at 4), `realtime_persist` 0/1. `[textures] collect` is removed (ignored); `HP2_TEX_DUMP=1` stays as a
  developer tool, not in the UI.
- **Folder precedence** (ScanReplace, also used by the cache builder): the player's own files (replace root and other
  folders) > `replace\disc` > `replace\auto`. The method filters the scan: disc skips `auto`, real time skips `disc`.
- **Cache invalidation**: changing the scale makes the launcher offer *Generate Again at Nx* (`generated.ini` records the scale;
  `--force` rewrites the generated PNGs, prebuild reuses entries whose PNG stamp is unchanged); a changed disc (manifest
  fingerprint: ZZDATA.BIN size + hash of ZDIR.BIN) extracts again; changing the method only changes the runtime's scan filter.
  Old `replace\auto` files at another scale stay valid (any scale loads) and are not deleted by a scale change.
- **Clear HD Textures deletes (owner exception)**: the repo's "never delete" rule has one explicit exception, decided by the
  owner (2026-11-30): this button removes the files the launcher can regenerate from the disc - `textures\disc`,
  `textures\replace\disc`, `textures\replace\auto` (only `*.png`, `*.png.part`, `generated.ini`, `manifest.ini`, `.texup-work*`)
  and the prepared cache. It asks for confirmation (two presses, the second within the same screen). It never touches the player's
  own files in `replace`, `archive\`, screenshots, saves, `hp2native.ini` or the ROM. No other code path deletes player data.
- **Launcher**: the *HD Textures* page has Method (‹ From Your Disc | Real Time | Both ›), Upscaler (Real-ESRGAN folder), HD
  Textures status and buttons *Generate HD Textures* / *Generate Again at Nx*, *Clear HD Textures*, *Open Textures Folder*.
  After a game with real time or both, the prepared cache is refreshed quietly.

## Format appendix (EA TPK, found by research on the owner's disc)
- Container (bChunk: u32 id, u32 len, payload): `B0300001 { 30300002 info (0x54: name, path), 30300003 records (N x 0xA4),
  30300004 data }`, then `B0300100 {30300101..103}` (unused). Data payload: padding to a 128-byte file boundary; every offset is
  relative to that aligned base. Found in the 67 `texture-pack` files and embedded in `FRONTB`, `GLOBALB`, `INGAMEB` bundles
  (BUN and LZC hold the same content). `TRACKB*` bundles and `CARS\*\GEOMETRY.LZC` hold no textures.
- Record (0xA4): +0x08 name[24]; +0x20 name hash; +0x24 u16 w, +0x26 u16 h (real size); +0x30 data off; +0x34 palette off;
  +0x38 data size (with mips); +0x3C palette size; +0x40 hash of the record whose texels this reuses (palette variant) or 0;
  +0x48 u8 log2 TW, +0x49 log2 TH, +0x4A GS PSM (0x14 T4 12806, 0x13 T8 1392, 0x00 CT32 23). Palettes are CT32 (4 bytes/entry;
  `palSize` is not always 4 x entries, so only the bounds are checked). +0x28/+0x2C/+0x4C.. unverified, unused.
- Decode rule (GS memory model = `hp2/gs_layout.h`, the tables of native/src/gs.cpp): indexed (T4/T8) with w == TW, h == TH and
  at least one page of its format (w >= 128, h >= 64 T8 / 128 T4): the data is a CT32 image of (w/2) x (bytes/4/(w/2)) written
  at BW = TW/128, read back as T4/T8 with TBW = TW/64; everything else (smaller, non-power-of-two, CT32) is written as itself
  with TBW = max(1, TW/64). T8 palette entry `Swap34(e)` (CSM1 bits 3/4), T4 linear 16. RGBA = palette value as stored (GS alpha
  0..0x80), exactly what gs.cpp feeds `texpack::Hash`. 324 disc textures are smaller than TW x TH (82 shapes, all multiples of 8).
- Totals: 14221 records -> 3274 unique keys (2659 full + 615 crop), 113.2 M texels. Decode + hash of all: ~4 s.

## Consequences
- The first race is already HD with nothing collected; no game files leave the PC (the extraction reads the player's disc and
  writes under `textures\`). Licence: no GPL/unclear code copied.
- Disk: 4x is ~1.8 G texels of PNG (several GB) plus ~2.4 GB BC7 cache; 8x keeps the existing 20 GB gate. Time: Real-ESRGAN is slow
  on weak GPUs (the job is resumable); Lanczos takes minutes.
- A's limits: CPU quality below B/ESRGAN, new textures show the original for a moment, crop shapes are not persisted. Palette swaps
  decided at run time (car colours, DYNTEX) are keys B does not have: A (hybrid) or the original is shown, never a wrong colour.
- Unverified TPK fields would show as changes in `test_dump` counts / the oracle with another disc variant.

## Measurements
- Oracle (`hp2-texup --extract <disc> <out> --oracle <Collect dump of 3945 PNG>`): **3942 / 3945 = 99.92 %** (805 by full key,
  3137 by crop key; 3 misses of 256x512). Extract: 14221 records -> 3274 textures, 27 s with PNG writes (4 s decode + hash).
- Generate (launcher job, `--hdgen-test`, built-in Lanczos, **2x**): 83 s end to end for 3274 textures (426 MB PNG, 87 MB
  originals, prepared cache 540 MB). 4x with Lanczos and Real-ESRGAN were not timed in this run (4x is ~4x the PNG/cache
  size; ESRGAN time depends on the GPU and the job is resumable).
- In game (scripted Quick Race, 8x internal, 2x pack from the disc, method disc, nothing collected): pack uploads that got an HD
  image: boot movies / main menu / loading windows 68 % (the rest are video frames and runtime-built images), **race windows
  100 %** (0 without in 8 consecutive windows); 284 replacements on the GPU (45 MB), crop hits 50 (car skins, gauges),
  autoQueued 0, hashing at most 0.22 ms per refresh, 59.9 refreshes/s in every window. No dark seams on the car skin (shot).
- In game, method realtime with an empty textures folder (pure A, 2x): 323 textures queued and made during the run (77 ms of
  worker CPU each on average), 324 files kept in `replace\auto`, images switch from the original to HD as they are ready, 59.9
  refreshes/s in every window (same as the disc run), 268 replacements on the GPU (101 MB).
- Hybrid was not run in game (its two parts are the runs above).

## Addendum: Recycle Bin deletes (S3)
- Clear HD Textures and Clean Caches no longer call `fs::remove`: `launcher/src/recycle.{h,cpp}` sends the files to the Windows
  Recycle Bin (`SHFileOperationW`, `FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI`; the launcher asks first).
- Root guard: every path must pass `hp2storage::IsInsideRoot(dataRoot, p)` (also through links/junctions). The root itself or
  any path outside it refuses the whole call (`Status::Refused`) and nothing is touched.
- No Recycle Bin on the volume (`HasRecycleBin`: not a fixed drive, or `SHQueryRecycleBinW` fails): the call returns
  `Status::NoRecycleBin` and deletes nothing. The UI warns ("deleted permanently") and needs one more explicit press; only then
  `allowPermanent = true` deletes for good. Never silent.
- One source of truth: `storage.h` (`kCacheDirs`, `kHdGeneratedDirs`, `kHdPrepared`) feeds cache_clean.cpp, ClearHdTextures and the
  classifier; `test_storage` checks they agree. Windows may still delete permanently a file larger than the bin's size limit.
- Storage page (S2): rail page between Disc & Setup and About. Sizes and file counts per category come from `hp2storage::Measure`
  on a worker thread (Refresh re-measures). "Delete all cache" and "Delete all HD textures (keep base game)" press-again buttons
  name the size and the Recycle Bin, then send `hp2storage::CollectTargets(root, category)` to the Recycle Bin (only Cache and
  HdTextures are deletable; saves, screenshots, disc copy, base game and settings are never targets).

## Addendum: the five logos (logo_art.h)
- The EN/FR loading logos, the title and the EN/FR menu-corner logos are picked by file name (hash and size). With `--filter
  auto|esrgan` and the tool present they skip the glyph, few-colour and classifier paths, go to `realesrgan-x4plus` (or `--model`)
  and are written at **4x whatever the pack's scale** (the loader takes mixed scales). A built-in choice (`--filter
  lanczos|nearest|flat`, `--method lanczos`, a `builtin` UI slot) or `--only-category world` leaves them on the normal path.
- Before writing, the small print the model breaks is drawn again: "TM" (loading logos, title; polygons, in the old mark's tones) and
  the title's copyright line (Arial through GDI, fitted to the original's two halves). The menu logos' "TM" is unreadable in the
  original too and stays. The code holds names, boxes and words, never pictures.
- **Logo letters (logo_geom.h, 2026-12-28).** The model bends the edges of the lettering, so after the small print the letters are
  straightened: contours of the "metal" in the disc's own picture (curved letters: in the model's), straight runs fitted to the
  strongest edge, one slant per row, shared heights, equal stroke widths for the copies of a letter, smooth curves in between; then the
  letters are painted again with the model's colours moved to the new edges. Everything is measured on the player's PC; the code
  holds the words, search boxes, tuning numbers and general letter rules, no outlines. When a letter is not found as expected the
  picture stays as the model made it, and the run's notes say so.
- The menu-corner logos are too small for this: their letters and banner come from the straightened loading logo of the same disc and
  language, whose place in the menu logo is measured (least squares). So a menu logo is written after its loading logo, and a loading
  logo is made again whenever its menu logo is. Left out by `--only`, or rejected from the model: the menu logo is written as `logo1`
  and both are made again next time.
- Quality record class `logo2` (`logo1`: before the letters were straightened). A recorded file of
  another class is made again on the next generation (the old one moves to
  `textures\_to_delete\<k>x`); a file without a record is left to the usual rules. A logo record at 4x counts as complete for
  an 8x pack.
