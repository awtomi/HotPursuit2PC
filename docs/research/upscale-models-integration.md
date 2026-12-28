# Multi-model texture upscaling: integration spec

Status: design only (no code changed, nothing run; no GPU). Anchors are file:line at commit f973af8.
Evidence base: `.cache/scratch/upscale-compare/` (24 samples, `samples.csv`, sheets `sheet_*_v2.png`), `<workspace>\upscale-models\README.md`.

Findings to preserve: x4plus best for signs/UI/fonts/car panel lines; 4xNomos8kSC best for vegetation/asphalt/car paint, weak on brick tilers;
Lanczos safest for smoke/sky/soft-alpha sprites; x4plus needs wrap padding on tilers; Nomos fp16 on GPU vs fp32 CPU = 33.8 dB (visually fine).

## 1. How models are found today

- `hp2-texup` option `--model <name>` (default `realesrgan-x4plus`, `native/src/texup_main.cpp:562,571`), plus `--tool <realesrgan-ncnn-vulkan.exe>` (:570).
- `RunTool` (`texup_main.cpp:226-235`) builds `"<tool>" -i <in> -o <out> -n <model> -s 4 -f png -m "<tool dir>\models" [-g N] -j L:P:S -t tile`.
  So the model dir is ALWAYS `<tool exe folder>\models` and the files are `<model>.param` + `<model>.bin` there. Scale is hard-coded `-s 4` (the 2x/8x
  scales are made from the 4x result: header comment :16, :1187).
