# ADR 0034 - Smoke edge halo: premultiplied bilinear + alpha bleed (banding phase discarded)

Status: accepted (2026-12-07). Replaces the "0024" slot named in the session brief (0024 is the prepared texture cache).

## Banding (phase 2) discarded
The main frame buffer is CT32 (fbp 0 and 128); CT16 only backs small auxiliary targets, so the 16-bit dither/banding hypotheses
B1/B2 do not apply and B3 has no evidence. No dither or banding change was made.

## Smoke (hypothesis S1)
Smoke is a T8 + CLUT texture (TFX=MODULATE, TCC=1, linear MMAG, alpha 0..105, ALPHA 0x44). Straight-alpha bilinear mixes the hidden
colour of transparent texels into the edge: a dark outline at 4x, ringing on transparent borders.
- `gs_gpu.cpp` PS: for linear sampling with TCC=1 (and not the HUD sharp path, hd.w == 0) the colour is interpolated weighted by
  alpha (premultiplied), alpha stays a straight lerp; `HdBilinear` (HD replacement, shader-filtered path) does the same when TCC=1.
  Nearest sampling and HW-sampler HD (`HdHardware`) unchanged. The shader-cache key hashes the HLSL, so it recompiles by itself.
- `texture_pack.cpp`: `BleedHidden` (`gscolor::AlphaBleed`, 4 passes) dilates visible colour into alpha==0 texels of loaded and
  auto-generated HD images before mips. Files on disk are not rewritten; already prepared BC7 caches (ADR 0024) keep the old texels
  until they are rebuilt.

## Tests
Isolation fix: `test_texture_pack` and `testkit.h` TempDir used names shared between parallel ctest processes (fixed temp file,
label+second+counter); now per process id. `ctest -j16` still flaked occasionally in test_userdata / gui_convert_dump (not
isolated; sequential `build.ps1` runs were 20/20 clean).

## Not verified
No A/B smoke capture: the scripted race runs (4x, At=100/130) never showed smoke. Needs a manual or crash-scripted scene.
