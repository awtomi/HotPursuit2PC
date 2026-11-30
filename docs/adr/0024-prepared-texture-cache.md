# ADR 0024 - Prepared texture cache (textures made GPU-ready ahead of time)

## Context
A texture pack (ADR 0018) is a folder of PNGs. Each replacement the game meets is decoded on the pack's worker thread
(WIC), converted, checked against the game's own texture (alpha reject, hidden-colour restore), mipmapped, and uploaded on
the GS thread as RGBA8. The owner's pack: 1509 PNGs, 1.9 GB, 784 of them 2048x2048 - 13 GiB of texels at level 0, 17 GiB
with mips. Per texture that is ~100-300 ms of decoding before it can show (the low-resolution texture meanwhile) and a 21 MB
RGBA8 upload on the GS thread; VRAM fills fast (the L3 budget then evicts and the PNG is decoded again).
The owner asked for an offline step, like preparing the disc: "create textures ahead of time, startable outside the game".

## Decision
- **Prepare Textures** (launcher, HD Textures page, shown once the game is prepared) runs `hp2-texup --prebuild` in the
  background (job object, below normal priority, progress, Cancel). The same builder: `hp2-texup --prebuild [<textures
  folder>] [--rgba8] [--threads N] [--progress] [--check]` and `HotPursuit2Native.exe --prebuild-textures` (same options).
- One file, `<textures folder>\cache\hd-pack.hp2tc` (`HP2_TEX_CACHE_DIR` elsewhere). The replace folder is only read.
  Layout: 64-byte header (magic `HP2TEXC\x1A`, layout version, encoder version, settings, source fingerprint, index offset,
  count), each entry's data 16-byte aligned, then the index (56-byte entries sorted by hash: hash, offset, bytes, source
  stamp, checksum, level-0 size, scale, levels, format, flags). Written as `.part` and renamed: an interrupted build leaves
  the previous cache intact.
- Per entry, exactly what the game's PNG path does, done once: decode, GS alpha, and - when the game's own texture is in
  `dump\` and hashes to the entry's hash - CheckReplacement / RestoreHiddenColour (flags Checked / Rejected / Restored); then
  BuildMips; then **BC7** (`DXGI_FORMAT_BC7_UNORM`, 1 byte per texel) when level 0 is whole 4x4 blocks, else RGBA8.
  `--rgba8` keeps everything uncompressed (lossless, ~4x larger).
- BC7 encoder of our own (`bc7.cpp`, no third-party code): modes 6 (RGBA together, 16 levels) and 5 (colour and alpha apart,
  so cut-out alpha 0/128 stays exact), principal-axis endpoints plus two least-squares refinements, the better block kept;
  alpha error weighted x4 (GS alpha spans 0..128). The build reports its PSNR per pack.
- Staleness: each entry stores the stamp (relative path, size, write time) of the PNG it was made from. The game uses an entry
  only if the file it found for that hash has the same stamp; anything else takes the PNG path. The header fingerprint
  (all stamps) gives the launcher "up to date / n of m prepared" in one comparison. A rebuild copies unchanged entries
  (incremental), and remakes unchecked ones once their dump exists.
- Game: `texture_pack.cpp` opens the cache at start (`HP2_TEX_CACHE=0`: off). `Load` asks `texcache::Load` first: one
  positioned read on the pack worker + checksum; unchecked entries are checked against the texture on its own-size level
  (decoded BC7); if the hidden-colour restore would be needed there, the PNG path does it at full precision. Mip skip drops
  whole levels (BC7 keeps whole blocks). `gs_gpu.cpp` only learns the BC7 format and pitch.
- Not in the cache: the game's own (disc) textures - they are decoded from GS memory per upload and hashed; there is nothing
  to prepare offline without running the game.

## Consequences
- In game: no PNG decode or mip building for prepared textures; uploads and VRAM per texture are 1/4 of RGBA8 (more of the
  pack fits the L3 budget, fewer evictions). BC7 is lossy: ~46 dB average on the owner's pack (see the measurements below);
  `--rgba8` exists for comparisons.
- Disk: the cache is larger than the PNGs (BC7 is 1 byte per texel; PNG compresses the upscales better).
- Not done: preloading a track's set during its loading screen (no track identity reaches the pack without the game's
  loader; the other runtime work on preloading/residency owns that), asynchronous upload (the GS thread still calls
  CreateTexture2D, now with a quarter of the data).

## Measurements (2026-11-30, copy of the owner's pack, 16 logical CPUs, release build)
- Build: 1509 PNGs (1.86 GB) -> 4.36 GB cache in 58 s (1506 BC7, 3 noise-like textures below 30 dB kept RGBA8; 106 checked
  against dumps, 10 hidden-colour restores). BC7 quality 45.8 dB average, 31.5 dB worst. Unchanged pack: 2 s (all reused).
  RGBA8 with mips would be ~17 GB.
- Game, forest route (pt3 L2 script, HP2_RES=5, AA, 16:9; two runs, PNG path vs cache): pack worker time 415 ms -> 30 ms
  (80 prepared loads, 2 sent to the PNG for the restore); GS-thread replacement uploads (CreateTexture2D) 83.3 ms total /
  4.17 ms worst -> 32.9 ms / 2.56 ms. Hashing on the GS thread is unchanged (it identifies textures, ADR 0018).
  Frame stalls overall did not change measurably (428 vs 424 STALL lines; most come from elsewhere).
