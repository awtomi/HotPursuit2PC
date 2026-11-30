# Low-end hardware plan (v0.4.0 installed build, research only, no source edited)

Runs: `.cache\lowend\20261129-185713\{A,B,C,D}_*` (stutter.log, native.log (not A), threads.json, gpu.csv). Private copy of the v0.4.0 exe/dll/ini,
disc and textures read from `downloaded build`. Route = L2 forest (pt2/pt3 nav+race), FastBoot, 140 game s, AA=0, VSYNC=0, 16:9, audio at volume 0 (still mixed).
2-core simulation: ProcessorAffinity 0x5 (two physical cores) + `HP2_GS_THREADS=0` (what a 2-thread PC would pick: gs.cpp:1749).
Machine: RTX 5070 Ti laptop, 16 threads. Caveats: (1) affinity limits cores, not per-core speed; (2) other agents were building at the same time on
all cores (noise, worst for B/C/D); (3) GPU never limits here (3D engine <=10%), so GPU conclusions are extrapolations; (4) the 4-launch budget is spent.

## 1. Measurements (window means; countdown 88-97 s, race 97-136 s)
| run | cores | res / aniso / pack | countdown fps (min) | race fps (min) | game / VU1 / GS set-up ms (race) | GS busy race | stalls >150 ms |
|---|---|---|---|---|---|---|---|
| A | 16 | 1x / off / no | 59.7 (57) | 60.0 (59) | 7.2 / 2.8 / 5.4 | 50% | 0 |
| B | 2 | 1x / off / no | 59.8 (59) | 59.9 (59) | 6.0 / 2.1 / 3.4 | 35% | 0 |
| C | 2 | 1x / off / pack | 60.0 (60) | 60.0 (60) | 5.4 / 1.8 / 3.1 | 32% | 1 (576 ms at 0.75 s, GS wait 56 ms/refresh) |
| D | 2 | 2x / 2x / pack | 40.8 (17) | 58.5 (46) | 6.5 / 2.5 / 4.7 | 45% (countdown 70%, wait GS 5.6 ms) | 96 (menus, 26-66 s real) |
Per-thread CPU, race, % of one core (threads are unnamed; by start order): game thread **92-100**, GS thread 29-36, presenter 4-6, audio+rest <=1 each; band/row workers 0.
Process total 130-142% (so a 2-core PC is ~70% used). Threads 36-55 (A has 19 more: Band/RowPool workers that the GPU path never uses). Working set 850-920 MB, peak 983-1061 MB.
HD pack: 197-199 replacements = **521-541 MB VRAM** after one forest route (of 1509 in the pack), never freed. Perf lines: `idle 0.0 ms` in every line.
D's menu stalls (53.98 s: 746 ms, swap 31 ms, "present pass" 37 ms, GS busy 16%; 56.28 s: 904 ms, swap 78 ms) coincide with process CPU 8-25%: either starvation
by the concurrent builds or a real 2x-in-menus presenter cost (the 5070 Ti is nowhere near saturated). Not resolved; needs one clean A/B (see I2).
The "present pass" GPU ms also rises 0.14 -> 1.3-2.1 ms at 1x when the pack is on (C vs A/B): not understood, probably HD sampling attributed to that interval.

## 2. What scales badly (findings)
F1 **The game thread never sleeps** (92-100% of a core in menus too, `idle 0.0`). Work is only game code 5-8.5 + VU1 2-3.5 ms of 16.7, so ~1/3 of the core is guest
 wait-loop spinning: scheduler returns to a thread whose `s.pc==pc` (main.cpp:2548 -> GiveUp) and the idle `Sleep(1)` branch (main.cpp:2743-2749) is never reached.
 On a 2-core PC this takes half of the machine, on laptops it burns TDP shared with the iGPU. No `timeBeginPeriod` anywhere, so any Sleep(1) would be ~15 ms on Win11 default.
F2 Weak CPU is the likely wall, not the GPU: at 1x everything holds 60 with ~10 ms game+VU1 and 3-6 ms GS set-up on a very fast core. A core 2x slower misses 60 fps with no
 resolution lever left. The levers are fps 30 (original) and the CPU items of perf-plan-2 section 4. 30 fps mode (HP2_FPS=30) was NOT measured; expected ~half the game/GS CPU.