- Launcher: `FindRealesrgan` (`launcher/src/tasks.cpp:604-612`) returns the exe from `<launcher dir>\tools\realesrgan` or the user-picked
  `Config.esrganFolder`; requires only `models\` to exist. `StartHdGenerate` (:826-916) passes `--filter auto --tool <exe> --tool-gpu fast|auto`,
  never `--model` (x4plus implied). `esrgan_import.cpp:407` validates `realesrgan-ncnn-vulkan.exe` + `models\realesrgan-x4plus.{param,bin}`.
- Where Nomos must live: `<tool folder>\models\4xNomos8kSC-x4.param` and `.bin` (today's code), run with `--model 4xNomos8kSC-x4`. The README run
  (`-n 4xNomos8kSC-x4 -s 4 -t 256 -g 0`) proves `-s 4` is enough; the name only has to equal the file basename. The `-x4` suffix is our converter's
  convention, not required by the tool. Builder must still confirm the tool's name-based default pre-padding (it keys some behaviour on the model name)
  by comparing a Nomos tile output against the existing 24 sample outputs (already produced with the same command: expect identical).
- PROBLEM: `Import` (`esrgan_import.cpp`, `StartEsrganImport` tasks.cpp:614-660) replaces the whole `tools\realesrgan` folder (previous one goes to
  Recycle Bin/backup). Extra models placed inside it would vanish on re-import. Therefore: keep user-added models OUTSIDE the tool folder, in
  `<data root>\upscale-models\<name>.{param,bin}`, and give `RunTool` a per-model models dir (`-m` is per process, so each model's process just gets a
  different `-m`). Lookup order for model `M`: `<data>\upscale-models\M.param` first, then `<tool>\models\M.param`. x4plus keeps resolving in the tool
  folder. Both Nomos files are plain ncnn so no tool change is needed.
- hp2-texup has no data-root concept today; the launcher passes it: new `--models-dir <path>` (default none = tool\models only).

## 2. Licence and distribution

- Nomos8kSC: CC BY 4.0 (Helaman). Converted ncnn param/bin is an adaptation: allowed, but needs attribution, a link to the licence and a notice that
  changes were made (format conversion). Size: `.bin` + `.param` ~64 MB (67,010,245 B for the .pth; ncnn fp32 bin is about the same; the 194 MB
  folder in the scratch tree is mostly pnnx intermediates and must NOT be shipped). SHA-256 of the .pth: 07A7CCD6...0B1D (README).
- Fact that decides it: Real-ESRGAN itself is NOT shipped today. The launcher states "Real-ESRGAN is not included with the game: you install it yourself"
  (`launcher/src/main.cpp:2861-2865`, About credits :3129-3131 "Optional, not included"), the installer and release zip contain no upscaler.
- Option (a) not shipped, "Add upscale model..." imports it. Consistent with the current stance, +0 MB installer, no new redistribution obligation;
  cost: the player must obtain ncnn files, and we do not host a converted copy. Hash-verified so a wrong file is rejected.
- Option (b) ship in the installer (+~64 MB, ~doubling the download; Inno compresses fp32 weights poorly). Gives out-of-box Balanced mode only if
  the player ALSO installs realesrgan-ncnn-vulkan (still not shipped), so the benefit is half-realised. Needs attribution in About, README x6,
  THIRD_PARTY_NOTICES.md, and installer licence page.
- Recommendation: (a) now, with a hosted option later. We publish the converted pair as a separate GitHub release asset
  `4xNomos8kSC-ncnn.zip` (attribution LICENSE-NOTE.txt inside, SHA-256 listed in the launcher table). The launcher offers "Open download page" (like
  `OpenEsrganGithub`, main.cpp:1289) and "Add model...". Attribution text goes in About credits, THIRD_PARTY_NOTICES.md and the zip. Revisit (b) only
  if the owner wants a one-click install (then ship as an optional installer component, unchecked by default).
- UltraSharp / ClearReality (CC BY-NC-SA 4.0): never shipped, never hash-whitelisted, never named in UI. The import verifier is a closed allowlist, so a
  user cannot add them through the normal path either ("unknown model" -> refused unless a documented advanced override is used; recommend no override).

## 3. Category assignment

Existing machinery (reuse, do not duplicate):
- `texup::Classify` -> `Kind {Flat, Photo}` with `KindStats {equalNeighbours, transparent, partial}` (`native/src/upscale.h:44-50`), `IsFewColourFlat` (:55),
  `IsGlyph` (:66). Used at `texup_main.cpp:851-898`: glyphs and few-colour flat art go to CPU vector-style filters, Flat -> Lanczos/flat, only `Photo`
  goes to the tool (:862). `hp2-texup --classify` prints equal/transparent/partial/glyph per texture (:853-858) with no GPU.
- Per-texture record: `.quality` (`hd_quality.h:1-34`): key `HASH-WxH`, scale, class (glyph|fewcolour|flat|photo|cpu-tiny), result, device, encoder.
- Wrap test: `WrapStats`/`WrapBroken`/`SeamlessWrap` (`texture_pack.cpp:940-1013`, `texture_pack.h:130-138`): measures wrap step vs inner step per axis.
  Reusable as a "tiler" feature (move the pure maths into a header shared by texup).
- NOT existing: no per-texture dump metadata (the dump is `HASH-WxH.png` only: no TEX0/TEXA/wrap mode/CLUT flag/usage). The wrap mode (REPEAT vs
  CLAMP) would be the best tiler signal but is not recorded; capturing it needs GS-side logging (out of scope, mention as a later improvement).

Proposed classifier `texup::PickModel(bgra,w,h) -> {Std, Nomos, Lanczos}` (new `native/src/upscale_class.{h,cpp}`, pure, CPU, runs in the existing parallel
prepare stage at `texup_main.cpp:851`). Deterministic cascade, first match wins, over statistics all already computed or one pass:
1. Override table (below) for the hash.
2. `IsGlyph` or `IsFewColourFlat` -> unchanged CPU path (no model). Not in scope of model choice.
3. Soft-alpha/sky -> `Lanczos`: `partial >= 0.25` (already the Flat rule in Classify: smoke/glows), OR (`sky`: `w >= 256 && sat < 0.45 &&
   low horizontal gradient energy && wrapx <= 1.5` with luminance mean above 90) - tune on s17/s18.
4. UI-ness -> `Std`: `equalNeighbours >= 0.35` (flat regions) OR distinct colours (4-bit quantised) <= 64 OR `w <= 128 && h <= 64` (rails/signs like s08) .
5. Tilers: `wrapx <= 1.5 && wrapy <= 1.5` (smooth wrap on both axes) with high edge density and low saturation -> `Std` (Nomos invents patterns on brick
   tilers, s21-s24).
6. Vegetation -> `Nomos`: share of texels with G > max(R,B)+8 `>= 0.35` and `partial >= 0.05` OR transparent share in 0.15..0.6 with green > 0.25 (s03-s05).
7. Asphalt/paint -> `Nomos`: saturation mean `< 0.20` and luminance stddev `< 40` and `equalNeighbours < 0.15` (road s01/s02, mid-grey, low variance); car:
   `w*h >= 128*128` with `equalNeighbours < 0.25` and not caught above (s06/s07 paint).
8. default -> `Std` (unknown stays x4plus, bit-identical to today).
Honest status: I could not run the statistics over the 24 samples in this read-only session (script execution was denied), so the numbers above are
starting points, not measured. Brief 1 must add `hp2-texup --classify-models <dir>` (prints the stats and the chosen model for each file of a folder, CPU only), run it on
`.cache/scratch/upscale-compare/orig`, tune the constants until 24/24 match `samples.csv` mapping (road,foliage,car -> Nomos; rail_sign,ui_font,ui_panel,
tiling -> Std; sky,softalpha -> Lanczos), and record the thresholds in a table with a unit test per sample (copy the 24 samples as 24 numeric rows of
stats, not images, so tests need no ROM-derived files). Keep rule order simple; avoid >1 free constant per rule (overfit risk with 24 samples; also
hold out by re-running on the full dump classes before shipping).

Override file `<data root>\hp2-upscale-classes.txt` (user-editable, ASCII, `#` comments, one rule per line, whitespace separated):
```
# hp2-upscale-classes v1
<HASH16>            <model>        # exact texture; HASH16 = hash part of HASH-WxH, 16 hex digits
<HASH16>-<W>x<H>    <model>        # exact size variant
*-<W>x<H>           <model>        # optional: every texture of that size (rare)
```
`<model>` is one of `std`, `nomos`, `lanczos` (alias `x4plus`, `nomos8ksc`), `auto` (ignore override). Unknown words are ignored with a log line. Parse in a
pure header `upscale_overrides.h` (like `hd_quality.h` Parse: never trust beyond the line). Precedence: override > classifier > default `std`. If the
chosen model is not installed, fall back std -> lanczos and record `result=missing-model`.

