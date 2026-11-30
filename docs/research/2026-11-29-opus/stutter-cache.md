# Stutter vs caching / VRAM residency (base main 91eaf53, branch stutter-cache)

Question: the owner still feels stutters (16x, FXAA, aniso 16x, vsync on, HD pack + collect, RTX 5070 Ti laptop, RTSS running).
Would keeping more in caches / VRAM (pre-decoded pack, resident textures, pooled targets, pre-warmed shaders) remove them?

## 1. Owner's session (.cache\user-session\2026-11-30-91eaf53)
| window | fps | stalls >=3 | >5 | worst | GPU frame | swap ms/refresh | uploads/refresh |
|---|---|---|---|---|---|---|---|
| boot / load | 59.0 | 2 | 1 | 133 ms | 2.4 | 0.52 | 0.9 |
| race 1 start (8x) | 57.0 | 4 | 1 | 125 ms | 14.8 | 1.26 | 1.2 |
| race 1 (8x, then 16x) | 60.0 | 0 | 0 | - | 13.9 | 0.52 | 1.2 |
| race 2 start (16x) | 47.6 | 16 | 8 | 368 ms | 18.2 | 6.34 | 0.9 |
| race 2 (16x) | 60.0 | 0 | 0 | - | 14.2 | 0.50 | 1.8 |
- Every stall but two sits in the pre-race camera / countdown, with GS busy 95-99 %, the presenter in Present 7-50 ms per refresh and
  pack uploads 0, texture decodes 0, disc 0, shader compiles 0 (15 from the cache, 0 compiled), targets created 0.
- The two others (33.9 s, 139.1 s) are the track-load transitions: game code 12-13 ms per refresh (the game's own loading work), with a
  burst of 70 pack uploads; the game thread alone exceeds the frame, so pre-uploading would not have removed them.
- Mid-race the stutter log is clean at 8x and at 16x. So the felt stutter is the race start, not texture streaming.

## 2. Measurements (this round; private exe copy, hash checked; owner's ini: 16x, AA, aniso 16x, vsync, collect=1, pack read-only)
Route = pt3 nav (forest) or the same with `right` on the track screen (second track: snow/rock track, other car). Windows from the
main-menu arrival M (FastBoot arrival varied 40-76 s): pre-race = M+30..M+52 (load, camera, countdown, start), race = M+52..M+99.
| run | build / switches | other game running | pre-race fps / stalls>=3 / >5 / worst | race fps / >5 | auto-res step (M+) |
|---|---|---|---|---|---|
| A1 forest | base 91eaf53 | no | 40.8 / 93 / 34 / 323 ms | 59.9 / 0 | 16x->8x at 51 |
| B2 forest | this branch, HP2_TARGET_ROWS=1024 (old) | yes | 41.4 / 98 / 28 / 261 ms | 59.0 / 4 | 51 |
| C3 forest | new rows, HP2_PRESENT_IN_LOCK=0 | yes | 42.4 / 91 / 20 / 299 ms | 58.6 / 5 | 51 |
| D4 forest | new (rows + severe rule) | no | **48.3 / 54 / 6 / 148 ms** | 59.7 / 0 | **35** |
| E5 second | old (ROWS=1024, HP2_DYNRES_FAST=0) | yes (75 %) | 46.6 / 61 / 25 / 249 ms | 57.2 / 14 | 40 |
| F6 second | new | yes (58 %) | **54.4 / 31 / 5 / 183 ms** | 57.1 / 12 | **35** |
GPU 3D-engine use of the game (perf counter, 1.5 s samples) in the pre-race stalls: 25-45 % (menus in turbo reach 90-97 %); the race at
8x 70-80 %. Video memory (new stutter.log line): 16x race, old: targets 1920 MB (10) + depth 896-1152 MB (8) + pictures 666 MB + pack
450-550 MB = 4.5-5.0 GB used of a 15.2 GB budget; new: menus 16x targets 1536 -> 768 MB, depth 512 -> 256 MB; 0 target growths in all runs
(no target used more than 512 rows).

## 3. Findings
- **Caching would not help these stalls.** In the stall seconds nothing is created, decoded, read or compiled; VRAM is a third of the budget
  (no paging). Pre-decoding the pack, bigger RAM caches (512 + 256 MB, 0.0-0.3 ms of decodes per refresh), texture pools or pre-warmed
  pipelines address costs that do not appear in any stall. Not implemented (compatible with the planned offline "prepare textures" cache:
  texture_pack.cpp's load path is untouched).
- **The stalls are render back-pressure that scales with the internal resolution**: GS busy ~98 % because the driver blocks the GS
  thread's D3D calls, Present 8-35 ms; 16x only (at 8x the same countdown measured 53.6-59.3 fps in perf-round3). The 3D engine is not saturated
  (25-45 %), so it is not plain fill rate; the per-frame span of 16x (10240 x 8192 targets, a 235 MB picture copy per frame, render-to-
  texture targets sampled back) stalls the queue. Not resolved further (needs a GPU profiler, not available here).
- **RTSS / Present in the graphics lock is not the amplifier**: C3 (Present outside the lock) has the same pre-race signature as B2.
- **The lever is the resolution**: 16x on a 1600-2160-row screen is 4-11x supersampling. Recommendation to the owner: 8x (or 6x); the
  auto-resolution guard now reacts within ~3 s instead of 10-16 s when he keeps 16x.

## 4. Changes (each with a switch back)
1. **Targets sized by use** (gs_gpu.cpp InitialRows/GrowTarget/GrowDepth): textures start at 512 GS rows instead of 1024 and grow (colour
   copied, depth cleared - depth-stencil cannot be partially copied; counted) when a draw, upload or the picture reaches further. Halves the
   renderer's target + depth memory at every scale (16x race ~3 GB -> ~1.5 GB); matters for 4-8 GB GPUs and the L3 VRAM plan, not for this
   stutter. `HP2_TARGET_ROWS=1024` = old behaviour (any 64..1024 accepted).
2. **Video memory line** in stutter.log every second (IDXGIAdapter3::QueryVideoMemoryInfo usage/budget, targets, depth, pictures, pack,
   growths): the next owner log tells paging apart from back-pressure at once.
3. **Auto resolution severe-stall rule** (perf_guard.h dynres::Guard): a second < 75 % of the frame rate and render-bound is severe; 3 severe
   of the last 5 step down at once (the 8-of-10 window stays). Forest pre-race 40.8 -> 48.3 fps, >5-refresh stalls 34 -> 6, worst 323 -> 148
   ms; second track 46.6 -> 54.4 fps, 25 -> 5. The step-up rule (20 calm seconds) is unchanged. `HP2_DYNRES_FAST=0` = old guard.
   Unit tests: 3-of-5 steps, spread/non-render-bound seconds do not, switch off waits for the window; existing tests moved to 50 fps seconds.

## 5. Not verified / risks
- Target growth past 512 rows never happened in these routes (growth path and the depth clear are untested at run time; 16:9 menus,
  movies, replays, career screens not run). Visual check: two race shots (mirror, HUD) only, no pixel A/B.
- B2, C3, E5, F6 ran with another agent's game on the same GPU; A1/D4 were clean. One run per configuration: the pre-race gain is larger
  than the A1/B2/C3 spread (40.8-42.4) but not repeated. In F6 the guard also stepped 8x -> 6x under the concurrent load (it restores after
  20 calm seconds).
- The severe rule makes a 16x pick fall to 8x sooner in every race start; owners who prefer 16x with a few stalls can set HP2_DYNRES_FAST=0
  (or auto_resolution=0). Root cause of the 16x back-pressure with a half-idle 3D engine not established.
