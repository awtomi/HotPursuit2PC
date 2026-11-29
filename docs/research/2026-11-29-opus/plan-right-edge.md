# Right-edge remnants (16:9 front end) — Opus plan vs 858a06d
Evidence: run .cache\native\test\2026-11-29 131451 shot_3 etc.: px 840..960 (GS 448..511) show the PREVIEW picture mirrored (pink bands aligned with panel rows y≈80–385, light column px 840–855 = mirror of GS 433..448); HELP shots: panel fragment mirrored right of HELP. No HUD log in that run (inferred from geometry+code).
Root cause: gs_gpu.cpp:1524-1525 (df675dc, bug 6(2)) — `grid = tex.w>=256 && tex.h>=256 && (st.clamp&0xF)==5; if (tex.w<64||tex.h<64||(!grid && !FeActive())) return false;` accepts every textured, ZMSK, far-depth full-band quad ≥64x64 on any front-end screen (preview, HELP layers). Triangle/Sprite (:1725, :1751) then skip HudEdges/FrontEndClip (not clipped at 447) and a mirrored copy (scissor 448..511) is queued (:1527-1538); g_gridSeen set (:1526) → side bars off, nothing hides it. Not caused by IsRightSlideIn, edge strips or UV clamp.
Fix (gs_gpu.cpp): background-phase gate.
1 near g_strips (~:1427): `bool g_feBgPhase = true;`
2 HudFrameEnd (:1338) after ++g_frames: `g_feBgPhase = true;`
3 FeGrid :1514 geometry rejection sets g_feBgPhase=false before return false (fold scissor test :1515 in: `(st.scissor & 0x7FF) > 66`); also for n>6 / !tex.pix rejects (:1507).
4 :1525 → `if (tex.w<64||tex.h<64||(!grid && (!FeActive()||!g_feBgPhase))) { g_feBgPhase=false; return false; }` (rejected layer falls through to HudEdges/FrontEndClip, clipped at 447).
5 Set g_feBgPhase=false in the else branches of Triangle (:1726-1730) and Sprite (:1752-1756) whenever FeGrid didn't accept.
Helper (unit test): gpuscale::FeMirrorLayer(grid, feActive, bgPhase, tw, th) = tw>=64&&th>=64&&(grid||(feActive&&bgPhase)); cases: 512 clamped grid → true; 128x128 FE bgPhase → true; !bgPhase → false.
Risk: a background drawn after another prim falls back to side bars (safe; g_gridSeen not set).
Verify: HP2_HUD_LOG on menu script: grid: mirrored lines only 512x512 (2/frame on main menu), none non-512 on HELP. Shots 3,5,5.5,7,8,9: px 842..958 at y 90,170,230,330 = grid colours, no pink/grey bands or light column 840–855. HELP shots 12–15: no panel fragment. Memory Card/loading sides still filled; slide-ins still enter from px 960.
