# ADR 0038 - Frame pacing core and Experimental 120 FPS

Status: accepted (experimental feature)

## Context
Frame times at 60 Hz showed hitches from three sources: a sleep-based wait that drifted against the display's vblank, texture uploads that could eat a whole frame, and pipeline-state (PSO) creation on first use. A request for "120 FPS" also came up, but the game simulates at 60 Hz and the port has no access to a previous/next game state to interpolate.

## Decision
- Pacing core: a drift-free vblank grid (deadlines are computed from the grid origin, not from the last frame) with an adaptive hybrid wait (sleep most of the interval, spin the rest). Swap chain latency is set to 1/RefreshHz (`HP2_FRAME_LATENCY`, `HP2_TIMER_RES` for experiments).
- Texture upload budget per frame (`HP2_UPLOAD_BUDGET_MB`) so large uploads spread over frames.
- State/PSO prewarm plus `pso_seen.bin` (pipelines seen in earlier runs are created at load; invalid keys dropped, file capped at the load limit). `stateCreates` is 0 in race phases.
- Experimental 120 FPS: 2 presents per 60 Hz simulation tick. Game motion stays at 60. It falls back automatically to 60 when the refresh rate is not a multiple of 60, during movies, turbo, reduce_motion, with an RTSS present hook, etc. Exposed in F1 and the launcher (6 languages).
- Diagnostics: per-phase frametime CSV (`HP2_FRAMETIMES`).
- Left unchanged on purpose: the auto-resolution policy (a faster step-down at 8x).

## Honest limitation
There is no game-side interpolation, so at 120 FPS every game frame is shown twice. It lowers display latency jitter and can reduce persistence blur on a fast panel, but it does not make motion smoother than 60. It is not verified on a display of 120 Hz or more; on the development monitor the fallback to 60 was observed.

## Measured results
- Race start, max frame time: baseline 17.0 / 17.1 ms; after 16.77 / 16.79 / 16.77 ms (p99 16.69 ms).
- Mid-race at 8x internal resolution there are still GPU-saturation bursts: baseline max 117 / 171 ms; after 16.99 / 164 / 206 ms. Auto-resolution steps down after about 5 s (3 of 5 s under 45 fps). A faster step-down was considered and deliberately not applied.
- Race clock drift: 0.0 ms in a clean run; +117 / +484 ms only in runs that had stalls (ticksLost).
- stateCreates: 0 in race phases.

## Consequences
Flatter frame times at 60 Hz on a normal run; the remaining spikes are GPU-bound at high internal resolution, not pacing. 120 FPS stays labelled Experimental until tested on a real 120 Hz or faster display. Known gap: `pso_seen.bin` is not flushed at exit.

## Addendum: faster step-down
The "faster step-down" noted above is now applied in a narrow form (`dynres::Guard`, perf_guard.h): 2 consecutive seconds under 50% of the target fps AND render-bound step down one level at once, in addition to the existing 3-of-5 and 8-of-10 rules. One such second, two with >= 50%, or non-render-bound seconds never trigger it; a step clears history and starts the usual 20 s cooldown, so it cannot oscillate. Replayed over 6 recorded stutter logs it fires 1-3 s earlier than the old rule and never in the RaceStart phase.

## Addendum: 360 Hz displays, tearing present, always-on display log
- `EnumDisplaySettings` returns the refresh as an integer, so a 359.64 Hz (or 239.76 Hz) mode reads as 359 / 239 Hz; the exact ratio to the 59.94 Hz tick is therefore unknown to the app. With `Present(1)` at 360 Hz (6 refreshes per tick, 5.994 real) the vsync slot slips against the 1001/60000 s deadline grid about every 2.8 s.
- Decision (`pacing::UseTearingPresent`): with vsync on, tearing supported by the swap chain and refresh >= 239 Hz, present with `Present(0, ALLOW_TEARING)` in both 60 and 120 modes; the deadline grid (TickDeadline / SubDeadline) paces the presents. Below 239 Hz nothing changes. The swap chain already carries ALLOW_TEARING whenever the system supports it (`SwapFlags`), so mode switching never recreates it, and the waitable object stays enabled. The decision is re-made once per second from the cached `RefreshHz` (invalidated on WM_DISPLAYCHANGE / WM_MOVE / device loss). `HP2_PRESENT_MODE=vsync|tearing|auto` forces either for diagnosis. With a Present hook (RTSS) the graphics lock is still kept across Present (`KeepLock`).
- `pacing::Inputs::hook`: when an overlay Present hook is seen and the plan would be 120, it falls back to 60 with reason "present hook" (60 mode is unchanged). `HP2_ALLOW_HOOK_120=1` overrides this for experiments.
- native.log now always gets one line at startup and on any change: `display: <hz> Hz, vsync, syncInterval, tearing, present hook, framerate mode, plan, reason`.
- Not verified: no game run and no 360 Hz hardware test; only the pure logic is unit-tested.
