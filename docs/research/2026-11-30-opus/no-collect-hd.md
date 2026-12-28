# HD textures without "Collect" — analysis (2026-11-30, analysis only, nothing implemented)

## 1. Diagnosis: Collect is an implementation limit, not a technical necessity
- The pack key is `texpack::Hash` over the **decoded RGBA texels + size** (texture_pack.cpp:251-269), computed at GPU upload
  (gs_gpu.cpp:993) after gs.cpp decoded the GS memory with the CLUT loaded at draw time (LoadClut gs.cpp:1018,
  GetTexture gs.cpp:1287) and TEXA alpha rules (ADR 0018:30-33). The key is a function of (indexed texels, palette, TEXA
  state, TW/TH): only the GS knows all four, at the moment of the draw. Collect exists because the runtime is the only code
  that currently produces those inputs — not because they cannot be produced elsewhere.
- Why palettes make offline prediction hard: most HP2 textures are 4/8-bit indexed (ADR 0018:14). The disc stores index
  data and palettes, but the pairing (which CLUT, CSA offset, CSM1/2 swizzle, 16-vs-32-bit CLUT, TEXA AEM/TA0/TA1, alpha
  0..128 scale) is decided by game code at draw time. A palette swap (car colours, cop lights, time-of-day tints) is a
  different decoded image ⇒ a different hash; animated palettes produce one hash per frame of animation.
