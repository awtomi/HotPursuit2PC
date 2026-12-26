# Batched / atlas texture upscaling: analysis (2026-12-11)

Question (owner): separate the textures by category, pack them into a few big files (atlases), upscale those, split them back, to use
the full GPU/CPU. Hardware: RTX 5070 Ti, 9850X3D-class CPU, 16 logical threads, local only. Analysis only: nothing was run.

Legend: **[M]** measured/recorded in repo, docs or logs; **[C]** read from code; **[E]** estimate (assumptions stated); **[R]** recollection
of the realesrgan-ncnn-vulkan source (not re-read here; verify before relying on it).

## 0. Headline (premise correction)

The brief and `.claude/HANDOFF.md` lines 30-41 describe v0.5.1. The shipped code is already past that:

| HANDOFF v0.5.1 TODO | Current state |
|---|---|
| PhysicalCores bug (texup_main.cpp:507-508, tasks.cpp:604) | Fixed in v0.5.1 (CHANGELOG 0.5.1): `texup_main.cpp:566` uses `hw::LogicalCpus()`; preset Maximum = min(90% of logical, logical-2) = 14 on 16 [C hd_gen_usage.h:96-99]. `PhysicalCores()` survives only for the launcher profile (launcher/src/main.cpp:837). `tasks.cpp:604` is now `FindRealesrgan`. Launcher passes `--threads` explicitly (tasks.cpp:899, 927). |
| Maximum `-j 2:4:2` | Now `-j 4:4:6` (CHANGELOG 0.5.1; hd_gen_usage.h Maximum branch; ADR 0033). |
| Serial global phases, GPU idle in CPU phases | Replaced by a streaming pipeline (v0.5.3): `hd_gen_pipeline.h`. |
| One tool process per batch of 64 | v0.5.3: ONE tool process per run over a whole folder (up to 4096 textures / 256 Mpx; hd_gen_usage.h kMaxRunItems/kMaxRunPixels). |

So option (A) "folder batch" is **already the product**. What the session measured (2.4 s/image, ~1 s of it process start + model load,
~2.2 h for 3275 textures) is the cost of the per-file comparison workflow, not of Generate. The remaining questions are (B) and (C), and
whether the shipped pipeline already saturates the GPU. The latter cannot be answered from the repo: see section 6.

## 1. Current pipeline map

Launcher job `StartHdGenerate` (launcher/src/tasks.cpp:826) runs three `hp2-texup` steps under one progress bar (5% / 80% / 15%):

1. `--extract <disc> <textures\disc> --threads N` (tasks.cpp:899): decodes the game's textures from the disc packs to `<hash>-<w>x<h>.png`
   (ADR 0026). CPU only, parallel (texup_main.cpp:439 pool).
2. Generate (`hp2-texup <dump> <replace> --scale S --filter auto --tool <esrgan> --usage U --threads N ...`), texup_main.cpp:
   - read/classify: `ParallelForIndex` over candidates (:787), `texup::Kind` Flat/Photo, glyph detection (`IsGlyph`, ADR 0027),
     few-colour vector upscale, tiny (<16 px) Lanczos on CPU (:809-842). CPU, parallel.
   - Photo textures go to the tool: input prep = `OpaqueFilled` (colour bled under alpha-0, alpha forced 255; :968), PNG write.
   - GPU stage `RunTool` (:213): `realesrgan-ncnn-vulkan -i <dir> -o <dir> -n realesrgan-x4plus -s 4 -f png -m models [-g N] -j L:P:S -t 0`.
     One process per run (folder mode), CreateProcess with preset priority class, 120 s no-new-result watchdog (:174), 500 ms poll.
   - CPU stage per result, on the worker threads, as soon as the file is complete (`PngFileComplete`, hd_gen_stream.h; `listReady` :996):
     `judge` (:1028: PNG decode of the 4x result, brightness guard vs Lanczos plain, reject -> retry on Safe D3D12 device in groups of 16,
     then Lanczos) and `finish` (:1050: Lanczos/bilinear alpha at 4x, `WithAlpha`, 2x halve or 8x Lanczos, PNG encode, atomic rename).
   - Next run's inputs are written (helper thread) while the current run executes (double buffer, `hooks.prepare` :1007).
   - Auto-GPU: native Vulkan device is probed by the run itself; failure -> D3D12-layer "Safe" device (~17x slower), verdict in
     `gpu-verdict.ini` (v0.5.4).
