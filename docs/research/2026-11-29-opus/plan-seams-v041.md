# Seams at the 4:3 band edge (owner's v0.4.0 shots) — closed plan + result (Opus, vs 321e577)
Metric: 3840x2160 window shots (HP2_WINDOW_H=1080; back buffer 2x), "flat-gated" step = |px(xs-2) - px(xs+1)| (max channel) on rows
whose 8 px either side are flat within 2; xs = GS 64 -> x480, GS 448 -> x3360; control column GS 256. Target: 0 rows > 3/255.
Runs: .cache\native\seams\{A-base-tex (v0.4.0, 4x, pack), B-notex-4x, C-tex-4x, D-tex-8x} (forest route of pt2.ps1, Start at 100).

1. Pause seam (x 1680) — FIXED, c855785
 Cause: QueueStrip (gs_gpu.cpp) copied the quad's vertex colours, so Gouraud-faded quads restarted their fade beside the band
 (owner px: red rule 48 inside / 184 outside, white line 62 / 203, rows 11 / 7). Second cause: base row bars x..455 unclipped
 in pause + strip from 448 = double blend, light 6-col stripe (B: 514 rows > 3, max 18).
 Fix: strip vertex colour/alpha = triangle plane at the edge (gpuscale::PlaneAt, clamped); strip texture coordinate = what the
 band's outermost pixel samples (uEdge +- du*0.5/g_scale); UiAnchor clips the base quad to 447/64 on an extended side;
 FrontEndClip keeps that clip for a slide-in with a strip. Test: edge_strip_takes_the_colour_at_the_quad_edge.
 Result: right edge v0.4.0 166 rows > 3 (max 22) -> 4x 7 (max 6), 8x 21 (max 7); left 0-1. Residual: header 1-texel bevel rows.

2. EA logo grey lines (x 262 / 1680) — FIXED (analysis only, not captured), 308453d
 Cause: PSBars kept 'over' (picture past the content edge, meant for anchored menu elements) during movies: window px 262 maps to
 GS 63.87 = the player's black separator blended at N x -> 143 grey; 263/1679 -> 233/234.
 Fix (d3d11_present.cpp): DrawBars(movie) -> barPrm.w = 2: keep = 0, ContentRect inset 1 GS column each side.
 Verify (not done, launch budget spent; EA logo starts after the Memory Card notice, later than 12 s game time without fast
 boot): shots in the EA logo at 4x and 8x; every column of rows 1000-1100 >= 250 (white) from 0 to 3839.

3. Main menu seams — FIXED, 46db7c6
 Evidence (HP2_HUD_LOG 'layer:' profiles): full-height layers 512x512 clamped: background (alpha 127), grid lines (alpha 20,
 lines 115-127 every ~10.8 GS col), black vignette (alpha 126 -> 60 over 64 cols from the LEFT edge; right edge flat 24).
 Mirroring the vignette doubled its darkest part (v0.4.0 luma rows 700-1300: 6.4 at x0, 2.0 at seam, 14.6 at x960 = the dark
 stripe 120-400 of 1920). Mirroring the lines about the edge made a 2..7-col line pair at the seam (bottom-right seam).
 Red rule gap / top-right header mismatch = cause 1.
 Fix: LayerExtend + gpuscale::FeLayerExtend (smooth -> Hold: QueueStrip of the edge column) and gpuscale::FePeriodicAxis (lines
 -> mirror about the nearest whole line: axis 68.21 / 446.29). HP2_UI_GRID_MIRROR=1 = old. Tests: fe_layer_hold_*, fe_periodic_*.
 Result (4x C, 8x D): left side flat 1.5 from the seam to the frame edge, grid spacing regular both sides, rule/header continuous.
 Residual > 3/255 at x 64 (~180 rows, max 12): the wireframe-car art layer (x 64..354, y 0..400, not full height; the game cuts it
 at the band edge) and the header bevel (5 rows). Right edge: no flat rows fail.

4. Forest road shoulder — NOT FIXED, pack-dependent
 A/B same spot (lap 11.05-11.21 s, cabins): no pack (B shot_62) light dirt; pack (C shot_62, D shot_62) large flat dark polygon
 with straight edges right of the car. Ruled out: replacement alpha lost (a KeepOwnAlpha guard never fired in D; reverted).
 Next (1 launch): pack run, HP2_PRIMLOG_AT=<s at the spot> HP2_DRAW_LOG=3 (+HP2_TEX_TRACE=1): find the draws covering that area,
 their tex0/hash (texpack hash), the replacement PNG in downloaded build\textures\replace*; compare with HP2_TEX_DUMP original.
 Likely a pack replacement whose colour is wrong (a dark asphalt image under a dirt hash) -> pack issue, not runtime.

Captures (1920x1080): .cache\showcase\v0.4.1-candidate\ (main-menu-4x/8x, pause-4x/8x, before-v040-*, forest-*); no EA capture.
Pitfall found: an HLSL keyword ('in') in kHlsl makes present::Init fail silently -> GDI path, no window shots; check with fxc.
