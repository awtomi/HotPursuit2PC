# ADR 0040 - Monitor selection

Status: accepted (not verified on real multi-monitor hardware)

## Context
The window opened wherever Windows put it; only the test-only `HP2_DISPLAY=<n>` index chose a monitor. Players with several displays
(different sizes and refresh rates) need to pick one, and the choice must survive plugging, unplugging and re-ordering monitors.

## Decision
- **Identity, not index.** `hp2native.ini [display]` stores `monitor=<id>` (the display target's device path from
  `DisplayConfigGetDeviceInfo`, else the GDI device name), `monitor_device=<\\.\DISPLAYn>` and the size hints `monitor_w/h`. An HMONITOR or
  a list position is never stored. Empty = Auto (primary).
- **Choice** (`native/src/monitor_pick.h`, pure, `test_monitor_pick`): same id; else same device name (and same size when the hint is known);
  else the primary monitor; an empty list means the OS default. It never fails.
- **Windows side** (`native/src/monitor_enum.h`, header only, shared by the game and the launcher): EnumDisplayMonitors + GetMonitorInfoW +
  current display mode + friendly name. The label is `Monitor N: name WxH @Hz`.
- **Where:** launcher Display page (dropdown, writes the ini) and F1 Display tab (moves the window at once with SetWindowPos: full
  screen covers the monitor's rcMonitor, a window is centred in its rcWork; no restart). Auto keeps Windows' default placement at start.
  `HP2_DISPLAY=<n|auto>` still works for test tools and wins over the setting.
- **Hot-plug:** on `WM_DISPLAYCHANGE` the list is read again and the window is placed on the chosen (else primary) monitor. A saved monitor
  that is not connected is shown as Auto, one `display: saved monitor ... not found` line goes to native.log, and the ini value is kept
  (it is rewritten only when the player changes the choice). The always-on `display:` log line names the monitor in use.

## Addendum: DPI awareness of the game
- The game exe had no DPI manifest: it was DPI-unaware, so on mixed-DPI setups (4K TV at 150 %+ next to 100 % monitors) Windows virtualized its rects and DWM scaled the window (blurry, wrong full-screen rect), while `HP2_DISPLAY` test runs called `SetProcessDpiAwarenessContext(-4)` at run time and therefore behaved differently from players.
- Now `native/res/hp2-native.manifest` (same settings as the launcher's: `PerMonitorV2` + `true/pm` fallback, `longPathAware`, Win10/11 `supportedOS`) is added as a source of `hp2-native`; CMake merges it into the one manifest the linker embeds (no second manifest, no conflict). The runtime call is removed.
- Every rect is therefore a physical pixel: `GetWindowRect`, `GetClientRect` (the presenter's back buffer and the overlay / startup card sizes follow it), `MONITORINFO`, `SetWindowPos`. The initial frame is sized with `AdjustWindowRectExForDpi` for the DPI of the monitor the window opens on.
- `WM_DPICHANGED`: in a normal window the suggested RECT is applied; in borderless full screen nothing is resized (the window stays on its monitor rectangle). Pure helpers and the policy are in `dpi_util.h` (`test_dpi`); ctest `dpi_manifest` asserts the built game and launcher carry a `PerMonitorV2` manifest resource.
- Not verified: no game run and no mixed-DPI hardware test.

## Not done here
144 Hz pacing is a separate step (ADR 0038 addendum).
