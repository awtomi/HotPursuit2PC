# ADR 0039 - First-run experience (OOBE) in the launcher

Status: accepted

## Context
A new player had to find the disc step, then guess the picture settings, the language and the controls on their own. The launcher's
old first-start prompt only asked about "Reduce animations and effects". We want one short guided setup that leaves the PC in a good
state, never nags an existing install, and can be skipped at any point.

## Decision
- **Where it lives:** the launcher's wizard (`launcher/src/main.cpp`, `PaintWizard`, screens `Step::Language / Disc.. / Profile / Look /
  Controls / Summary`). The decisions that can be tested without a window are in `launcher/src/oobe_profile.h` (no UI, no files):
  step sequence, quick-profile cards, state rules, installer language seed, Controls presets. Tests: `launcher/tests/test_oobe_profile.cpp`.
- **Steps:** 1 Language, 2 Disc (copy, check, prepare; skipped when the disc is already valid), 3 Profile (quick setup cards), 4 Effects
  ("Reduce animations and effects", launcher only), 5 Controls, 6 Summary (each line jumps back to its step, then Play Now / Open the
  Launcher). Back, Skip Setup and Next sit on every step; LB/RB and Q/E move between steps.
- **Quick profiles:** Recommended, Balanced, Quality, Low-end, all derived from `hw::Recommend` (`oobe::PresetOf`). A card is written
  as the settings it stands for (`ApplyPreset`, then aspect and V-Sync). 60 fps is the ceiling of a card.
- **120 FPS is never auto-selected.** The "120 FPS (Experimental)" box is offered only when the display's refresh is an integer multiple of
  119.88 Hz (`oobe::Allow120`, `pacing::SyncIntervalFor`) and starts unticked.
- **Controls step:** four cards: Classic (PS2), Modern (triggers), Keyboard (default), Custom. Each shows a schematic and the six main
  actions (accelerate, brake, handbrake, nitro, camera, pause) with the button each is on. The preselected card follows the device:
  a controller found (XInput, the launcher's own `PollController` tracking) -> Classic, none -> Keyboard. A live test lights the
  label of every input held (controller) or the last key pressed (keyboard). While the step is open B only tests (it does not go
  back; LB/RB do). A card writes the same keys as the Controls page through the same save path (`SaveControls`: `[graphics]
  controller_layout`, `[controls] keyboard_layout / modern_context_switch` in `hp2native.ini`); `Custom...` changes nothing and opens
  the Controls page when the setup ends. A checkbox toggles `[overlay] startup_controls` (the controls card at game start).
- **Skip Setup** applies what was not chosen: the Recommended profile, and the controls default for the device (Classic with a pad,
  else the keyboard's Default). Anything picked in the run stays.
- **State keys** (`launcher.ini`, `[oobe]`): `version` (OOBE version the saved step belongs to), `step` (the step reached), `completed`
  (version finished or skipped; 0 never), `language_seed` (installer language, read only; `installed.flag` line 2 is the fallback).
  Current `kOobeVersion` is 1; a newer OOBE shows only when its version is above `completed`.
- **Migration:** an install with a valid disc, or one that already answered the old first-start question, counts as completed and never
  sees the OOBE. An OOBE already under way (`version != 0`) is never migrated. **Resume:** a restart returns to the saved step
  (disc steps only while the disc is not valid; never past the disc without one). Home has "Run Setup Again".
- **Language:** the saved language wins, then the installer's seed, then Windows' display language.

## Limits
- Controller detection and the test are XInput only (the first controller of slots 0-3); DualShock/DualSense in native mode, generic
  HID pads and steering wheels are not detected and show as "No controller found".
- The display's refresh rate is read from the primary adapter (adapter 0); a multi-monitor setup with the game on another display can
  differ.
- The Controls test lights labels but does not rebind anything; analogue pressure is not shown.
- The schematics are drawn for an Xbox-style pad and the default keyboard layout.

## Consequences
New first-run strings exist in all six languages (key parity checked by the i18n tests); the launcher clip audit covers every OOBE
screen, including the Controls step with and without a controller and with a test press.

## Addendum: Controls step as tabs, large diagram, face-button labels
- The four cards became tabs (Classic, Modern, Keyboard, Custom) over one large diagram. Switching slides the panels horizontally with
  `tab_slide.h`'s 160 ms ease-out (the amber bar under the tabs moves with them); with "Reduce animations and effects" it snaps. LB/RB,
  Q/E and the arrow keys (on a tab) switch tabs and apply the layout like a click; on this step Back / Next are the buttons only.
- The diagram is a generic GDI+ pad (silhouette, sticks, D-pad, face buttons, bumpers/triggers, Back/Start) or a generic keyboard, with
  leader lines to labels (accelerate, brake, handbrake, nitro, camera, pause, steer). Held inputs light up (the test). No console logos.
- New label-only preference `[controls] glyphs = xbox | playstation` (default xbox; `glyph_style.h`, `ctl::Config::glyphStyle`): the
  face buttons read A B X Y or Cross Circle Square Triangle, Start/Back read Options/Create in the diagram. Nothing is remapped (a
  PlayStation pad translated to XInput already has A = Cross). The launcher's legends and the in-game F1 legend / startup controls card
  draw the same style (`ctl::GlyphStyle()`, set by `ctl::Load`). It is also the "Labels" option on the Controls page. No brand detection.
- No layout fingerprint or `NativeState` change; the "Connect a controller any time" line was dropped to give the diagram the room.

## Addendum: upscaler source cards and the portable .pth runtime
- The HD Textures > Advanced upscaler area is grouped into three cards (Built-in, Downloadable ncnn, Import your own) that say where each
  upscaler comes from, its format, size and licence. "Import .pth model..." (badge `.pth`) is separate from "Import ncnn model folder...".
  Only urls already in the repo are used (Real-ESRGAN releases, the OpenModelDB page listed in THIRD_PARTY_NOTICES.md).
- `launcher/src/pth_runtime.h/.cpp`: pinned manifest (url, size, SHA-256 per file), download into `<data>\tmp\pth-runtime` after an explicit,
  localized Yes (never the system temp), size + SHA-256 verification before use (a failed file is the only thing deleted), install by
  extracting the embeddable Python, enabling site-packages in `python312._pth` and `pip install --no-index --no-deps` from the verified local
  wheels. A manifest entry with an empty SHA-256 (or url) makes the whole feature "not pinned": no download is offered.
- After a conversion (done, failed or cancelled) the launcher offers to delete the folder. `RemoveRuntime` removes only exactly
  `<data>\tmp\pth-runtime` (path assert, no link / junction at the folder or inside it, otherwise refused). `python_path` / `pnnx_path`
  still win over the portable tools; the .pth allowlist is judged before anything is downloaded.
- Status: the mechanism and its tests are in; the lockfile is incomplete (Python SHA-256, pip and the torch dependency wheels), see
  `docs/research/pth-portable-runtime.md`. The launcher never downloads anything until it is complete and the player agrees.

## Addendum (2026-12-12, page transitions)
- The launcher's pages animate with the configurable page transitions of ADR 0037's addendum (default Slide). The first-run steps (the wizard screens, including the Controls step's own tab slide) keep their previous behaviour: they do not use the page transition engine yet. Reduce animations and effects (asked in the Look step) turns the transitions off.

## Addendum (2026-12-12, .pth tool probe)
- "Import .pth model" no longer trusts any python/pnnx on PATH: a tool set counts only if pnnx exists and python passes `python -I -c "import torch, spandrel, sys; print('ok')"` (20 s, hidden, on a worker thread; the WindowsApps Store stub is rejected unrun; Ok results cached per path). Failing PATH tools -> the portable-runtime dialog (which says the found Python lacks torch/spandrel/pnnx); a failing python_path/pnnx_path override is a persistent error naming the tool. Decision logic: `hp2pth::DecidePlan` (unit-tested).
