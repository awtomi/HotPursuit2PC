# Opus code review aa38802..HEAD (read-only, unreproduced)
1 [med] gs_gpu.cpp UiAnchor+HudEdges(~1545): band panel gets Stretch strips AND ExtendToEdges → double draw at sides, darker seams x=64/448 on translucent pause. Fix: one path only.
2 [med-hi] UI corner groups never cleared on screen change; persist 8 frames, dilated ±32/±2 → new screen elements wrongly shifted then snap; merge updates first match only → duplicates. Fix: clear on UiFrameNow false→true / sharp box-pattern change; require direction agree with UiCornerMode of own box.
3 [low-med] g_menuPanelClock/g_feSeen never reset; g_frames only advances on drawing presents → after load, first 3 race frames treated as menu. Fix: real-present timing or reset on frame with 0 FE quads.
4 [med] box filter xb<=460 vs corner hi+8s=456 mismatch; group membership lacks in-band check → leftovers 440..470 shifted +64 instead of clipped. Fix: xb<=456 for right groups, xa>=0 for left.
5 [low-med] frameH 448 (UiCornerGroups/UiAnchorMode) vs movie_fit kFrameH 444. One constant.
6 [med] EdgeUniform/QueueStrip: tex.w stride vs tw=1<<TW for STQ; inner=col±6 clamps to col for tex<7 wide (always passes); ignores CLAMP region offset. Fix: same width basis, skip strips if tex.w<8.
7 [low] FlushStrips must stay right after Add of own prim (uses main prim tex for Limits); QueueStrip drops n>6 silently. Comment.
8 [med] main.cpp g_aviLsn = last AVI header read (any) → wrong kMovies entry possible. Latch sector at movie start (g_movieCount change); check avih size.
9 [low-med] d3d11_present.cpp:1107-1134 static forcedBars not always cleared → stale bars shift 1 frame. Always clear in else branch.
10 [low] glint: stale cbuffer b2 when GlintNow false → frozen band; shader /gPrm.z div0. Write phase -1 / flag; max(gPrm.z,1e-3).
11 [high conf, low impact] launcher/src/main.cpp SlideWorker ~1272 reads sl.winW/winH after unlock → race. Copy under lock.
12 [med] slideshow: want overwritten while busy, single ready slot → newer request lost, asked stays true → rotation stalls; readyIdx stale after list change; sl.dead never reset. Track outstanding idx, re-ask on mismatch, reset dead/failures on shots change.
13 [low, unverified] detached thread launcher main.cpp:283 may outlive GdiplusShutdown — check no GDI+ use.
14 [low] F1 MouseWheel: SettingsChanged on every tick if Navigate(Up/Down) returns true → re-apply window/fullscreen; g_splitX stale after resize.
15 [low] KeepRuns/UiCornerGroups O(n²) up to 768² per frame on GS thread; silent caps 512/768 → late glyphs not in runs. Sweep by y / union-find.