F3 HD pack memory: g_hdTextures (gs_gpu.cpp:385, 665-697) has no budget/eviction, RGBA8 + full mip chain; ~2.7 MB each. A whole career can exceed 2-4 GB VRAM -> paging hitches.
 First-use load costs stalls (C: 576 ms). Main-RAM side: texture caches 512 MB + 256 MB content (gs.cpp:1125-1126) fixed, not scaled by installed RAM.
F4 HD sampler cost is per HD pixel x taps (HdSample gs_gpu.cpp:121-142; taps = aniso/scale, :975): at 1x with 16x aniso = 16 taps x 4 loads x 2 levels, the worst case for an iGPU. Not measured here.
F5 Device creation needs FL 11.0 (d3d11_present.cpp:741-746), ps_5_0/cs_5_0 and HARDWARE only: FL10.x GPUs (Sandy Bridge HD 2000/3000, 2008-10 GPUs) fall back to the GDI software path;
 no WARP. Shaders are compiled with D3DCompile -O3 at every start (d3d11_present.cpp:772-912, gs_gpu.cpp:439-457); startup cost not measured (boot to menu ~26 s real in turbo on all runs).
F6 Spins: GS thread 0.5 ms (gs.cpp:3101-3115) and BandPool 0.3 ms (gs.cpp:1802) per wake; game thread spin+yield while waiting for the GS (gs.cpp:3103-3106). Measured GS CPU ~= GS busy, so
 small today, but on 2 cores a yield() with nothing else runnable is a full burn.
F7 No SetPriorityClass / EcoQoS opt-out / thread names (grep: none), so Windows 11 may throttle the process on battery or when unfocused, and the profile cannot name threads.

## 3. Prioritized proposal
| # | Change | Where | Gain on weak HW | Risk | Measure |
|---|---|---|---|---|---|
| L1 | **Idle-spin removal**: when the only ready thread repeats the same pc (g_spin counter) and next vblank/event is >0.7 ms away, wait on a high-res waitable timer (CREATE_WAITABLE_TIMER_HIGH_RESOLUTION) / WaitOnAddress until deadline-0.3 ms. Wake sources: vblank deadline, GS completion, audio, input. OPUS DESIGN (guest polls Tn_COUNT/CSR; short-timeouts must not stretch) | main.cpp:2548, 2729-2750, 1166 | frees ~0.3 core of 1; fewer thermal limits; the 2 cores for GS+presenter+driver | med-high | process CPU% per game s, same fps, `idle` ms in perf line, A/B frame pacing (ivSlow/ivMax) |
| L2 | Names + per-thread CPU in the stutter line (SetThreadDescription, GetThreadTimes per second) | main.cpp:377-460, gs.cpp:40, audio.cpp:363 | measurement | none | next runs report the 4 threads directly |
| L3 | **HD pack budget**: LRU eviction of g_hdTextures with VRAM budget = 35-40% of adapter DedicatedVideoMemory (iGPU: 25% of shared, max 1 GB); load-time **mip skip** (drop top 1-2 levels, texture_pack.cpp:157 BuildMips, adjust hd[0] scale) as the pack quality setting | gs_gpu.cpp:385,665-697,1171-1260; texture_pack.cpp:134-160 | VRAM /4 per skipped level, fewer first-use stalls and PNG decode CPU on the worker | low-med | perf line `replacements (N MB)`, stalls >150 ms in a full-career run |
| L4 | Scale RAM caches by installed RAM (<=8 GB: 256/128 MB; <=4 GB: 128/64) | gs.cpp:1125-1126 | avoids paging on 4-8 GB PCs | low | working-set peak, texture decodes/refresh |
| L5 | Do not create RowPool/BandPool workers when the GPU renderer is up (lazy creation); `want` uses physical cores, not hardware_concurrency | gs.cpp:381-386, 1748-1760, 1859 | -19 threads, faster start, none of the spin wake-ups | low | thread count, startup time |
| L6 | Process hygiene: ABOVE_NORMAL priority class, EcoQoS/power-throttling off (SetProcessInformation), `timeBeginPeriod(1)` or high-res timers wherever Sleep/Wait are used (main.cpp:2746, audio.cpp:293, gs.cpp:833) | main.cpp wmain 2601 | steadier pacing on loaded/battery PCs | low | ivSlow/ivMax with a background load (e.g. a busy-loop at normal priority on the same cores) |
| L7 | Scale spins by core count: kSpinCycles 2M -> 0.2M when logical CPUs <=4; game-thread Pause after N yields -> WaitOnAddress on m_tail | gs.cpp:3101-3115, 1802-1831 | CPU left for the driver/presenter on 2-4 cores | low | GS thread CPU% at equal busy |
| L8 | Same-thread fast path in Step/GiveUp, rdtsc per slice, NowQpc per scheduler pass (perf-plan-2 section 4) | main.cpp:2525-2548, 339, 1166 | game thread 10-13% (SwitchToFiber 9.5%, NowQpc 5.4% in the profile) = the only lever on CPU-bound PCs | med | game code ms per refresh |
| L9 | Shader bytecode cache (hash of HLSL+compiler+driver version) in `%LOCALAPPDATA%` | d3d11_present.cpp:772-912, gs_gpu.cpp:439 | start-up seconds on slow CPUs (measure first) | low | time from exe start to first frame |
| L10 | Hardware sampler fallback for HD textures when GPU is weak (SampleGrad + mips, no software aniso loops) | gs_gpu.cpp:105-142 | large on iGPU with pack on; OPUS DESIGN (changes the ADR 0023 look) | med | GPU ms (needs G0 numbers) on an iGPU |
| L11 | Clear message + automatic 1x/software path for FL<11 or no GPU (WARP optional); no FL10 port | d3d11_present.cpp:741-749 | no crash for old PCs | low | run with HP2_GDI=1 |
| L12 | Dynamic quality guard: if GS busy >95% or fps <54 for 10 s, step internal res down (SetScale exists, gs_gpu.cpp:1243; allocation fall-back already does Lower()) and say so in the log; never up. OPUS DESIGN | gs.cpp stutter hook, overlay settings | removes the need to guess presets | med | forced HP2_RES=5 on a weak iGPU ends at a stable scale |

