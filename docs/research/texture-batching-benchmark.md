# Texture batching benchmark (Phase 1 of texture-batching-upscale.md)

Date 2026-12-11. Scripts and raw logs (not committed): `.cache/scratch/batch-bench/` (`prep.py`, `bench.ps1`, `bench2.ps1`, `compare.py`, `timing2.csv`, `psnr.csv`).

## Method
- Tool: `realesrgan-ncnn-vulkan` 20220424 build (portable folder), model `realesrgan-x4plus`, `-s 4 -g 0 -f png`, RTX 5070 Ti, `-t 0` unless stated. One unrecorded warm-up run first. Wall seconds include process start. No GPU-utilization sampling (a hardware query, not approved).
- Inputs (all converted to opaque RGB PNG so folder and atlas see identical pixels): the 24 samples of `upscale-compare/samples.csv` (0.925 Mpx; the RGB inputs of `upscale_prep`, removed from the repo; in git history before 4b0837a) + 200 random textures <=128x128 from `textures/disc` (Python `random.Random(12345)`, 2215 candidates; not in the 24). 224 images = 2.461 Mpx in, 39.37 Mpx out.
- Atlas: shelf packing, 16 px edge-replicated gutters, 2048-wide sheets -> 2 sheets (2048x1968 with 121 images, 2048x416 with 103 images); split by manifest (tile = x4 of the placed rect); compared with the folder-mode output (`-j 4:4:6`, clean run; this run is bit-identical to the per-file run, PSNR 99 dB, max abs diff 0, on the 24 samples).
- Tiler variant: the 4 tilers (s21-s24) fed as the 16 px wrap-padded inputs (`inpad`), 64 px cropped from the output.
- 3 repetitions of every variant (plus one earlier pass); the table lists the median of the clean runs.

## Timing (seconds; Min = input Mpx/s, Mout = output Mpx/s)
| Variant | Images | Seconds (reps) | Min/s | Mout/s | Speedup vs per-file (24) | Notes |
|---|---|---|---|---|---|---|
| 1 per-file, 24 processes | 24 | 43.5 / 42.6 / 43.1 | 0.021 | 0.34 | 1.0x | 1.8 s per image, exit 0, no errors |
| 2 folder 24, `-j 4:4:6` | 24 | 3.05 / 3.02 / 3.11 | 0.30 | 4.9 | 14x | 0 errors in 6 runs |
| 2 folder 224, `-j 4:4:6` (shipped Maximum) | 224 | 5.65 (clean); 4.06 / 4.11 / 5.88(first pass) | 0.44 | 7.0 | - | 2 of 4 runs had device errors (below) |
| 2 folder 224, `-j 2:4:2` | 224 | 5.56 / 5.57 (clean); 4.77 / 4.78 failed runs | 0.44 | 7.1 | - | 2 of 4 runs had device errors |
| 2 folder 224, `-j 1:2:2` | 224 | 4.15-4.36 (all 4 runs failed) | - | - | - | 4 of 4 runs had device errors |
| 3 folder, 4 padded tilers, `-j 4:4:6` | 4 | 1.88 / 1.82 / 1.84 | - | - | - | 0 errors |
| 4 atlas `-t 0`, 2 sheets, `-j 1:2:2` | 224 | 10.56 / 10.61 / 10.62 | 0.23 | 3.7 | - | 0 errors |
| 4 atlas `-t 256` | 224 | 10.84 / 10.83 / 10.85 | 0.23 | 3.6 | - | 0 errors |
| 4 atlas `-t 512` | 224 | 11.17 / 11.17 / 11.12 | 0.22 | 3.5 | - | 0 errors |

Atlas speedup vs clean folder `-j 4:4:6` (5.65 s): 0.53x (slower). Rounds that were "faster" than 5.6 s were the ones with device errors (images skipped), not valid.