- What the disc actually holds (verified, docs/dump-analysis.md): one fileset `NFSHP2/ZDIR.BIN` + `ZZDATA.BIN`, already
  parsed by `assets-pipeline` (zdir.h, LZC decoder, unpacker). 65 files classified `texture-pack` by magic `0xB0300001`
  (fileset.cpp:112), 191.8 MB: `CARS\TEXTURES.BIN`, `GLOBAL\HUDTEX.BIN`, `GLOBAL\DYNTEX.BIN`, `FRONTEND\TSELECT.BIN`,
  `TRACKS\TEX<n>LOCATION.BIN`/`TEX<n>TRACK.BIN`… plus 12 `.BUN` bundles (100 MB) that may embed more. Not `.fsh`/`.ssh`:
  an EA chunked container (0xB03xxxxx family). Its internal layout is **UNVERIFIED** (assets-pipeline README: "Format
  decoders: not started").
- Predictable fraction (estimate, to verify with a prototype against a Collect dump as oracle):
  - 32/24/16-bit direct-colour textures: ~100 % (hash depends only on texels + TEXA, which the pack header likely fixes).
  - Indexed textures with their own embedded palette used unchanged: high (expected the majority of track/HUD/frontend).
  - Palette-swapped / tinted / animated CLUTs (car paints, `DYNTEX`, lights, fades): only if the swap rule is reproduced.
  - Runtime-built content: excluded already (GPU-drawn textures are not hashed, gs_gpu.cpp:989), plus CPU-composited
    images, fonts rendered into GS memory, movies (noPack): **not predictable** from disc files.
  - Edge cases that change the decoded texels: TW/TH larger than the stored image (garbage rows hashed), partial
    uploads, CLUT loaded in CSM2, textures sharing pages. Realistic target: 70–90 % of on-screen texels, never 100 %.

## 2. Alternatives
(a) **Real-time GPU upscale at upload.** On first sight of a hash, a D3D11 compute pass (xBRZ 4x, ScaleFX, or a small
  ESRGAN-class model, e.g. Real-ESRGAN-compact / "anime" 2-4 MB via DirectML or hand-written CS) upscales the decoded RGBA,
  BC7-compresses on GPU or CPU worker, writes it into the existing prepared cache (tex_cache). Zero manual steps; palettes are
  irrelevant (it works on whatever was decoded). Cost: first-sight hitch (xBRZ ~0.2 ms per 256², ML ~5-30 ms ⇒ must be
  async: draw the original, swap when ready — the pending path already exists, gs_gpu.cpp:999). Quality: xBRZ/ScaleFX good
  for HUD/text/flat art, poor on photographic track textures; small ML models are in between Lanczos and offline x4plus.
(b) **Launcher batch extraction from the ISO + offline upscale.** New `assets-pipeline` decoder for the 0xB0300001 packs
  (+ bundles), unswizzle PSMT4/8/16/32, apply the embedded palette + default TEXA, reproduce `texpack::Hash` bit-exactly
  (link the same function), emit `<hash>-<w>x<h>.png` into dump\, then the existing Make → Prepare. Zero gameplay needed;
  one launcher job after "prepare disc". Requires reverse engineering the container and validating keys against a Collect
  dump (hash hit-rate report). Misses swaps/animations/runtime images (see §1).
(c) **Pre-generated HD pack by stable hash.** Technically trivial (keys are stable by design, "never change it",
  texture_pack.cpp:250) but the content is derived from EA's textures ⇒ cannot be in our repo/release. Only as user- or
  community-made packs that the launcher can import from a path the user chooses. Not an answer for "fresh install".
(d) **Hybrid.** (b) for the bulk at install + **auto-collect** (dump stays on by default, no `collect=1`, throttled,
  deduplicated against the prepared cache) + a **background upscaler** that processes newly seen hashes (GPU path (a) in
  the game for immediate quality, optional offline Real-ESRGAN pass by the launcher later that overwrites with best quality).
  The cache converges to full coverage during normal play with no explicit step.

## 3. Comparison
| Approach | New-PC experience (zero manual steps?) | PS2 CLUT/palette handling | VRAM, disk and FPS impact | Implementation complexity |
|---|---|---|---|---|
| Today: Collect → Make → Prepare | No: play everything with collect=1, then 2 launcher jobs | Perfect (keys come from real draws) | Disk: PNG dump + BC7 cache; VRAM 4x-16x per texture; FPS neutral after Prepare | Done |
| (a) Runtime GPU upscale at upload | Yes | Perfect (works on decoded RGBA, swaps/animations included) | First-sight async cost (xBRZ negligible, ML 5-30 ms on a worker/GPU queue); cache grows on disk; same VRAM as packs; tiny FPS cost only during new-texture bursts | Medium (xBRZ/ScaleFX CS: low; ML via DirectML/ONNX: high, adds a runtime dependency) |
| (b) ISO batch extraction + offline upscale | Yes after one automatic launcher job (minutes to ~1 h with Real-ESRGAN on GPU) | Partial: embedded palettes only; swaps/animated/runtime images missed | Same as today; no in-game cost | High: unverified container RE, unswizzle, exact TEXA/TW/TH reproduction, hit-rate validation |
| (c) Pre-made HD pack | Only if the user obtains a pack | Perfect for what the pack covers | Same as today | Low for us (import UI), but cannot be shipped by the project (copyright) |
| (d) Hybrid (b) + auto-collect + background upscale (a) | Yes; quality converges as you play | Complete: (b) covers the bulk, runtime covers the rest | Install job disk/time; occasional first-sight upscale; FPS neutral in steady state | High overall, but each phase ships value alone |

## 4. Recommendation — definitive architecture (AWAITING THE OWNER'S APPROVAL before any planning or implementation)
Converge on (d), built in phases so the user-visible goal ("no Collect step") lands first:
- **Phase 1 — Auto-collect + background upscale (no disc RE).** Remove `collect=1` as a user concept: the game always
  queues unseen hashes (already deduplicated vs the prepared cache), a worker upscales them with a fast GPU path (xBRZ or
  ScaleFX compute for alpha-cut/HUD art, Lanczos+sharpen fallback for photographic textures), BC7-encodes and appends to the
  prepared cache; the replacement swaps in through the existing pending path. Launcher keeps "Make HD (best quality)" as an
  optional Real-ESRGAN refinement over everything seen so far. Result: fresh install ⇒ HD from the first race, improving
  over time; full palette correctness; no copyrighted material anywhere.
- **Phase 2 — Optional ML runtime upscale.** If Phase 1 quality on track textures is not enough, add a compact ESRGAN-class
  model on the GPU (DirectML), still async and cached; evaluate against Real-ESRGAN x4plus offline output.
- **Phase 3 — ISO pre-extraction (b).** Decode the 0xB0300001 packs with `assets-pipeline`, emit keys with the same
  `texpack::Hash`, run Real-ESRGAN in the launcher's "prepare disc" step. First gate: a prototype hit-rate report vs an
  existing Collect dump; proceed only if ≥70 % of collected hashes are reproduced. Covers the bulk at best quality before
  the first race; Phase 1 remains the fallback for swaps/animations/runtime images.
- (c) stays a user-import feature only (launcher "Import pack from folder"); never distributed by the project.
- Keep the hash definition frozen (texture_pack.cpp:250): all phases share it, so existing user packs stay valid.