3. `--prebuild` (tasks.cpp:927): serial after step 2; decodes every replacement, `CheckReplacement`/`RestoreHiddenColour`, mips, **BC7**
   (own encoder `bc7.cpp`), writes `cache\hd-pack.hp2tc` (ADR 0024; staleness key = path+size+write time per entry). CPU, parallel.

Preset thread/-j table [C hd_gen_usage.h]: Maximum 14 threads, `-j 4:4:6`; High 12, 3:3:4; Balanced (default) 9, 1:2:2; Moderate 7, 1:2:1;
Low 4, 1:1:1; Background 2, 1:1:1 idle priority. `-t` is ALWAYS 0: an explicit tile changes output bytes (ADR 0033 [M]: -t 256 differs
in 975,447 bytes max 38 on a 256x256 sample; only -t 200 equalled -t 0 on this GPU). [R] the tool's auto tile for x4plus is 200 when the
device heap budget > ~1.9 GB, prepad 10 px; this explains the -t 200 == -t 0 result.

Data set [M, counted from `...\downloaded build\portable\textures\disc` file names, 2026-12-11]: 3275 originals, **113.2 Mpx** input
total (1812 Mpx at 4x). By input size: <=64 px² (<=64x64): 1034 textures, 2.5 Mpx (2%); <=128x128: 1261 tex, 16.7 Mpx (15%);
<=256x256: 489 tex, 23.4 Mpx (21%); <=512x512: 489 tex, 69.9 Mpx (62%); larger: 2 tex. Most common sizes: 128x128 (692), 64x64 (356),
128x64 (230), 256x256 (201), 512x256 (191), 512x320 (160).

Throughput constants [M, launcher/src/hd_estimate.h]: native Vulkan 5070 Ti, x4plus, 64 mixed textures at Maximum: ~9.5 output Mpx/s;
D3D12 layer ~0.55. Other recorded numbers: prebuild of the owner's pack: 8323 entries (7208 reused) 39.8 GB texels from 13.7 GB PNG in
165 s with 14 threads, BC7 45.6 dB mean (portable\prebuild.log). Session comparison [M, reported]: ~2.4 s/image per-file with ~1 s
launch+load.

Where time goes, shipped pipeline:
- GPU stage [E]: 1812 Mpx / 9.5 = **~190 s** if the calibration holds for this size mix. Not verified on the full set: the only
  texup.log on disk (portable\texup.log, 2026-12-02) is a no-op rerun (0 made, 3274 kept, 10.7 s).
- CPU stages overlap the GPU (streaming) [C]. CPU work [E]: PNG decode+encode of 1812 Mpx of 4x output; at an assumed 40-80 Mpx/s/thread
  decode and 10-25 Mpx/s/thread encode (zlib) it is ~100-250 thread-seconds, i.e. 8-18 s on 14 threads: well below the GPU time.
- Serial tails [C]: input write of the first run, last results after the tool exits, then step 3. Step 3 on a fresh 4x pack is the
  biggest non-overlapped block [E: 2-5 min; the 165 s above is mostly reuse].
- The tool's own pipeline: load threads decode inputs, proc threads submit tiles, save threads encode PNG with the tool's encoder
  (stb-style, [R] single zlib stream per image). Per-image fixed cost inside one process is small [E: single-digit ms]; this is
  what "folder mode" removed relative to ~1 s per process start [M].

## 2. Options compared

### A. Folder batch (one process, -i dir -o dir, -j load:proc:save) vs per-file processes
Already shipped (v0.5.3). Per-file cost = ~1 s fixed x 3275 = ~55 min of pure overhead [E from M ~1 s]; folder mode pays it once per run
(1-2 runs for this set). Bit-identical to the older batch mode [M, CHANGELOG 0.5.3]. Nothing to build. Possible tuning only: -j (try
4:4:6 vs 3:4:8 etc.), see section 6.

### B. Category-aware batching (model per class)
Idea: partition textures by class, one tool run per model (x4plus for signs/UI/fonts/car panels; Nomos8kSC for vegetation/asphalt/car
paint; Lanczos for smoke/sky/soft alpha; wrap-padded input for tilers). Each model loads once.
- Speed: ~neutral. Extra runs cost 1-2 s each [E] (process + model + shader pipeline compile; ncnn pipeline cache is per process).
  3-4 runs instead of 1-2 = <10 s on a ~200 s job. Lanczos class is faster (CPU, no GPU). Nomos8kSC is an ESRGAN-family 4x model
  [E: similar cost to x4plus; it must exist as an ncnn .param/.bin pair: not determined whether the session converted one].
