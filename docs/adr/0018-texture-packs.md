# ADR 0018 — Higher-resolution textures: texel-hash texture packs, dumped and made on the player's PC

- **Status:** Accepted (2026-11-28) — dump, hash and load working in the GPU renderer; classic upscaler (`hp2-texup`)
  working; the ML upscaler (Real-ESRGAN) was downloaded with the owner's OK for development and is used only as an
  optional, user-installed tool (never bundled); the launcher's HD Textures step runs `hp2-texup` (see the end).
- **Depends on:** ADR 0014 (GPU renderer of the GS), ADR 0013 (presenter), ADR 0004 (asset pipeline: no game data in
  the repository, C1)
- **Owner requirements in play:** a PC game first (sharp on 4K screens), races at 60 fps, the player's own disc is the
  only content source, nothing of the game in the repository or downloaded

## Context

At 4x to 8x internal resolution the geometry is sharp on a 4K screen, but the textures are still the PS2's (mostly
128–512 texels, many of them 4- or 8-bit with a palette), so they look soft or blocky up close. Emulators solve this with
texture replacement (PCSX2: dump the textures the game uses, identify each one by a hash, load higher-resolution images
in their place). The native runtime has the same structure to hook into:

- `gs.cpp` decodes every texture the game samples (palette applied, TEXA alpha rules applied) into an RGBA buffer, cached
  by TEX0/TEXA and re-validated when its GS pages change (`GetTexture`, `TexCache`).
- `gs_gpu.cpp` uploads each decoded buffer once (`GetTexture`, keyed by the buffer) and samples it in the pixel shader with
  integer texel addressing (the GS's wrap modes, bilinear weights in 1/256 steps).

What needs care: alpha is the GS's 0..128 (0x80 = opaque, smoke sheets carry a haze of 4/128); palette textures; textures
the game renders into (render targets: never replaced); textures rewritten every frame (videos: the main menu's panel,
movie frames) that must not flood the dump folder or cost hashing time; and the GS thread's budget in races (7.5–10 ms of
a 16.7 ms refresh).

## Options