Feeding the batch pipeline (`texup_main.cpp:899-1150`): add `std::string model` to `Job`. After the prepare stage, `forTool` is stably partitioned by
model and the existing GPU stage runs once per model group: ONE tool process per model per run (as today, one process per folder run; the group's input
folder is named after its first item, :1041). Concretely wrap the pipeline invocation in `for (group : groups)` and make `hooks.gpu` use `group.model`
and `group.modelsDir` instead of the captured `model` (:1080,:1127). The retry ladder (`texup_health.h:72-88`, `PlanRetry`, f973af8 device-lost handling)
is untouched: it operates inside `hooks.gpu` on the group's ids, rung 1..3 re-run the SAME model with safer `-j`/chunks; only after the last rung do
textures fall to Lanczos (`lanczos-fallback`). Verdict probe (gpu-verdict.ini) runs only in the first group; later groups reuse the chosen device.
`Lanczos` group = CPU path (no tool), same code as :890-891. Brightness judge (:1004-1170) runs per result unchanged (both models behave alike; Nomos
fp16 differences are small, check on the sample set that `rejected` never triggers).
Wrap padding for tilers (Std on tilers): currently handled after the fact by `SeamlessWrap` in the game (texture_pack.cpp:363,419). Optional improvement:
in `writeInput` pad wrapped 8 px on each side for tiler-detected textures and crop 32 px after (GPU needed to verify). Not required for v1.

Quality record: new `result` values `esrgan` (std) and `esrgan-nomos`, `class` unchanged; no format change (`hd_quality.h` Parse accepts any word). Add
`kEncoderVersion` bump ("texup-0.6.0") only if the Standard method output changes (it must NOT: keep Standard bit-identical).

## 4. Launcher UI

- Setting: `[textures] hd_upscaler = standard|balanced|nomos|lanczos` in launcher/hp2native ini (new key; missing = `standard`). Read in main.cpp next to
  `esrganGpu` (tasks.h:52, main.cpp:4024,4545) as `Config.upscaler`. Default `standard` is bit-identical: no `--models-dir`, no classifier, no override.