Order: L2 -> L5 -> L6 -> L3/L4 -> L1 (design) -> L7 -> L12 -> L8 -> L9 -> L10/L11. L1/L8 are the ones that matter for 2-core CPUs; L3/L4 for 4 GB VRAM/RAM; L10 for iGPUs.

## 4. Performance preset (launcher) and detection
Bundles (launcher kQuality ladder already exists, launcher/src/main.cpp:209; add "Performance preset" row that writes these keys of hp2native.ini):
| preset | res | fps | AA | aniso | sharpen | texture pack | pack mip skip | notes |
|---|---|---|---|---|---|---|---|---|
| Minimum | 1x | 30 (original) | off | off | off | off | - | dual-core / 4 GB RAM / FL11 iGPU of 2012-2016 |
| Low | 1x | 60 | off | off | off | on, skip 1 level | 1 | measured: 60 fps on 2 cores (run C) |
| Medium | 2x | 60 | off | 2x | off | on, skip 1 | 1 | 4 cores, iGPU of 2018+ or dGPU <2 GB |
| High | 4x | 60 | on | 4x | on | on | 0 | current default for 1080p dGPU |
| Ultra | 6-8x | 60 | on | 8x | on | on | 0 | unchanged |
Auto-detection (launcher ReadVideoMemory :226 + ReadScreen :244; today the choice is by screen height only: 1080p -> 4x, 1440p -> 6x, which is far too heavy for an iGPU):
rec = min(by screen, by GPU, by CPU, by RAM). GPU: DXGI_ADAPTER_DESC1 flags (software -> Minimum), DedicatedVideoMemory <1 GB (iGPU, shared RAM) -> Low (1x), <2 GB -> Medium, <4 GB -> High, else by screen;
D3D11CreateDevice with null levels to read the FL (<11_0 -> message). CPU: physical cores via GetLogicalProcessorInformationEx: <=2 -> Minimum/Low, 4 -> up to Medium. RAM (GlobalMemoryStatusEx): <6 GB -> pack mip skip 1 and
no more than Medium. Show the reason in the launcher ("Low: 2 cores, 4 GB"), let the player override; keep the `recommended` amber diamond. A first-run 20-second benchmark (HP2_BENCH_AT already
gives refreshes/s) is the accurate option and needs Opus design together with L12.

## 5. Needs Opus-level design
L1 (guest wait detection, timer polling semantics, wake sources), L12 (runtime scale switching + hysteresis), L10 (changes the HD look), L8 (scheduler/fiber change), the benchmark-based preset.
Open question to settle with one clean run (no concurrent builds): is the D menu stall (2x + pack + 2 cores) CPU starvation or a real presenter/GPU cost at 2x in menus.
