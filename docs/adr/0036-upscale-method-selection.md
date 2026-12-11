# ADR 0036 - HD upscaling method: Standard (default), Balanced, Nomos, Lanczos

Status: accepted (2026-12-11). Research: `docs/research/upscale-models-integration.md`. Evidence: 24-sample run (below).

## Context
HD generation used one Real-ESRGAN model (x4plus) for every texture. On some classes it smears or tints (road asphalt) and rings on
tilers. 4xNomos8kSC (ESRGAN/RRDB, converted to ncnn) is better on photo-like surfaces. `hp2-texup` now has `--method standard|balanced|nomos|lanczos`
plus `--models-dir` (steps 1-4: classifier, allowlist/import, launcher selector, cache key).

## Decision
- **Default stays Standard** (x4plus for everything the tool handles). Balanced and Nomos are opt-in in the launcher.
- **Balanced** = per-texture classifier: road/foliage/car -> Nomos; sky/softalpha -> Lanczos (no model); tilers, fonts, panels, rails/signs
  -> x4plus. In the evaluation run it sent 20 of 24 textures through the tool and 4 to Lanczos.
- **Nomos is never shipped** (not in the repo, zip or installer). The user imports the converted pair with "Add upscale model..."; the
  launcher accepts a pair only when its size and SHA-256 match the allowlist `kKnownModels`. Only CC BY / permissive models may be listed;
  non-commercial models are never listed.
- **Attribution:** 4xNomos8kSC by Helaman (Philip Hofmann), CC BY 4.0 (the licence line recorded with the downloaded model; no separate
  licence file was in the library folder, so the author's repository text was not re-read). Entry added to `THIRD_PARTY_NOTICES.md`.

## Evidence (24 samples, 4x, `.cache/scratch/texup-method-test`, GPU run, 0 device failures)
Time: Standard 3.3 s, Nomos 3.4 s (speed parity), Balanced 5.2 s (+2.6 s model switch/prepare), Lanczos 0.3 s.
Proxies are CPU-computed per class (mean over its samples): sharp = p95 luminance gradient (higher = crisper); ring = % pixels overshooting
the source 3x3 range by >8 levels; a-edge = mean overshoot on alpha-edge pixels; seam = wrap-edge difference / interior difference
(meaningful for the tiling class only; lower = better).

| Class | Lanczos sharp / ring | Standard | Balanced | Nomos | Winner and why |
|---|---|---|---|---|---|
| road | 5.6 / 0.1 | 11.4 / 4.1 | 14.6 / 2.9 | 14.6 / 2.9 | Balanced (= Nomos): sharper, less ringing; visually Standard smears and tints asphalt/lines, Nomos keeps colour |
| foliage | 9.3 / 3.0 | 15.6 / 11.9 | 11.8 / 10.1 | 11.8 / 10.1 | Balanced (= Nomos): fewer specular sparkle artefacts; Standard sharper by number but noisier |
| car | 12.4 / 0.9 | 20.7 / 4.0 | 17.4 / 2.1 | 17.4 / 2.1 | Balanced (= Nomos): half the ringing, alpha-edge overshoot 1.8 vs 3.4 |
| rail_sign | 31.8 / 3.4 | 86.0 / 13.2 | 86.0 / 13.2 | 74.3 / 10.2 | Tie; Balanced = Standard (kept on x4plus); Nomos less ringing, softer |
| ui_font | 59.1 / 1.2 | 129.7 / 0.1 | 129.7 / 0.1 | 101.0 / 3.4 | Standard (= Balanced): crispest, no ringing; Nomos rings on glyphs |
| ui_panel | 34.5 / 6.9 | 52.0 / 20.3 | 52.0 / 20.3 | 42.2 / 17.9 | Tie; Balanced = Standard; ringing high for both models |
| sky | 7.3 / 0.2 | 17.6 / 16.0 | 7.3 / 0.2 | 19.5 / 13.7 | Balanced (Lanczos): gradients stay clean; both models ring 14-16 % |
| softalpha | 1.9 / 0.0 | 1.4 / 0.5 | 1.9 / 0.0 | 2.9 / 0.1 | Balanced (Lanczos): Standard blurs and adds alpha-edge halo |
| tiling | 5.8 / 0.0 (seam 12.2) | 24.4 / 15.7 (3.8) | 24.4 / 15.7 (3.8) | 19.7 / 7.8 (2.9) | Nomos on the proxy (half the ringing, lower seam); Balanced keeps x4plus on tilers by design until reviewed |

Balanced beats Standard on the proxies in road, car, sky and softalpha, is mixed in foliage (less sharp, less ringing), and is identical to
Standard by routing in rail_sign, ui_font, ui_panel and tiling. The numbers are proxies: only the road and foliage sheets were
visually inspected (`sheet_<class>.png`, kept under scratch, not committed).

## Recommendation
Keep **Standard** as the default: the gain is concentrated in 3 classes plus 2 Lanczos routes and needs a user-imported model, so it is not
overwhelming. Offer **Balanced** as the recommended option for users who import Nomos. Possible follow-up: let Balanced route tilers to Nomos
(tiling proxy favours it) after a seam review with wrap padding on a larger dump.

## Known limits
- Classifier thresholds are fitted to these 24 samples (24/24 match); other textures may be misrouted. Override table exists in `upscale_method.h`.
- The converted Nomos ncnn pair is **not pinned** in `launcher/src/upscale_models.h` (empty hashes, entry refused as NotPinned) until the
  release asset is published; no hash values were invented.
- Vulkan fp16 drift vs fp32 CPU (33.8 dB on a 64x64 crop, RTX 5070 Ti); the brightness judge and retry ladder cover black/NaN output. No device loss
  occurred in this run.
- Metrics are objective proxies on one machine and 24 textures; no in-game visual review was done (game not run).