- HD Textures page: new dropdown row "Upscaling method" next to the GPU row (`row(kTexGpu, 6, ...)` main.cpp:2719; add `kTexUpscaler` to the enum :119,
  `OpenDrop` at :4985, apply at :4545 like kTexGpu; mind the fixed row y-offsets 288+dyU: Generate/Guide rows shift by one row, see :2730-2732).
  Options (6 languages: English, Espanol, Portugues (Brasil), Francais, Deutsch, Italiano - `native/src/i18n.cpp:1501`; rows are 6-tuples like :429):
  - "Standard (Real-ESRGAN x4plus)" - signs, UI, fonts; current default.
  - "Balanced (per texture type)" - x4plus + Nomos8kSC + built-in filter by texture type.
  - "Nature (Nomos8kSC everywhere)" - best for vegetation/asphalt/paint, weaker on brick patterns.
  - "Fast (built-in filter only)" - Lanczos, no GPU.
  Each dropdown item shows an installed marker: ` - not installed` (greyed, not selectable) when its model files are absent, so Balanced/Nature need
  Nomos. Nomos installed state is computed once at page open (`FindUpscaleModel`, new in tasks.cpp next to FindRealesrgan).
- "Add upscale model..." button in the Advanced group (beside Real-ESRGAN Folder :2779 and Import :4346 region): file chooser for a folder or zip
  (reuse `esrgan_import.cpp` zip reader and `Sha256Hex` :92 / `IsKnownOfficial` :95). New allowlist table `kKnownModels[] {name, file, size, sha256}` (param + bin hashes)
  in a new header `upscale_models.h`; unknown hashes refused with a clear toast (no override, so NC models cannot slip in by accident). Installs atomically
  (`.part` then rename) into `<data>\upscale-models\`. Status shows "Nomos8kSC 4x (CC BY 4.0, Helaman): installed".
- Labels fit: all new strings go through `hp2style` label-fit (`native/src/label_fit.h`; shrink to 78 %, then ellipsis); add them to `test_label_fit` six-language
  coverage so none overflows the dropdown width. Keep dropdown labels <= 26 chars in English and check de/fr.
- Estimated time (`launcher/src/hd_estimate.h`): throughput is per output Mpx, calibrated on x4plus. Nomos8kSC and x4plus are both RRDBNet (same block count and
  width, same ncnn cost; this is an inference from the architecture, not measured: measure it in brief 5). So Standard/Nature use the existing
  constants; Balanced multiplies only the share of pixels that go to the tool; Fast = 0 GPU share (CPU Lanczos, a few Mpx/s per thread). The estimator
  needs the same classifier counts: have `--classify-models --progress` emit a plan line `plan models std=N nomos=M lanczos=K px=...` once, and extend
  `hdprogress::Plan` (hd_progress.h) with per-model pixel shares; before the first run use the 60/25/15 prior.
- Storage page (`launcher/src/storage.h`): models live in `<data>\upscale-models\` -> add the folder to category `HdTextures` classification
  (`ClassifyRelative`, tests in `test_storage.cpp:39`) and to the "deletable" list ONLY as individual `*.param/*.bin` files the launcher installed (user
  data, recycle bin, never silent). Report their size ("Upscale models 64 MB").
- Generation cache key (so switching regenerates only what is needed). Today `generated.ini` holds `scale,count,disc,extractor`
  (`tasks.cpp:935-940`) and per-file `.quality` decides re-make (`hdquality::ShouldRetry` :158-164). Add `upscaler=<method>` and `models=<list with sha>`
  to `generated.ini`. When the method changes the launcher shows "Generate Again" (as for scale, ADR 0026) and runs `--upgrade --retry-model-change`:
  texup compares each texture's recorded `result` (esrgan / esrgan-nomos / low / cpu classes) with the model now wanted by `PickModel`; only textures whose
  wanted model differs are redone (the old PNG goes to `_to_delete\<k>x` via `MoveToDelete` :168). glyph/fewcolour/cpu-tiny never change. Switching
  Standard -> Balanced therefore regenerates only the vegetation/asphalt/paint/sky/soft subset (est. 25-45 % of textures, to be measured), not all.
- Prepared BC7 cache (ADR 0024, `tex_cache.h`): entries are keyed by hash and invalidated by the PNG's stamp (path, size, write time; tex_cache.cpp:65, texture_pack.cpp:189,
  tex_cache_build.cpp:210). A regenerated PNG gets a new write time, so only those entries rebuild (`--prebuild` runs after Generate, tasks.cpp:929). No
  `kEncoderVersion` bump needed for a model change; bump it (`tex_cache.h:29`) only if the encoder itself changes. Add the method name to the cache header
  fingerprint? Not needed: the stamps cover it.

## 5. Work breakdown (<=5 briefs, builder/Sonnet; Opus reviews each)

1. Classifier + overrides + tests (no GPU). Files: new `native/src/upscale_class.{h,cpp}`, `native/src/upscale_overrides.h`, extract the pure part of
   `WrapStats` from `texture_pack.cpp:940` to a shared header, `native/tests/test_upscale_class.cpp`, `hp2-texup --classify-models` in `texup_main.cpp`.
   Accept: 24/24 sample stat-rows map to the expected class; override parse tests incl. garbage lines; `tools/build.ps1 -Preset dev` 55+N tests pass. ~3 h.
2. Per-model group pipeline in texup (needs GPU approval for the real run; unit logic testable without). Files: `texup_main.cpp` (Job.model, grouping, `RunTool`
   models dir, `--models-dir`, `--method standard|balanced|nomos|lanczos`), `texup_health.h` untouched, `hd_quality.h` (result words), extend
   `native/tests/` for the grouping function (pure function `PlanGroups(jobs,method,installed)`). Accept: `--method standard` output file list/hash identical to today on a
   fixed folder (CPU Lanczos run comparison without GPU); retry ladder tests unchanged. GPU validation: one 24-sample run per method, device-lost ladder
   exercised via the existing fake-tool tests. ~4 h + 1 h GPU.
3. Model library + import (no GPU). Files: new `launcher/src/upscale_models.h` (allowlist `kKnownModels`), `tasks.cpp` (`FindUpscaleModel`, `StartModelImport`
   reusing `esrgan_import` zip reader and `Sha256Hex`), `tasks.h`, `launcher/tests/test_upscale_models.cpp`, `storage.h` + `test_storage.cpp`. Accept: valid pair
   installs atomically; wrong hash, NC model hash, traversal names, truncated bin refused; Storage counts it. ~3 h.
4. Launcher UI + i18n + estimate + cache key (no GPU; screenshot check via `run-launcher.ps1 --script` on the TV per project rules). Files: `launcher/src/main.cpp` (row,
   dropdown, button, installed markers, About/credits text), `native/src/i18n.cpp` (~12 strings x 6 languages), `tasks.cpp` (`StartHdGenerate` args, `generated.ini` keys),
   `hd_estimate.h`, `hd_progress.h`, `launcher/tests/test_label_fit.cpp`, `test_hd_eta.cpp`. Accept: label-fit test passes for all 6 languages; Standard path args
   identical to today (string test of the command line); switching method shows Generate Again. ~4 h.
5. Quality evaluation + docs (GPU approval needed). Run Standard, Balanced, Nature, Fast on the 24 samples with `make-sheets_v2.ps1` (same sheets), score per class
   (side by side), measure time per method for the estimator, confirm Nomos/x4plus speed parity, decide the unresolved thresholds. Update ADR (new ADR 0036),
   THIRD_PARTY_NOTICES.md, README x6 (attribution), CHANGELOG. ~2 h + 1 h GPU.
Order: 1 -> 3 (parallel) -> 2 -> 4 -> 5. Briefs 1, 3 and 4 validate fully without GPU; 2 and 5 need the owner's explicit yes (GPU, `lms unload --all` first).
Total estimate: ~17 agent-hours (14 builder + 3 review/GPU).

## 6. Risks

- Thresholds overfit to 24 samples -> wrong model on some textures. Mitigation: default x4plus, override table, evaluate on the larger dump set in brief 5, ship
  Balanced as non-default until reviewed.
- Nomos on tilers invents patterns; seams: rely on classification + `SeamlessWrap` (existing) and optional wrap padding; keep tilers on Std.
- fp16 drift (33.8 dB) may produce occasional black/NaN output on some drivers: the brightness judge and retry ladder already cover; add Nomos to the
  gpu-verdict probe key (`esrgan::VerdictKey`) so one bad model does not block x4plus.
- Import swaps tool folder: solved by keeping models outside it; the allowlist must be updated if the converted file changes (document the conversion recipe and hash).
- Licence slip: UltraSharp/ClearReality must never appear in tables, README or UI; test that the allowlist contains only CC-BY-4.0/permissive entries.
- Model run time may differ per tile size (`-t`) and VRAM: the usage presets (hd_gen_usage.h) are calibrated on x4plus; confirm Nomos fits the same `-t`.
- Two tool processes per run (Balanced) double model-load/shader-compile time (a few seconds each) and doubles the chance of a device-lost event per run: the
  retry ladder is per group, and groups run sequentially.
- UI row insertion shifts fixed y-offsets in the HD page (main.cpp:2719-2732); layout tests (`test_layout.cpp`) and 6-language screenshots required.
- Per-texture result words are new: older launchers/pack readers ignore unknown `result` strings (`ShouldRetry` treats them as final), which is safe.

## 7. What to measure

Per class (road, foliage, car, rail_sign, ui_font, ui_panel, sky, softalpha, tiling; 2-4 samples each): same sheets as this session (`make-sheets_v2.ps1`, side by side
original / Std / Nomos / Lanczos / Balanced choice), owner rates the better one per class; classifier accuracy (24/24 target, then spot-check 100 random dump textures by
eye); seconds per output Mpx per method on the 5070 Ti (Nomos vs x4plus parity), full-run time Standard vs Balanced for the real texture set; count of textures
changed by Standard -> Balanced; `rejected` and device-lost counts per model; size of `replace\disc` and the prepared cache per method.

## Converting the Nomos8kSC .pth yourself (direct .pth import)

The launcher only installs the ncnn pair `4xNomos8kSC-x4.param` + `.bin`. If you have the original PyTorch file (`4xNomos8kSC.pth`, 67,010,245 bytes,
SHA-256 `07a7ccd6443d012d528999cd77e40c7d265aaf1f656c499b37936e49603a0b1d`) you can let the launcher convert it (**Add model...**, pick the `.pth`) or run the
script by hand. Nothing is downloaded or installed for you.

Prerequisites (yours): Python 3 with `torch` and `spandrel` (pytorch.org, pypi.org/project/spandrel) and the `pnnx` executable (github.com/pnnx/pnnx releases or the
ncnn project). In the launcher, set `python_path` / `pnnx_path` under `[textures]` in `launcher.ini`, or put them on `PATH`; they are looked up only when you
click, never at start-up. Any other `.pth` is refused (closed allowlist by SHA-256 + size).

By hand:

    pwsh tools/convert-pth-to-ncnn.ps1 -Pth D:\models\4xNomos8kSC.pth -OutDir D:\models\out [-Python <python.exe>] [-Pnnx <pnnx.exe>]

It checks the .pth hash, loads it with spandrel, `torch.jit.trace`s a fixed 1x3x64x64 input (`tools/convert_pth_to_ncnn.py`), runs `pnnx ... inputshape=[1,3,64,64] fp16=1`,
renames the result to `4xNomos8kSC-x4.param/.bin` in OutDir and prints sizes and SHA-256 next to the pinned values. Intermediates stay in `OutDir\.pnnx-work`
(delete when done). The .pth is never modified. Exit codes: 0 identical to the pinned pair; 10 converted, bytes differ from the pinned pair; 11 converted but the .pth is
not the reference; 1 bad arguments; 2 .pth unreadable; 3 python missing; 4 torch/spandrel missing; 5 pnnx missing; 6 load/trace failed; 7 pnnx failed.

Expected sizes (pinned pair): `.param` 102,765 B, `.bin` 33,424,520 B. **Discrepancy:** section 2 above says "~64 MB"; that is the size of the `.pth` (fp32). The pinned
`.bin` is about 33 MB because pnnx stores fp16 weights (`fp16=1`, its default). Both are consistent; a real run must confirm the exact byte counts (untested here).

In the launcher the .pth route runs the script hidden (15 minute cap), stages under `<data>\tmp`, and installs into `<data>\upscale-models` when the SOURCE hash matched the
allowlist and the pair is plausible (`.bin` > 1 MB, `.param` starts with `7767517`). If the bytes differ from the pinned pair a note `4xNomos8kSC-x4.converted.ini`
(`source_pth_sha256`, `converted=1`) is written and the upscaler card shows "Converted locally"; equal bytes are a normal pinned install.
