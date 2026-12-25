# Development quickstart (for people and agents)

The shortest reliable path through a change. Read this first; read an ADR only for the area you touch.

## Build and test

| What | Command |
|---|---|
| Build + all unit tests | `pwsh tools/build.ps1 -Preset dev` (expect `100% tests passed`) |
| Release build (what players and test runs use) | `pwsh tools/build.ps1 -Preset release -NoTest` |
| A game run with a short summary | `pwsh tools/scenario.ps1 logo\|menu\|race\|dump [-Pack .cache\native\packN] [-SideBars 0\|1]` |
| Summarise an earlier run again (no game) | `pwsh tools/scenario.ps1 race -Run "2026-11-28 150112"` |
| Compare two builds' captures or timed runs (no game) | `tools/compare-captures.ps1`, `tools/compare-runs.ps1` (docs/route-test.md) |
| HLSL check before running (any HLSL error breaks every presenter shader) | fxc: `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\fxc.exe /T cs_5_0 /E <entry> <file>` |

`scenario.ps1` always builds first, then runs the game on another display, unfocused and muted, at 8× via
`tools/native-test.ps1`. It prints about ten lines: refreshes per second, GS set-up, texture-pack figures, logo centring,
the side bars' brightness per shot, and the paths of the shots. Open a shot only when the numbers look wrong.

## Where things are

| Area | Code | Decision record |
|---|---|---|
| Texture packs (hash, dump, HD drawing) | `native/src/texture_pack.*`, `gs_gpu.cpp` (`GetTexture`, `Replace`, `HdSample`) | ADR 0018 |
| Pack maker | `native/src/texup_main.cpp`, `upscale.*` (`hp2-texup`) | ADR 0018 |
| Side bars of 4:3 content | `native/src/side_bars.h` (logic, unit-tested), `d3d11_present.cpp` (`DrawBars`, `ReadBars`, HLSL `CS*`/`PSBars`) | ADR 0019 |
| GS emulation (software / GPU) | `native/src/gs.cpp`, `gs_gpu.cpp` | ADR 0013, 0014 |
| Settings rows and i18n | `native/src/overlay.cpp`, `i18n.cpp`, `launcher/src/main.cpp` (row indices) | ADR 0017 |

## Traps that cost whole test cycles

- `native-test.ps1 -NoBuild` runs the last copied **release** exe, not your dev build.
- Python or bash heredoc edits mangle backslash escapes (`\n`, `\t`, `\\`) in this environment. Use an editor or Edit
  tool for text that contains backslashes. The repository wants LF line endings (`.gitattributes`).
- PowerShell variable names ignore case: a `[string]$Run` parameter and `$run` are the same typed variable.
- `hp2-texup` folders are made absolute: the upscaler runs in its own work folder.
- Real-ESRGAN can write black images and still exit 0. `hp2-texup` now checks each result against Lanczos ("model results
  rejected"). Check a new pack against its dump before installing it.
- Alpha must never be enlarged with an overshooting filter: the renderer cuts the smoke haze at exactly GS alpha 4/128.
- Movies and the EA logo keep their own pace. Their timing in game seconds shifts with run speed, so take several shots.
- Don't run test games while the owner is playing the installed build (they share the GPU).

## Rules that always apply

No game data in git (ROM, ISO, dumps, packs, screenshots of game art: all under `.cache\`). Never delete: archive with
`py "C:\AI\Tools\file_guard\file_guard.py" archive ...`. Commit locally; push only when asked.
