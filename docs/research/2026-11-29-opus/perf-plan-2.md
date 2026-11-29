# Performance round 2 (HEAD 7cd1bd9), closed plan

Runs (release exe md5 93c2f2e8 = HEAD build, copied to the test exe before every launch): `.cache\native\perf2\20261129-151556\`
R1-verify (L2 route, HP2_VERIFY_CACHES=1), R2-measure (L2, user settings), R3-sample (L3, HP2_SAMPLE=37), R4-res2x (L2, HP2_RES=1).
Script: `.cache\research\pt2.ps1` (scratch copy with an `-Extra` env table). Windows: countdown 88-97 s, race 97-136 s, race2 146-176 s
(stutter.log game seconds; same windows as the a30f5b1 numbers). BMP shots archived to `D:\Claude Files\_to_delete\hp2-perf2-20261129-151556`.

## 1. Correctness
R1: **0 mismatches in 15,385,248 cache checks** (texture hits 83,770, misses 99,528, block rows 8,568,751). ee1e9bc's fixes hold.

## 2. HEAD metrics (ms per refresh, means over the window)
| | a30f5b1 8x | HEAD 8x (R2) | HEAD 2x (R4) |
|---|---|---|---|
| countdown fps mean / median / stalls | 42.9 / 45.5 / 11 | 44.4 / 43.0 / 35 | 53.9 / 57.0 / 15 |
| race fps mean / median / stalls | 52.3 / 55.0 / 12 | 54.9 / 60.0 / 46 | 54.1 / 58.0 / 72 |
| race2 fps mean | 50.9 | 60.0 | 60.0 |
| GS busy % (cd / race) | 99 / 95 | 98 / 88 | 93 / 90 |
| GS set-up (cd / race) | 9.2 / 8.4 | 12.1 / 11.2 | 11.3 / 11.3 |
| textures / transfers (cd) | 0.81 / 4.32 | 0.51 / 1.40 | 1.17 / 1.71 |
| lock wait / presenter swap (cd) | 1.31 / 1.48 | 2.22 / 2.76 | 0.15 / 0.28 |
| GPU uploads (cd / race) | 20.6 / 17.5 | 13.7 / 24.8 | 27.2 / 30.6 |
| game code / VU1 / wait GS (cd) | 9.9 / 2.7 / 5.2 | 7.6 / 3.4 / 5.2 | 8.0 / 3.6 / 2.4 |
| longest stalls (88-136 s) | 5 refreshes | 9 refreshes x6 (124-210 ms) | 5 refreshes |
Run-to-run spread is large (R3 sampled: countdown 52.6, race2 43.1). Findings:
- F1 **Long stalls are GPU back-pressure at 8x.** All 7-9-refresh stalls in R2 (86.7-87.4 s, 96.8, 103.0, 126.6-128.4 s) show presenter swap
  (g_swap->Present, d3d11_present.cpp:1248) 9-22 ms/refresh with the gfx lock held, GS lock wait 7-20 ms (setup = lock wait + ~1.5), and the
  GPU interval 18-28 ms. Same route at 2x: lock 0.15, swap 0.3, no stall over 5 refreshes.
- F2 **The "GPU ms" counter is not GPU time.** GpuTimerFrameEnd (gs_gpu.cpp:1831-1871) opens each interval at the previous frame's end, so it
  reads the frame interval on the GPU timeline: 16.67 in menus at 8% GS busy, ~2 ms in turbo boot. It only shows GPU load when the GPU is
  saturated (F1).
- F3 **Texture re-uploads are false misses.** 13-26 GPU uploads/refresh; ~60% of them get an HD replacement that already exists (perf lines
  at vblank 6000-7200: 7.4-9.6k "pack uploads HD" per 600 refreshes for 202-203 distinct replacements). So the same texels get decoded,
  hashed and uploaded again ~40x per 10 s. Cause: RawHash (gs.cpp:1152) hashes whole 8 KB pages, plus the next page for unaligned textures
  (gs.cpp:1203-1213, ee1e9bc). Any neighbour upload in a shared page changes the content key (gs.cpp:1234).
- F4 **Set-up rose 2-3 ms vs a30f5b1** (9.2 -> 12.1 cd at 8x; 11.3 at 2x, where lock wait is 0.15). Transfers fell 4.3 -> 1.4 (P4 works).
  The likely cause is the spill-page hashing added in ee1e9bc (more bytes per stale lookup; 117-145 stale lookups/refresh in the race). It
  runs inside Kick -> DrawTriangle -> GetTexture, so it counts as set-up.
- F5 Profile, GS thread (R3, 53,925 samples): gfx::Lock wait in gpu::Flush (gs_gpu.cpp:777) 24.6%, idle 10.3%, Kick 6.5, PutBlockRows 6.4,
  gs::GetTexture 4.4 + decode rows 1.5, MakeKey 2.8, CoversPages 2.8, DoGifPacket 2.8, DrawTriangle 2.5, DoRegWrite 1.8,
  gpu::GetTexture 1.6 + map 1.0 + GpuTexture 1.0 + CreateTexture2D 1.1, Bounds/Limits/Add/Triangle 4.7, HudEdges 1.1, FeGrid 1.0.
  ~1000 batches and ~28-33k primitives per refresh (about 30 per state). Band workers 100% idle.
- F6 Profile, game thread: waiting in gs::Present 25.8%, Step (self) 13.6%, translated VU1 800751A8 ~10%, SwitchToFiber ~9.5% (it shows as
  KERNELBASE TlsGetValue+0x15f..0x280 from main.cpp:2751/2544), NowQpc 5.4%, VifUnpack 4.2. The game thread is not the limit (it waits for the GS).

## 3. Plan (in order; each item has an env switch back to the old behaviour)
**G0 Real GPU timing (measurement first; no behaviour change).** gs_gpu.cpp:1831: open the interval at the first gpu::Flush after a
Present (flag set in Present at :1890, checked at the top of Flush :774 under the lock: `if (g_gpuFrameOpen==false) {Begin(disjoint); End(begin); open=true;}`)
instead of at the previous frame end. Add a second timestamp pair around the presenter's pass in present::Draw (d3d11_present.cpp:994 ->
before :1248), giving the new perf counter `presentGpuMicros`. Both go into the stutter line ("GPU frame x ms, present pass y ms").
Measure: the same L2 run, 8x vs 2x. Also log `typeperf "\GPU Engine(pid_<pid>*engtype_3D)\Utilization Percentage" -si 1` from pt2.ps1.
Risk: none (development counter). Test: build + 16 tests.

**G1 Cap the HD anisotropic taps by the internal scale.** gs_gpu.cpp:961 `c.hd[2] = g_aniso` becomes
`std::max(1, g_aniso.load() / std::max(1, g_scale))` (8x -> 2 taps, 4x -> 4, 1x -> 16). `HP2_ANISO_FULL=1` keeps the old value. Why:
HdSample (gs_gpu.cpp:121-142) does up to 16 taps x 4 Loads x 2 levels, with an integer division per Load (HdWrap :105). Cost scales with pixel
count x taps, and 8x is 64x the pixels. Supersampling already averages 8x8 sub-pixels per output pixel along both axes. Evidence: F1 (GPU-bound
only at 8x). That HD sampling is the dominant GPU cost is an inference; G0 confirms it with an A/B of HP2_ANISO_FULL in the same run.
Expected: the 100-210 ms stalls go away and the countdown gains 5-10 fps at 8x. Risk: low, a visual difference only on oblique HD
surfaces. Check with a screenshot A/B of the road at 8x. Test: build + tests.

**C1 Hash only the blocks a texture reads (fixes F3 and F4).** gs.cpp: new `TextureBlocks(src, psm, tw, th, out)` next to TexturePages
(:1127). It walks texel tiles of the format's block size (CT32 and T8H/T4HL/T4HH via the CT32 surface: 8x8; CT16/CT16S 16x8; T8 16x16;
T4 32x16) over [0,tw)x[0,th). Each block base is `SurfPage(src,x,y) + ((kind==I4 ? SurfOffset>>1 : SurfOffset) & ~255)` (gs.cpp:276-282).
`BlockHash(list)` replaces `RawHash(hashPages)` at gs.cpp:1213; delete the hashPages/spill block :1203-1211. This is exact: every texel the
decode reads lies in a listed block, including the next-page spill. Keep the page versions as the stale trigger (:1184). Also normalise the
content key's texa to 0 when the decode ignores TEXA (indexed with a CT32 palette, CT32 textures), gs.cpp:1234. `HP2_PAGE_HASH=1` = old
hash. Tests (tests/test_gs_texcache.cpp): (a) two 64x64 T4 textures in one page: a neighbour rewrite gives no decode; (b) one changed own
texel gives a decode; (c) an unaligned texture whose spill-page bytes change gives a decode (keeps ee1e9bc's case); (d) T8H over CT32 data.
Then one R1-style run with HP2_VERIFY_CACHES=1: 0 mismatches. Expected: uploads <5/refresh, textures ~0.2 ms, set-up -1 to -2.5 ms. Risk: low-medium.

**C2 Per-primitive state memo (F5: ~23% of GS busy is repeated lookups for an unchanged state).**
(a) gs.cpp GpuTexture (:1911-1930): a static memo {tex0 without CLD, g_texa, g_memEpoch, g_clutVersion, gpu::TargetEpoch(), result
gpu::Texture, noPack note}. Call FlushTransferPages() first; on a full match return the stored result (and gpu::Note when noPack).
`g_memEpoch` is a new u64 bumped next to both page-version bumps (gs.cpp:224 and :342). gpu::TargetEpoch() is bumped in GetTarget create
(gs_gpu.cpp:557), MemoryWritten erase (:1223), DropAll (:1173), SetScale (:1243), and whenever Add/:1819 grows a target's usedRows (it changes
CoversPages).
(b) gs_gpu.cpp Add (:1156): memo of the last {State bytes, tex.pix.get(), tex.target, g_scale, TargetEpoch, g_texturesEpoch (bumped on
g_textures insert/erase and Replace), g_aniso} -> Key. Skip it when the GpuTexture entry is pending or dumpWait (its srv can still change).
With HP2_VERIFY_CACHES=1, every memo hit also builds the key fresh, compares it with SameKey and adds verifyChecks/verifyMismatches.
`HP2_NO_DRAW_MEMO=1` disables. Expected: set-up -2 to -2.5 ms/refresh. Risk: medium (invalidation). Gate: a verify run with 0 mismatches.
Tests: a test_gs_texcache case where an upload into a texture's page between two triangles must give the new pix (memo invalidated).

**C3 Present outside the gfx lock (F1/F5: 24.6% of GS samples wait for the presenter inside Present).** d3d11_present.cpp:994: make the
guard a `std::unique_lock`. After the last draw/screenshot (:1246), unbind the back-buffer RTV (`OMSetRenderTargets(0,nullptr,nullptr)`),
end HeldTimer, `unlock()`, then g_swap->Present. This is safe because the device is multithread-protected (d3d11_present.cpp:742-744) and only the
presenter thread presents or resizes. `HP2_PRESENT_IN_LOCK=1` = old behaviour. Expected: lock wait 2.2 -> <0.5 ms in the countdown. It does not
help while the GPU itself is saturated (G1 handles that). Risk: medium (driver-internal locking). Measure lock wait / swap / setup in
the same L2 run. Revert if lock wait does not drop.

Order: G0 -> C1 (+verify run) -> G1 (A/B) -> C2 (+verify run) -> C3. Target at 8x: countdown >=55 fps, no stall >5 refreshes, race median 60.
Measure every step: L2 route, 1 launch each, compare the window means with section 2; one L3 sample at the end.

## 4. Not in this round (risky or unproven before a release)
- Deferred batch recording when the gfx lock is busy (try_lock + replay). It needs srv/target lifetime pinning. Only if C3 fails.
- Hardware sampler (SampleGrad + mips + HW aniso) for HD textures with REPEAT/CLAMP wraps. It would be the big GPU win but changes the ADR 0023 look.
- Splitting GS set-up onto the idle band workers (sequential register stream; a large refactor).
- Game thread: a same-thread fast path in Step/GiveUp (main.cpp:2539-2545) to skip the SwitchToFiber round trip, and one rdtsc pair per slice
  instead of per entry (main.cpp:2533-2535). Count GiveUp reasons per refresh first. VU1 800751A8 codegen (vulift) is out of scope.
- NowQpc 5.4% (game thread): it runs per scheduler pass (DeliverInterrupts main.cpp:1163) plus the test-only `--seconds` check (main.cpp:2755,
  absent in the player's runs). Not worth it while the game waits for the GS.