## Device errors in folder mode (finding)
- Folder runs over the 224-image set print `vkQueueSubmit failed -4` (VK_ERROR_DEVICE_LOST) 128-188 times in a run, yet the tool exits 0 and writes 224 files. Output of such a run is wrong: `-j 1:2:2` (rep 3) vs the clean `-j 4:4:6`: min PSNR 1.68 dB, mean 25.1 dB, max abs diff 255.
- Frequency (4 runs per `-j`, both passes): `-j 1:2:2` 4/4 runs failed, `-j 4:4:6` 2/4 failed, `-j 2:4:2` 2/4 failed (4 runs each; the 24-image folder runs and atlas runs: 0 failures in 6 and 12 runs). Not deterministic. Clean `-j 2:4:2` vs clean `-j 4:4:6`: mean PSNR 98 dB, min 32.05 dB, max abs diff 17 (a few images differ slightly between thread configs).
- Consequence: the shipped folder mode needs output validation (the exit code is not a reliable success signal); the stderr text `failed` is detectable.

## Fidelity
| Comparison | Result |
|---|---|
| folder (clean) vs per-file, 24 samples | min PSNR 99 dB (identical), max abs diff 0 |
| padded tilers (crop 64 px) vs unpadded folder output | PSNR 29.4 / 34.0 / 29.3 / 35.4 dB, max abs diff 101 (different border context by design; not an error) |
| atlas `-t 0` vs folder, 224 tiles | min 14.6, p5 24.0, median 34.2, mean 37.2 dB; max abs diff up to 232; 192 tiles < 45 dB |
| atlas `-t 256` vs folder | min 14.6, median 34.4, mean 37.2; 190 tiles < 45 dB |
| atlas `-t 512` vs folder | min 14.6, median 34.6, mean 37.3; 190 tiles < 45 dB |

Per tile values are in `psnr.csv` (ring = outer 8 output px mean abs diff, inner = rest). Seam heuristic (ring mean > 2x inner + 1 and > 2 levels) flags 190-192 of 224 tiles: the tile borders differ from the folder output (the tool pads each lone image with its own border handling; in an atlas the neighbour/gutter content differs), and some tiles also differ in the interior (e.g. s03: ring 5.28, inner 5.28), so the atlas is not equivalent even away from the borders. Tiles that match closely (s04 66 dB, s05 85 dB) are the minority.

## Verdict
Decision rule (atlas pursued only if >= 1.3x faster than folder mode AND PSNR vs folder >= 45 dB, no seams): FAILED on both counts and on seams. The atlas is 0.53x of folder speed (10.6 s vs 5.6 s; the tool processes the 4x-larger single image with no extra parallelism), and 190+ of 224 tiles are below 45 dB. Stop at Option A (folder mode). Folder mode is ~14x faster than per-file processes on the 24 samples (3.05 s vs 43 s). Phase 2 (thread tuning) must first address the device-lost errors, which appear in folder runs with many small images and make `-j` tuning meaningless until the output is validated.

Unverified: GPU utilization (not sampled), the cause of the device loss (driver/queue concurrency; only `-j 4:4:6`/`2:4:2`/`1:2:2` tested, no `-g`/`-t` variations for folder mode), full 3275-texture Generate on the shipped launcher.

## Follow-up: device-lost handling
hp2-texup now pipes the tool's stderr+stdout into a bounded monitor (`native/src/texup_health.h`); the first failing line (`vkQueueSubmit failed`, `vkWaitForFences failed`, `vkAllocateMemory failed`, `device lost`, `out of memory`, `failed -`) stops the tool, discards the results not yet consumed and retries those textures with `-j 1:1:1`, then half-size processes, then one file per process with a 500 ms pause (3 retries max). Textures still failing use the Lanczos fallback and are reported in texup.log and by the launcher. A clean run is unchanged. The default `-j` profile was NOT changed; the root cause (and whether `-t`, TDR, fp16 or the driver is responsible) still needs a GPU test.
