# Performance round 3 (base v0.4.1 6fe1963): 8x dips, L1, L8, L10, L12

Runs: worktree `.cache\native\r3\<run>\` (stutter.log, native.log, threads.csv = per-thread CPU every second, threads.csv.env = other
HotPursuit processes, compilers and other processes' 3D-engine use per second). Route: pt3 L2 forest (FastBoot, nav+race, 140 s), HP2_RES=5 8x,
AA=1, VSYNC=0, 16:9, user texture pack, 1080 window. The exe was copied and its hash checked before every launch. Windows are game seconds after
the main menu arrives at 36 s (B3 arrived at 64 s and C4 at 24 s: the windows were shifted to match): menus 40-66, countdown 80-90, race 91-135, pause 136-150.
Other agents ran the game and compilers during most launches (others = mean count of other game processes); only E6 was clean.

## 1. Measurements
| run | build / switches | others | menus fps / game thr % | countdown fps / stalls>5 | race fps / <55 s / stalls>5 | race game thr % | race GPU ms / swap ms |
|---|---|---|---|---|---|---|---|
| v041final L2-v040 (yesterday, quiet) | v0.4.0 | - | 60.0 / - | 53.9 / 3 | 59.5 / 2 / 1 | - | 11.5 / 0.61 |
| v041final L2-head (yesterday, quiet) | v0.4.1 | - | 60.0 / - | 53.6 / 3 | 58.7 / 2 / 3 | - | 12.0 / 0.91 |
| A1-v040 | v0.4.0 | busy | 59.0 / 93 | 55.7 / 1 | 42.8 / 35 / 16 | 54 | 16.2 / 1.02 |
| A2-v041 | v0.4.1 | 0.53 | 60.0 / 100 | 54.1 / 4 | 57.2 / 6 / 9 | 97 | 14.2 / 2.00 |
| B3-r3a | round 3 (L1 also in turbo) | ~0 | 60.0 / 13 | 55.2 / 4 | 48.7 / 20 / 37 | 64 | 14.4 / 4.62 |
| C4-r3b-old | round 3, HP2_IDLE_SLEEP=0 HP2_FAST_STEP=0 | 1.26 | 51.7 / 51 (GPU shared) | 56.4 / 1 | 57.4 / 4 / 3 | 97 | 12.7 / 0.32 |
| D5-r3b-new | round 3 defaults | 0.73 | 60.0 / 13 | 48.9 / 4 | 58.0 / 4 / 8 | 53 | 11.8 / 1.16 |
| E6-r3b-hwfilter | round 3 + HP2_HD_FILTER=1 | 0 (clean) | 60.0 / 13 | 59.3 / 0 | 60.0 / 0 / 0 | (sampler gap) | 11.1 / 0.17 |
Process CPU (sum of threads, % of one core): menus A2 132 -> D5 93 / B3 47 / E6 66; race A2 167, C4 183 -> D5 136, B3 151.
Refresh pacing in menus with the sleep: interval sd 0.10 ms, longest 17.2 ms (spinning: sd 0.03-0.06, longest 17.7), 0 over 20 ms.
Perf line (D5, race and menus): ~1 sleep per refresh, 5-9 ms slept per refresh in the race, 15 ms in menus; ~420-520 scheduler passes per refresh are the
0.3 ms margin spun out before each refresh.

## 2. Item 1: the 8x dips are not a v0.4.1 regression
- Same signature in every run, both versions: the race-start cluster (countdown, game ~82-84 s) has 3-9-refresh stalls with GS busy 95-99 %,
  presenter swap 9-22 ms per refresh and GPU frame 15-46 ms; set-up rises only because the driver blocks the GS thread when the GPU queue is full
  (lock wait ~0). The other single-second dips (118/131 s yesterday on HEAD, 109/152 s on v0.4.0, 115 s in A2, 143 s in B3) move from run to run,
  and every one has the same GPU back-pressure signature. In quiet conditions v0.4.0 and v0.4.1 are equal (race 59.5 / 58.7, countdown 53.9 / 53.6).
- The race-load stalls are not uploads, shader compiles or target creation: uploads 0-0.6 per refresh, 0 pack uploads, 0 targets created in the
  window (252-600 "targets dropped by uploads" per 10 s happen in the menus/car select/blurb, not at 82 s), flush fallback 0, depth block 0. It is
  GPU fill: 8x = 18 M pixels per layer, each running the uber pixel shader, with the countdown camera's full-screen layers.
- Concurrent GPU use by another game process (A1, A2, C4) roughly doubles the dips; the noise is larger than any code effect in A1-D5.
Fixes (GPU cost per pixel; both keep the switches):
- **HD wrap without integer division** (exact, always on): HdWrap's floor division by k (2 udiv per HD texel load, up to 16 per pixel) is a shift
  and mask; pack scales are 1/2/4/8/16 (ReplacementScale). fxc: 0 udiv left (32 before), 905 instruction slots (929), 21 temps (same).
  test_perf_guard compares the shift path with the old division for every wrap mode, k 1..16, sizes 1..256, p over +-3 wraps.
- **L10 hardware HD filter** (`hd_filter=1`, HP2_HD_FILTER=1): E6 countdown 59.3 fps, 0 stalls, GPU frame 13.4 vs 16.0 (D5); race 11.1 vs 11.8.
  E6 was also the only clean run, so part of the gain is conditions. It stays opt-in (it changes the ADR 0023 look); good candidate for the
  launcher's Low/Medium presets and for weak GPUs.
- Not done: waitable swap chain / shader-compile / upload changes (no evidence they cause the dips).

## 3. L1 - the game thread no longer spins (main.cpp)
The spinner is the main game thread (t1) polling memory for the next refresh. Every runtime interaction counts in `g_events` (hardware writes,
timer Tn_COUNT and COP0 Count reads, ei/di/mtc0, syscalls, hooks, interrupt handlers, the refresh). In Step, a code pass that returned to its own
entry with no event and every register identical to the previous pass (idle::SpinDetector, 2 passes in a row) is a fixed point: with no other game
thread ready, only an interrupt can end it, and the only timed interrupt is the refresh (no alarms; GS SIGNAL/FINISH are raised on the game thread).
The scheduler then sleeps on a high-resolution waitable timer until 0.3 ms before the refresh (HP2_IDLE_MARGIN_US) and spins the rest, so pacing
does not move. Also the "no thread ready" branch uses the same timer instead of Sleep(1) (15.6 ms without timeBeginPeriod). Real time only: in turbo
the loops spin as before (B3 had it in turbo too, which moved the FastBoot menu arrival from 36 to 64 s; fixed for C4-E6).
Switch: HP2_IDLE_SLEEP=0. Without a high-resolution timer (Windows < 10 1803) it spins as before.
Result: game thread 100 -> 13 % of a core in menus, 97 -> 53-64 % in the race (D5/B3), same fps; menus process CPU 132 -> 47-93 %.

## 4. L8 - same-thread fast path (main.cpp Step)
A loop pass / used time slice / refresh check returns to the scheduler only when there is something for it: refresh due (VblankDue, rdtsc), a
DMAC or INTC interrupt pending, g_resched, another ready thread of the same or higher priority, or an idle loop (L1). Otherwise the thread goes on
without the two SwitchToFiber calls and the scheduler pass (DeliverInterrupts' NowQpc). Perf line counts both ("kept on the thread" / "through the
scheduler"). Switch: HP2_FAST_STEP=0. Game-thread time in the race is mostly game code + VU1 + waiting for the GS, so its share is small next to L1;
not separately measured (C4 switched both off).

## 5. L12 - dynamic resolution guard (dynres::Guard, main.cpp ResolutionGuard, gs.cpp/gs_gpu.cpp StepDown)
Once per second from the stutter recorder: a second is bad when frames < 90 % of the frame-rate setting AND rendering is saturated (GS busy >= 95 %,
GPU frame >= 95 % of a frame, or presenter swap >= 4 ms per refresh). 8 bad seconds in a 10-second window -> the GS thread steps the scale down one
choice (LowerScale: the cap holds until the Internal resolution setting changes; logged as a scale note, in native.log and stutter.log). Never up;
20 s cooldown; not in turbo, at 1x, or with the settings menu open. Setting `auto_resolution` (default 1), HP2_DYNRES=0 off.
Replay over the existing logs: no step in any quiet 8x run (worst window 2 bad seconds), none in the low-end runs A-C; low-end D (2x, 2 cores, menu
stalls with swap 31-78 ms) would step to 1x at 53 s; A2 (another game on the same GPU) would step at 142 s. Not triggered in any launch of this round.

## 6. Settings (ini only, [graphics]; not in the F1 menu, which is full): for the launcher presets
`hd_filter` 0 shader (default) / 1 GPU sampler; `auto_resolution` 1 (default) / 0. Env: HP2_HD_FILTER, HP2_DYNRES.

## 7. Risks / not verified
- L1 rests on "no other source changes guest memory between events". True today (disc, RPC, audio, GS events are synchronous on the game thread).
  Any future asynchronous writer into EE RAM must bump g_events or loops waiting on it wake only at the next refresh.
- A non-idempotent memory-writing loop whose registers repeat would be stretched to one pass per refresh (needs 2 identical passes; no such loop seen).
- GS-thread CPU in menus varied 23-51 % between runs (D5 51 %, B3 23 %, A2 25 %); not explained (concurrent load?). Not verified on a 2-core PC,
  battery, 30 fps mode, a replay, or a full career. L10 look: only checked on two race shots (no artefacts); no pixel A/B (frames differ between runs).
- L12 has unit tests and log replays only; the real step-down path (DropAll at a new scale mid-race) was not triggered in a run.
