# Polish after v0.4.1: forest shoulder (HD pack) and pause header bevel (Opus, 2026-11-30)
Runs: worktree .cache\polish\L1..L5 (8x unless noted, 3840x2160 window shots, owner's pack). Captures: .cache\showcase\polish-v042\.

1. Forest road-shoulder dark polygon (pack only) — FIXED
 Evidence: HP2_TEX_PROBE (new, gs.cpp) at the cabins (lap 11.33): the near ground is drawn by 41E671B06F9BA49A (PSMT4 128x128,
 ALPHA 0x0A = output Cs, texture alpha written to the frame) then the gravel 0341C648847DE4BA with ALPHA 0x58 (Cs*Ad + Cd).
 The first texture's alpha is a gravel mask, not transparency: the game shows its colour where alpha is 0 (dirt). The pack's
 file has a flat dark fill there (hp2-texup's model path, OpaqueFilled, grew the visible asphalt into the "holes"): colour
 under the original's transparent texels differs by 29/255 on 80 % of it (alpha and visible colour match: 2.8 / 4.6).
 CBEEBC9D/3E6EFA96 (near copies) were not the cause; every probed replacement matches its original in alpha.
 Fix: texpack::CheckReplacement/RestoreHiddenColour (on load, against the texels it replaces): such a replacement gets the
 original's colour back, bilinearly enlarged, in its fully transparent texels (visible texels untouched); a replacement whose
 alpha differs by > 24/128 on average is not used. 17 files of the pack restored in a race (log lines "colour under the
 transparent texels restored"). hp2-texup: OpaqueFilled keeps the hidden colour when it is a picture (HiddenColourIsPicture).
 Result: lap 11.07 at the cabins shows light dirt like the no-pack run (forest-after-8x vs forest-before-v041).
 Owner action: none needed (the runtime repairs the pack on load); a pack regenerated with the new hp2-texup is correct as made.

2. Pause header bevel step at GS 448 — FIXED
 Causes: the edge strip's state was copied before HudEdges marked the quad sharp-bilinear (strip filtered plain bilinear: the
 1-texel bevel half a texel off, 15/255); strips took the colour/u at the quad's far end (455) instead of at the seam 448
 (bottom line ramp: 4/255). Fix: gpuscale::StripScissor (strip filtered like its quad), gpuscale::StripSeamX.
 Header rows (8x window rows 440-475) at GS 448: v0.4.1 19 rows >= 3, max 15 -> 8x 3 rows max 3, 4x 8 rows max 4 (non-flat
 rows: the scene behind the translucent bar); flat-gated rows > 3 over the whole panel: 25 (max 15) -> 0 at 8x and 4x.
 GS 64: 0-1 flat rows > 3 (scene background), as before.