- Code shape: `PlanBatches` (hd_gen_usage.h) groups by size; add a leading key `modelId` so a run never mixes models, and `hooks.gpu`
  already receives the ids (texup_main.cpp:1013), so the model is a per-group argument to `RunTool` (:213 already takes `model`).
  Today `--model` is a single global (default realesrgan-x4plus) and class decisions are only Flat/Photo/glyph (texup_main.cpp:809-842):
  a vegetation/asphalt/paint/sky/smoke classifier does NOT exist in the repo [C]; the per-category results exist only as session
  comparison data. A class needs a decision source: hash lists (the 3275 names are stable per disc: a static table keyed by hash is
  deterministic and testable) or heuristics. A hash table is the safer route.
- Wrap padding for tilers: pad 16 px each side with wrapped content (as `tools/upscale_prep.cpp` did; removed from the repo; in git history before 4b0837a), upscale, crop 64 px at 4x.
  Cost in extra pixels = ((w+32)(h+32))/(wh): 128x128 +56%, 64x64 +125%, 256x256 +27%, 512x512 +13% [C arithmetic]. Apply only to a
  tiler list (asphalt, vegetation sheets, ...). Not derivable from the pixels alone [not determined how to detect tilers
  automatically; the game gives no flag. Crop keys / PadToFull in texture_pack.cpp:244, :371 are about runtime lookup, not tiling].
- Quality is the gain, not time. It is independent of A and C and can ship alone.

### C. Atlas packing (many textures per big sheet)
Pipeline: pack (shelf/maxrects, tile-aligned positions) -> manifest {hash, x, y, w, h, gutter, scale, alpha plan} -> upscale sheet
(tool tiles it internally) -> split by manifest x4 -> alpha separately (alpha is Lanczos/bilinear on the CPU today, `WithAlpha`;
unchanged, per original) -> encode each result.
- Gutter: must cover the part of the network's influence that matters. The tool itself accepts prepad 10 at tile borders [R], so
  16-32 px gutters are consistent with the quality it already tolerates; the true receptive field of RRDB-23 is far larger [E], so
  contamination from a neighbour is reduced, not eliminated. Gutter content: wrap-padded for tilers, edge-replicated for others, never
  the neighbour or black (black/neighbour colour bleeds into the borders: the rejected-brightness guard would not see it).
- Extra pixels from gutters (separate gutters G=16 per side): 32x32 x4.0, 64x64 x2.25, 128x128 x1.56,
  256x256 x1.27. Shared gutters between neighbours halve this at best. Size-class where atlas could help (<=128x128 = 1034+1261 tex,
  19 Mpx = 17% of pixels) is exactly where gutters cost most. Net extra GPU work [E]: +10 to +25 Mpx input on 19 Mpx.
- Limits: a 4096x4096 atlas = 16.8 Mpx in -> 16384x16384 out = 268 Mpx = 1 GiB RGBA8 in RAM for the tool's output buffer plus the
  same again while its save thread encodes [E]; PNG encode of such a sheet is one serial zlib stream (tens of seconds [E]) while folder
  mode encodes 6 images in parallel (-j ..:6). Vulkan memory is not the limit (the tool tiles; ADR 0033 estimate ~768 B per input
  texel per resident tile, with tile ~200 only ~30 MB). Practical atlas size: 2048x2048 in (4.2 Mpx, 8192² out, 256 MiB) = ~27 atlases
  for 113 Mpx. 16384 px is the PNG/RAM boundary, not a GPU one [R].
- Determinism: the tool's tile grid starts at the image origin; a texture inside an atlas sees a different tile alignment than alone,
  and different border padding (the tool replicates/reflects at the image edge; the atlas gutter replaces that). fp16 and different
  summation order => results differ in low bits and slightly in structure near tile borders. Shipped bytes would change for all
  textures: **not bit-identical** to the per-file baseline, it must be accepted by criterion (section 4), and it invalidates every
  prepared-cache entry (stamp = size + write time) and `.quality` records on regeneration.
- Seam risk: a seam from tile borders inside a texture is the same risk the tool already has with its own tiles. Wrap-tiled textures
  (asphalt) are the exposure: the gutter must be wrapped content, not replicated, and the split must crop exactly at x4 multiples.
- Benefit only if the GPU is starved by small images. At 128x128 one image = 1 tile = ~16k input pixels x 4: with -j 4 proc threads the
  tool already keeps 4 images in flight [R]. Whether that saturates a 5070 Ti is unmeasured here.

