# v0.4.1 verification protocol (target: 2 launches)
Pre-launch (every launch): build release; `Copy-Item .cache\build\release\native\HotPursuit2Native.exe .cache\native\HotPursuit2Native-test.exe -Force`
then compare `Get-FileHash` of both; abort on mismatch (native-test -NoBuild does NOT copy, tools/native-test.ps1:50-59).
All scripts: `[Threading.Thread]::CurrentThread.CurrentCulture=[Globalization.CultureInfo]::InvariantCulture` (pt3.ps1:3); decimals with '.'.
Base env = pt3.ps1 `$base` (HP2_RES=5 8x, AA=1, VSYNC=0, ASPECT=0, TEX_DIR, SCREEN_LOG, LOG_WAITS, READBACK_LOG) + HP2_WINDOW_H (new, gs.cpp working copy).

## Launch 1 — 16:9, 1920x1080 window: menus + forest race (pt3.ps1 `L1-boot-menus-race` then reuse L2 nav)
Run `pwsh .cache\research\pt3.ps1 -Name L1-boot-menus-race -TsDir <ts> -Extra @{HP2_WINDOW_H='1080'; HP2_BARS_LOG='1'; HP2_HUD_LOG='<ts>\hudlog.txt'}`;
add ShotAt for EA logo burst = L1 env HP2_SHOT_AT times 10.5188..11.4 (every ~0.0167 s) from playtest1\20261129-133702\L1-boot-menus-169\env.txt.
Column mapping (16:9 pillar-free, 640 GS wide displayed as 4:3 content centred): window_x = off + gs_x*(H*4/3)/640, off=(W-H*4/3)/2.
1920x1080: off=240, scale=2.25 -> GS 62..66 = px 379..389, GS 446..450 = px 1243..1253. 3840x2160: off=480, scale 4.5 -> 759..777, 2487..2505.
| Obs (owner shot) | Frame | Measure | PASS |
|---|---|---|---|
| pause-seam.png | pause (L1 start@100, shot 110) | per row over panel height: |px(x)-px(x±3)| at GS 446..450 cols | max <3/255 every row incl. rules |
| ea-logo-lines.png | all EA-logo burst frames | per column within band edges + 2 px: column mean vs neighbours | no column/row deviating >=3/255 (no separator line) |
| main-menu-seams.png | main menu (shot 125/150) | GS 62..66 and 446..450 cols, mirrored grid region, red rules continuity | dark band delta <3/255; red rule has no gap (every px of rule row R>150) |
| road-shoulder.png | forest race (shot 175/200) | shoulder polygon area luminance vs road-side neighbourhood (same row) | no region >20 luma darker than baseline 0.4.0 shot of same frame, or visually absent |
| dust-squares.png | race dust/tyre smoke/fire (shots with HP2_SAMPLE 37..45) | edge hardness: max |grad| across puff silhouette (Sobel on alpha-blended puff region) | <=50% of v0.4.0 baseline (L3-forest-169-haze2, item6_smoke.png); no axis-aligned straight edge >8 px |
Perf gate (same run, stutter.log + native.log): countdown & race fps mean >=58, 0 stalls >5 refreshes; compare against 0.4.0 perf-plan-2.md numbers.
Optional 3840 check: crop same columns from 8x internal readback (gs_readback.txt) if no 4K display.

## Launch 2 — 4:3 regression spot check
`pt3.ps1 -Name L2-forest-user -Extra @{HP2_ASPECT='1'; HP2_WINDOW_H='1080'}`; shots 45/80/120: pause, HUD, smoke.
PASS: images identical (<3/255) to 0.4.0 4:3 except particle edges; no seam code active (BARS_LOG empty).
Report: table obs -> metric value -> PASS/FAIL with shot path.
