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

## Not done here
Per-monitor DPI handling and 144 Hz pacing are separate steps.