Per-category atlases (the owner's wording: "separate by category, pack into a few files") combine B and C: one atlas family per
model. This is a sound structure if C is ever done; B is its prerequisite (classification, per-model runs, manifest).

## 3. CPU design (16 logical threads)

Already in place [C]: stage threads from `StageThreads(threads, ...)` bounded by RAM; judge/finish on the pool as results complete;
next run's inputs prepared ahead; bounded memory because `bgra` and `rgb` are freed per item (:1073-1075).

Proposed (smallest changes first):
1. Overlap BC7/prebuild with generation. CPU is mostly idle while the GPU works (old note: 18-30% [M]); step 3 is serial after step 2.
   Run the per-entry prepare of `prebuild` (decode, RestoreHiddenColour, mips, BC7) in `finish` right after the PNG is written, into
   an in-memory/side list, and have the final `--prebuild` only merge the index. Upside [E]: hides ~half of step 3 on a fresh pack
   (up to 1-3 min); risk: two code paths for cache entries (staleness stamps must be of the final file).
2. Keep the GPU queue fed: ensure the next run's input is ready before the current exits (exists); with runs of up to 4096 images the
   tool's load threads (-j first number = 4) feed it. If section 6 shows GPU <90% busy, test -j 6:4:6 and 4:6:6 (vary one number).
3. Thread split: GPU feeding needs ~1 core for the tool's proc threads plus 4 load + 6 save threads inside the tool (these compete with
   hp2-texup's 14 workers; 14+11 > 16): oversubscription is a candidate cause of GPU stalls. Test threads=10-12 with -j 4:4:6.
4. If atlases are ever used: decode/pack (parallel per sheet), split+crop+encode per texture in the pool (it is the same per-texture
   work as `finish`), bounded by a queue of at most 2 sheets in flight (RAM: 2 x 256 MiB + split copies).
5. Acceptance if bits change (atlas, or any change of padding/model routing): per texture PSNR vs per-file baseline >= 45 dB on RGB
   (interior), >= 38 dB worst case, alpha channel identical (it is computed from the original), and a seam metric (mean abs gradient
   across the 4x crop border and across tile lines at multiples of 4*200 vs elsewhere) within 10% of baseline; wrap tilers: |left
   column - right column| discontinuity not worse than baseline. Plus visual check of the 24 sample set.

Prerequisite "PhysicalCores fix": already done (section 0); no work needed.

## 4. Expected speedups (assumption -> falsifier)

Baseline = shipped v0.5.5 Generate at Maximum on this PC, whole 3275-texture set at 4x, step 2 only.

| Variant | Estimate vs shipped | Assumptions | Falsified if |
|---|---|---|---|
| Per-file processes (reference) | ~2.2 h [M session], ~35x slower than shipped | ~1 s per start | n/a |
| A folder batch | shipped: ~4 min step 2 [E: 190 s GPU + ~30 s tails] | 9.5 Mpx/s holds for this size mix | full-run summary: tool-running >> 190 s |
| Tune -j / threads | 0 to -25% [E] | GPU not saturated today | GPU busy >= 95% already |
| B category batching | 0% to +5% time (quality gain) | 1-2 s per extra run | per-run overhead > 10 s |
| C atlas | 0.9x to 1.1x, central ~1.0x [E] | gutters cost +10-25 Mpx on 19 Mpx of small input; big textures (62% of pixels, >=256²) gain nothing; serial big-PNG encode offsets gains | small images in folder mode reach < ~50% of large-image Mpx/s |
| BC7 overlap (section 3.1) | -1 to -3 min of total wall [E] | step 3 fresh = 2-5 min | prebuild of a fresh pack < 60 s |

Upper bound for C: at best the tiny-image inefficiency vanishes. If every image had 5 ms of fixed in-tool cost [E] that is 16 s of 190 s,
before the gutter penalty. So C cannot be a large win unless the benchmark shows a much bigger per-image fixed cost.

## 5. Smallest experiment that decides (DO NOT RUN without Tomi's yes; `lms unload --all`, `lms ps` = 0 first, GPU run)

Phase 0 (no new GPU run, no code): the next normal Generate already writes `texup.log` with "tool running (GPU busy) X s of Y s streaming
wall time" and megapixel totals. If X/Y >= 0.9 and X ~ 190-250 s, the GPU is the bottleneck and nothing below is worth it. Free.

Phase 1 benchmark script (new, under `tools\`, scratch on `D:\Claude Files\WIP\HotPursuit2PC\.cache\scratch\`), over the 24-sample set
(the one of the session comparison) plus a second set of 200 small (<=128²) textures from `textures\disc`; model x4plus, `-t 0`, native GPU:
1. per-file loop (24 processes) -> seconds, per-image seconds (this reproduces 2.4 s).
2. one folder run `-j 4:4:6` -> seconds; repeat with `-j 2:2:2` and `-j 6:4:8`.
3. one wrap-padded folder run (as upscale_prep `.pad.raw` inputs, 16 px; tool removed from the repo; in git history before 4b0837a) -> seconds, crop and compare to run 2.
4. one atlas: pack the same 24 (and then the 200) into one 2048x2048 sheet, 32 px gutters, wrap-padded, -t 0 -> seconds, split by manifest.
Measure: wall seconds, input and output Mpx/s per run, per-image PSNR of 3 and 4 vs 2 (and vs 1), max abs diff, seam metric of
section 3.5; during runs sample GPU utilization (`nvidia-smi -l 1`: a GPU/hardware query, needs Tomi's separate approval; the tool's
own wall time is the fallback). Cost: ~1-3 min of GPU, a few hundred MB written to scratch.
Decision rules: atlas pursued only if (4) is >= 1.3x faster than (2) on the small set AND PSNR vs (2) >= 45 dB and no seam. Else stop at A.

Phase 2 (only if phase 0 shows GPU idle): tune -j/threads (section 3.2-3.3) with the same folder run on the 200-texture set.
Phase 3: B (hash table of classes, per-model runs, optional wrap pad list) when the owner approves the model choices. Not speed-driven.
Phase 4: BC7 overlap (section 3.1).

## 6. Risks, UX, cache, recommendation

- Launcher UX: progress is per finished texture (`progress done total`, hd_progress.h) and works for runs and atlas alike only if an
  atlas reports per split texture, not per sheet (else progress jumps, ETA wrong; hdest constants calibrated on per-image runs). Cancel:
  kill the tool child; with atlases a cancel loses a whole sheet of work (up to 2048² input) instead of one image. Resume: shipped
  logic keeps existing replacements (rerun skips them); atlas resume must regroup only missing textures, and results from a different
  atlas partition would differ in bits from kept ones (mixed tile alignments in one pack: acceptable only under the PSNR criterion).
- Storage: atlases need scratch for input sheets (~256 MiB each at 2048²-in/8192²-out) plus the manifest; folder mode writes per-texture
  inputs/outputs, already removed per group. SSD write hygiene (global rule 3): atlas adds ~2x temp writes (sheet + split).
- Cache/hash: names `<HASH>-<w>x<h>.png` and crop keys (texture_pack.cpp:244, :371) do not change; contents do under C. Every
  prepared BC7 cache entry becomes stale (stamp = write time) so a full prebuild follows; `.quality` records need rewriting. Under A/B-only
  changes to non-tiler textures nothing changes.
- AlphaBleed (`gs_colormath.h:44`) and `OpaqueFilled` must run on the original BEFORE packing; alpha stays on the CPU path: unaffected.
- Not determined: (1) the real wall time and GPU utilization of a full 3275-texture Generate on v0.5.5; (2) whether per-image fixed cost
  in folder mode is ~1 ms or ~20 ms; (3) how the session ran Nomos8kSC (ncnn model availability, speed vs x4plus); (4) the tool's exact
  padding and tile rules in the 20220424 build (recalled, not read); (5) a classifier for vegetation/asphalt/paint/sky/smoke/tilers;
  (6) CPU per-stage throughputs (all CPU numbers above are estimates); (7) whether -j proc > 1 or window/driver changes bytes (CHANGELOG
  0.5.3 reports bit-identical to 0.5.2 [M] for the shipped settings only).

**Recommendation: NO-GO on atlas packing for speed now; GO on measuring first.** Order of work:
1. Phase 0 (free): read the summary of the next real Generate; update HANDOFF/ACTIVE_CONTEXT (stale v0.5.1 notes).
2. Phase 1 benchmark on 24 + 200 small textures (needs approval, GPU, ~3 min). If the small-image folder rate is within ~30% of large
   images, close the atlas idea and record it in an ADR addendum.
3. B only as a quality feature, via a hash-keyed class table and per-model runs, wrap-pad list for tilers, after the owner picks models.
4. BC7 overlap with generation (largest CPU-side wall time still on the table), then -j/thread tuning only if phase 0 shows idle GPU.