**Identity.** (a) TEX0 address and format: unstable (the game reuses addresses). (b) Hash of the raw GS bytes plus the
CLUT (PCSX2's way: one replacement can cover every palette of a texture, but needs the CLUT format rules). (c) **Hash of
the decoded RGBA texels and the size**: one file per look, palette and TEXA already applied, independent of how the GS
stored it. Chosen: (c); a palette swap is a separate file, which is also what a pack author expects to edit.

**Where to hash.** Per draw (too often) / per decode in `gs.cpp` (also for the software renderer, which cannot use the
images) / **once per GPU upload** in `gs_gpu.cpp`: a decoded buffer is uploaded once and kept while it is used. Chosen.

**File format.** PNG through the Windows Imaging Component (a system DLL; no library added). DDS with BC7 would load
faster and could carry mips, but needs an encoder; it can be added later beside PNG.

**Upscaling.** Classic filters we write ourselves (Lanczos, edge-directed, xBRZ/ScaleFX-style for UI art) — fast, no
downloads, modest gains on photographic textures; or ML super-resolution (Real-ESRGAN class) — much better on
photographic textures (most of HP2: roads, foliage, rock, car paint), needs a third-party tool and model files on the
player's PC (download: the owner's decision, C1 untouched as the tool only reads the player's own dumps).

## Decision

1. **Texture packs in the GPU renderer** (`native/src/texture_pack.{h,cpp}`, hooks in `gs_gpu.cpp`):
   - Each texture is identified by `texpack::Hash(texels, w, h)`: four 64-bit multiply–rotate lanes over the decoded
     texels, the size in the seed, a splitmix64 finish. **Frozen** — pack files are named by it; `test_texture_pack`
     holds known values.
   - Files: `<16 hex digits>-<w>x<h>.png`; a replacement only needs the 16 digits at the start of its name (any
     sub-folder of `replace`). Folders `textures\dump` and `textures\replace` next to the executable, or under
     `HP2_TEX_DIR`. Dump mode: `HP2_TEX_DUMP=1` (development and pack makers; not a menu setting yet).
   - Alpha in files: GS alpha × 2 (0..128 → 0..255, above 128 saturates), halved on loading — editors and upscalers see
     ordinary transparency; every GS value 0..128 survives the round trip.
   - Never dumped or replaced: textures whose GS pages a GPU target covers (drawn by the GPU, stale in GS memory),
     textures whose TEX0 slot gets new texels again within 30 refreshes twice in a row (videos), and anything while a
     full-screen movie plays. Render targets sampled as textures never reach this path.
   - Loading: PNG decoding on a worker thread; the texture shows its original until the replacement is ready (a few
     frames; `HP2_TEX_SYNC=1` loads at once for tests). Replacements must be the texture's size × 1, 2, 4, 8 or 16, the
     same both ways; others are rejected with a log line.
   - Drawing: the replacement is uploaded with mip levels down to the original size (2×2 averages) and kept on the GPU for
     the run, by hash (re-decoded copies share it). The pixel shader maps each fine texel to its GS texel for the wrap
     modes (REPEAT and REGION_REPEAT wrap whole GS texels; CLAMP and REGION_CLAMP clamp on the fine grid), filters
     bilinearly on the fine grid and trilinearly between levels by the pixel's footprint. The rest of the pixel pipeline
     (texture function, alpha test, the smoke-haze cut, blending) is unchanged.
2. **Upscaling on the player's PC** with `hp2-texup <dump> <replace> [--scale 2|4|8] [--filter lanczos|nearest]
   [--only <hash prefix>] [--force] [--mark]`: Lanczos-3, colour interpolated premultiplied by alpha (no dark fringes
   around cut-outs; fully transparent texels keep their plain colour for textures drawn without alpha), edges clamped,
   existing files kept unless `--force` (hand-made replacements are never overwritten).
3. **ML upscaling is the next step and needs the owner's OK first** (see *Plan* below). Nothing is downloaded until then.
4. Packs and dumps are made from the player's own disc on their PC and live under `.cache\` (development) or the game
   folder; they are never committed or shipped (C1).

## Measured (2026-11-28, release build, GPU renderer)

- Boot to the main menu, dump on: the first version (without the video rule) wrote 2,527 files, 2,460 of them frames of
  the main menu's panel video; with it, 52 files, video slots limited to their first frames. Static textures keep their
  names between runs: of 23 non-video textures dumped in a second run, 18 had the same name as in the first; the 5 others
  are frames of the EA logo's fade, whose timing differs between runs.
- Hashing cost (the pack's own timer, GS thread): main menu 0.002 ms per refresh on average; race at 8x internal
  resolution 0.002–0.008 ms per refresh, at most 0.5–0.66 ms in one refresh while the race loads (about 5,000 textures
  hashed during the loading screen, 500 MB, 20 ms in total over 600 refreshes). Races stayed at 59.9 refreshes per
  second with dump on and with a 416-texture pack (232 textures replaced during the race).
- Proof: the main menu's grid texture (`A146C6DBC1DAF5ED`, 512×512) replaced by a 4× Lanczos image with a magenta frame
  (`--mark`) shows its frame around the menu's grid panel; the font atlases (4×) draw smoother letters.
- `hp2-texup`: 416 textures at 2× in 11 s on one core.
- Real-ESRGAN (downloaded with the owner's OK on 2026-11-28: `realesrgan-ncnn-vulkan-20220424-windows.zip`, 45,474,481
  bytes as listed by GitHub, SHA-256 `abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d`; in
  `.cache\tools\realesrgan-20220424`, not in git): `--filter auto --scale 4` on the 416 dumped textures in 43 s
  (172 through `realesrgan-x4plus` on the GPU, 244 Lanczos), 325 MB of PNG. On photographic textures it is clearly
  sharper than Lanczos (foliage, wood, railings, sign lettering), with some invented detail in foliage (extra twigs).
- Race at 8× with that pack: 59.8–59.9 refreshes per second (one refresh late in 600 at worst), 56 replacements on the
  GPU (215 MB), hashing at most 0.53 ms in one refresh. The scripted Quick Race picks a different track and car on each
  run, so a pack dumped from one race only partly covers the next, and GS times of two runs are not comparable; a
  same-scene A/B of the replaced textures' GPU cost is still to be done (fixed track in the script, or GPU timestamps).

## Plan for the upscaling step

1. **Classify** dumped textures by content: UI and fonts (few colours, hard edges, alpha cut-outs) vs photographic
   (roads, foliage, rock, paint). Fonts and UI: an edge-preserving classic scaler written here (xBRZ/ScaleFX-style
   rules implemented from their published descriptions — no GPL code copied). Photographic: ML.
2. **ML upscaler:** Real-ESRGAN in its portable NCNN/Vulkan build, release v0.2.5.0 (2022-04-24) of
   github.com/xinntao/Real-ESRGAN, asset `realesrgan-ncnn-vulkan-20220424-windows.zip`, 45,474,481 bytes (GitHub API;
   no checksum published). Real-ESRGAN is BSD-3-Clause; the ncnn-vulkan program's repository shows an MIT badge (GitHub
   does not recognise its licence file). Runs on the player's GPU through Vulkan, no Python. Its own folder under
   `.cache`, called by path, never committed. **Download pending the owner's OK in the working session.**
   **Built (2026-11-28), waiting for the tool:** `hp2-texup --filter esrgan|auto --tool <realesrgan-ncnn-vulkan.exe>
   [--model realesrgan-x4plus]` fills transparent texels from their neighbours (`OpaqueFilled`, so the model sees no
   black holes), runs the tool once on a folder of colour-only images (one model load), upscales alpha with Lanczos (the
   model would sharpen the faint smoke haze into visible edges), recombines (`WithAlpha`), halves 4× results for
   `--scale 2`, and keeps the GS alpha semantics (file alpha 255 = 0x80 opaque). `--filter auto` sends photographic
   textures to the model and the rest to Lanczos; `--classify` lists the decision. `Classify`: flat when 60 % or more of
   neighbouring visible texels are exactly equal (menu art, line drawings, sprites) or a quarter or more of the texels
   are clearly see-through (file alpha below 192: smoke, glows, overlay sheets); otherwise photographic. On the 416
   textures dumped so far: 244 flat, 172 photographic (grass, rock, road, signs, logos); anti-aliased font atlases can
   land on either side (`--only` with `--filter` forces one).
3. **Memory:** a full race pack at 4× is roughly 16× the original texture memory plus a third for mips. A size cap per
   texture (`--max 2048`) and BC7 DDS files are the next steps if a full pack does not fit comfortably in 4 GB of VRAM;
   replacements are currently kept on the GPU for the whole run.
4. **Region hashing:** some textures declare a larger rectangle than the game draws from (unrelated bytes in their unused
   rows); if those rows change, the texture gets a new hash. Measure how often this happens in races; if it matters,
   hash only the texel rectangle the draws use (PCSX2 does a similar thing), as a second name tried after the first.

## Consequences

- Players (or pack makers) can replace any texture the GPU renderer draws with a higher-resolution image, without
  touching the game files; the software renderer ignores packs.
- The hash function and the file naming are a compatibility promise from now on.
- Dump mode writes PNG files from a worker thread; textures that change every frame are recognised after a few frames,
  so a long session with videos still writes a handful of their frames per slot.
- Filtering of replaced textures is always (tri)linear on the fine grid, also where the game asked for nearest sampling
  (it did so at its own size; at 4× the nearest look would be blocky again).
- Replacements stay in video memory for the run (no eviction yet).

## Revision (2026-11-28, after the owner's playtest): no switching between HD and original

The owner raced with the 4× Real-ESRGAN pack and saw road and tree textures flash between low and high quality. Cause, from
the code and the logs: races stream textures through the same GS memory every frame, so a texture cache slot (TEX0 + TEXA)
is re-decoded several times per refresh with different textures. The video rule ("new texels in the slot twice within 30
refreshes: no dumping, no replacement") therefore marked most race slots as videos for a while and then not. The same texture
was drawn HD on some uploads and original on others. In the owner's log only 10,000–14,000 of the 20,000–27,000 uploads per
10 s were even hashed.

Changes:

- **The replacement decision is the hash's alone.** Every texture the game uploaded (not GPU-drawn memory) is hashed and
  looked up at every upload, also during movies (a movie frame never matches a pack file). A replacement, once loaded, is
  drawn from then on for the rest of the run. The TexCache change counter is gone. The only switch left is the first
  appearance, when a texture shows its original for the few frames its file takes to load (on the race's loading screen for
  almost every race texture).
- **Dumping no longer uses the slot rule.** A texture is written once it has been in use for 6 refreshes (on one upload or
  several). A video's frames last fewer refreshes and are not written, a texture streamed every frame is, and one that comes
  back after a pause of a second or more counts again.
- **Measurement:** the GPU statistics line now says `pack uploads: N HD, N loading, N without`. With `HP2_TEX_TRACE=1` it
  also counts *near-copy switches*: a slot whose texels went from a texture with a replacement to a nearly identical one
  without (at least half the texels equal), naming the first few. These would show palette or unused-row differences that
  change a texture's hash.

Measured (release, 8×, 4× ESRGAN pack, Quick Race): about 3,200–3,400 uploads per 10 s drawn HD, none skipped and none
loading after the start. Near-copy switches: 18–20, all on the loading screen and before the start, none during the race.
59.9 refreshes per second. Hashing every upload costs 0.19 ms per refresh on the GS thread (it was 0.02–0.05 ms when the
slot rule skipped half of them).

**Alpha-test coverage** (`hp2-texup <dump> <replace> --coverage`: the share of texels an alpha test at half opacity keeps,
in the original and in each mip level of its replacement). On the 147 cut-out textures of the 4× ESRGAN pack (foliage,
fences, signs), every level is within about 0.015 of the original, and level 2 (the original's size) is within 0.005. The
largest difference is 0.062, on one 8 × 8 texture. Foliage neither thins out nor thickens at a distance.

**A bigger pack** with the new dump rule: three Quick Races with throttle (random tracks) dumped 1,509 textures (the
first pack had 416). `hp2-texup --filter auto --scale 4` made them in 25 s for the 402 photographic ones through
Real-ESRGAN, plus Lanczos for the other 1,107: 1,793 MB of PNG (`.cache\native\pack4`, not in git). hp2-texup now makes its
folders absolute, because the upscaler runs in its work folder and relative paths failed every image. If the upscaler stops
on one image, it keeps what it wrote and runs the rest one at a time. A race at 8× with it (a Viper on the autumn forest
track with the log cabins): 59.8–59.9 refreshes per second, 290 MB of replacements on the GPU, about 6,000 HD uploads per
10 s, 3 near-copy switches, all before the start.

Not done yet: the owner's own track picked by name (Autumn Crest), which needs scripted menu navigation that the Quick
Race script does not have (it picks a random track). About half of a race's uploads have no replacement. Some of those
textures are not in any dump yet, and which ones they are has not been examined.

## The launcher's HD Textures step (optional)

> **Superseded by [ADR 0026](0026-hd-textures-from-the-disc.md):** the Collect step described below is gone. The launcher now
> makes the HD textures from the disc (Generate HD Textures), or the game makes them while playing; `HP2_TEX_DUMP=1` remains
> as a developer tool and `[textures] collect` is ignored.

The launcher has an **HD Textures** page (not part of setup; nothing happens unless the player uses it).
- **Collect Textures** sets `[textures] collect=1` in `hp2native.ini`; the game then dumps as with `HP2_TEX_DUMP=1`
  (the environment variable still wins, `HP2_TEX_DUMP=0` turns it off). The dump goes to `textures\dump` next to the game.
- **Make HD Textures** runs `hp2-texup <textures\dump> <textures\replace> --progress --scale 4` with `--filter auto
  --tool <realesrgan-ncnn-vulkan.exe>` when that program (with its `models` folder) is in `<launcher folder>\tools\realesrgan`
  or in the folder the player chose (`launcher.ini`, `[textures] esrgan_folder`), else `--filter lanczos` (`auto` sends flat art such as menus, HUD and fonts through Lanczos). It is disabled
  while `textures\dump` is empty. `hp2-texup` runs in a Windows job object (kill on close), so Cancel, or closing the
  launcher, ends it and the upscaler; the bar follows its `progress <done> <total>` lines (the upscaler's batch is
  followed by counting the result files). Result files are written under a temporary name and renamed, so a cancelled run
  leaves no half image and a rerun continues where it stopped (existing results are kept).
  After Cancel the launcher removes hp2-texup's own leftovers in `replace` (`*.png.part`, `.texup-work*`), and hp2-texup does the same at start.
  `HotPursuit2Launcher.exe --texpack-test <dump> <replace> [--esrgan <folder>] [--cancel-after-ms N | --cancel-at-progress N]` runs the same job without a window (manual test).
- Real-ESRGAN, realesrgan-ncnn-vulkan, ncnn and the models are **not bundled and not downloaded** by the project; the
  player installs them. `THIRD_PARTY_NOTICES.md` (also in the package) holds their notices, and About mentions them.
  `hp2-texup.exe` is part of the package.

## Addendum: quarantine and the UI stripe root cause (2026-12-09)
- **Quarantine.** A replacement the runtime cannot use (not a readable PNG, size not a 1/2/4/8/16x multiple of the texture, damaged prepared entry) is skipped and
  remembered once (`texpack::QuarantineAdd`, `[quarantine]` in the log); nothing is moved or deleted. The game rewrites quarantine.txt in the data root (`quarantine_file.h`:
  hash, tab, reason per line, at most 200, emptied at each start) and the launcher's HD Textures page offers "Regenerate Skipped Textures" (the existing full Generate).
  Tests: `test_texture_pack` (unusable_replacements_...), `test_quarantine_file`.
- **Striped 2D UI textures: root cause.** The asphalt LOD bias (TEX1.K on 3D draws) used to multiply `hd.x`, the integer replacement scale, so `int(hd.x) >> level` picked a wrong
  texel index and 2D art showed stripes. Rule: the bias must never modify the integer HD scale. It now travels in `ink0.x` (`gpuscale::AsphaltLodBias`) and `HdSample` scales only
  the footprint by 2^bias (same LOD as before). `ink0` is a per-draw zeroed constant and glyph inks are written only when `hd.x == 0`, so the two uses never collide.
  Tests: `test_gs_hdbias`. Diagnostics: `HP2_TEX_SKIP`, `HP2_UI_WRAP_LOG`, `HP2_UI_UV_LOG`, `HP2_GLYPH_SHADER=1` (opt-in glyph path).
