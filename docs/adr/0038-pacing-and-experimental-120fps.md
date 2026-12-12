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

## Addendum 2: VRR / tearing present for non-multiple refresh rates (144 Hz)
- Problem: a 144 Hz display is not a multiple of 59.94 Hz (`SyncIntervalFor` finds no k within 0.5 %), so `Present(1)` beats 144 against 59.94 unevenly (judder), and 120 FPS mode fell back to 60 ("not a multiple of 119.88 Hz"). The same holds for 165, 100, 75 Hz.
- Decision (`pacing::Decide`, `UseTearingPresent`): with vsync on, swap chain tearing support (`ALLOW_TEARING` implies the flip model that variable refresh needs) and a refresh that is NOT an accepted multiple of the plan's present rate (or >= 239 Hz, as before), present with `Present(0, ALLOW_TEARING)` paced by our own grid (`TickDeadline` for the game tick, `SubDeadline` for the second present of 120 mode). On a VRR display this gives a true 59.94 Hz cadence at 144 Hz.
- 120 mode: allowed when the refresh is an accepted multiple of 119.88 Hz OR the tearing path is available and refresh >= 125 Hz (`kMin120TearingHz`; two presents per 16.68 ms tick fit at any such refresh). Below 125 Hz (100 Hz) it falls back to 60 with reason "refresh rate below 125 Hz"; without tearing support the old reason "refresh rate is not a multiple of 119.88 Hz" stays. Movie, turbo, reduce motion, present hook (P5) and the pacing latch still win over everything.
- `Plan::tearingPresent` is now decided inside `Decide` (inputs carry `presentMode`); the `display:` log line gains `present tearing-present|vsync|immediate`.
- Escape hatches: `HP2_PRESENT_MODE=vsync` forces the classic vsync interval (and the old 120 rules); `HP2_PRESENT_MODE=tearing` forces the tearing present; the F1 / launcher V-Sync toggle (vsync off = immediate presents) remains.
- Honest note: the tearing present is only truly "VRR" when the player enabled G-Sync / FreeSync for windowed and borderless windows in Windows / the GPU driver (and the TV's VRR is on). Otherwise the frames are presented immediately and tearing can be visible at a refresh that is not a multiple of the frame rate; in that case use `HP2_PRESENT_MODE=vsync` or the V-Sync setting.
- Not verified: no game run, no 144 Hz / VRR hardware test; only the pure policy is unit-tested (`test_pacing`: 144 with and without tearing, 165, 240, 360, 100, 60, forced vsync).

## Addendum 2026-12-12: is the second present real? (measured)
- The `perf: gpu: ... N presents` figure of the periodic log counted `gpu::Present` calls (one per game frame = per 59.94 Hz tick), NOT swap-chain presents; at 120 it correctly stays ~600 per 600 ticks. It is now labelled "game frames (ticks ...)".
- New counter `perf::swaps` (ring of QPC stamps of every real `IDXGISwapChain::Present`, d3d11_present.cpp) feeds a `perf:   swaps:` line (swaps per window, per tick, alternating gap means, longest gap) and a trailing cumulative `swaps` column in `HP2_FRAMETIMES` CSV (`present_ms`/`swap_ms` sum all Present calls since the previous row, so they rise at 120).
- Measured (release build, RTSS hook loaded, `HP2_ALLOW_HOOK_120=1`, menu, real time): 60 mode = 600 swaps / 600 ticks (gaps 16.7 ms); 120 mode on 360 Hz and on 144 Hz (tearing present) = guard log "presents/s 120.0 / 119.9", i.e. two real presents per tick.
- Why 120 does not last: `FallbackGuard` latched ("120->60: frame pacing was bad ... gpu 10.8-11.1 ms") because `gsMs + 2 * presentMs` is above the 7.5 ms threshold on this machine in the menu, not because a present is missing. Latch lasts the session.

## Addendum 2026-12-12 (2): FallbackGuard criterion fixed
- Root cause: the guard compared `gsMs + 2 * presentMs` (GPU timestamp time of ONE GS frame plus the presenter pass of both presents) with 7.5 ms, i.e. it demanded the whole per-tick GPU cost to fit half a tick (the 8.33 ms 120 Hz budget). The GS frame is drawn once per 59.94 Hz tick; only the presenter pass is repeated, so the budget for that sum is the tick (16.68 ms). A healthy 8x menu on the dev PC costs 11.07 ms per tick with swap 0.16 ms and 120.0 presents/s, which is fine, yet it latched for the session.
- Invariant: GPU work per tick (`gsMs + presentsPerTick * presentMs`) must stay under 85 % of the tick (14.2 ms, `kGpuTickShare`). A second is "bad" only on a real miss: presents/s < 90 % of 119.88, a Present call >= 4 ms, GPU work per tick >= 14.2 ms, or >= 2 ticks lost by the pacing grid (new `perf::ticksLost`). Seconds that lost >= 2 ticks count even when the game produced fewer than 54 frames (an overloaded GPU does exactly that; before, such seconds were skipped and could never latch). 5 bad of the last 10 seconds latch.
- Latch release: `FallbackGuard::Wait()` lifts the latch after 60 s at 60 (history cleared, log "60->120: retrying after the pacing latch"); every new latch doubles the wait (120, 240, ... cap 600 s), so a GPU that really cannot keep up is retried rarely. Auto-resolution (dynres) stays the first line of defence; the guard is the last one.
- Measured (release, menu, real time, 8x, `HP2_ALLOW_HOOK_120=1`): 360 Hz and 144 Hz (tearing present) hold plan 120 for the whole run, 2.0 swaps per tick, gaps 8.4 / 8.25 ms, longest gap 9.3-10.6 ms, ticks_lost 0, no latch message. At 16x (`HP2_RES=6`) on the 4K TV the GPU saturates: ticks lost, auto-resolution steps 16x -> 8x after ~5 s and back up after 20 s, swaps per tick 1.3-1.9 meanwhile; the plan stayed 120 and the guard did not latch (dynres reacted first). A latch under real overload is covered only by unit tests (`test_pacing`).
- Not verified: visual smoothness; race phase.
