# ADR 0042: Dev-only frame-rate and smoothness HUD

Status: accepted

## Decision
A small HUD in the top-right corner shows, in debug runs only: present fps and sim tick rate, frame time avg / p99 / max (ms) over a
rolling 5 s window, and a 0-100 smoothness score with a letter grade A-F (green to red).

- **Measured at present rate**: one sample per `present::Draw`, so the 120 fps mode is judged at 120 Hz. Statistics and score live in
  `native/src/smoothness.h` (ring buffer, `nth_element` every 0.5 s, no per-frame allocation; unit test `test_smoothness`). Score inputs:
  p99/p50, 1 % low vs average, average vs target, frame-to-frame jitter, intervals > 1.5x and > 2x the target, ticks lost by the pacer.
- **Rendering**: `native/src/dev_hud.cpp`, GDI+ into a premultiplied buffer (same path and style as the startup card), shown through the
  presenter's layer slot; the startup card has priority while it is up. It never changes pacing (no extra presents).
- **Debug run** = any environment variable that means "log data in the background": `HP2_DEV_RUN` (set by `tools/native-test.ps1`),
  `HP2_TEST_*`, `HP2_FRAMETIMES`, `HP2_PRESENT_SHOT`, `HP2_SHOT_AT`, `HP2_DUMP_*`, `HP2_TRACE_ENTRIES`, `HP2_TEX_TRACE/PROBE`,
  `HP2_AUDIO_DUMP`, `HP2_SPU_DUMP`, `HP2_PAGE_HASH`, `HP2_SAMPLE` and every `HP2_*_LOG`. No extra switch is needed. Normal play sets none.
- **Excluded from releases at build time**: CMake option `HP2_DEV_HUD` (default ON). The new `dist` preset (Release, `HP2_DEV_HUD=OFF`,
  build dir `.cache/build/dist`) is what `tools/package-release.ps1` builds and packages; `dev`, `release` (used by `native-test.ps1`) and
  `profile` have the HUD. With the option OFF, `dev_hud.cpp` is not compiled and the `#ifdef` code in `gs.cpp` is gone, so no environment
  variable can enable it in a shipped exe.

## Consequences
The released zip needs a separate (full) `dist` build the first time. F12 and `HP2_SHOT_AT` pictures taken in debug runs include the HUD.
