# ADR 0016 — A launcher for players: first-run setup, Play, settings, saves and screenshots

- **Status:** Accepted (2026-11-27)
- **Depends on:** ADR 0009 (code package), ADR 0012 (native runtime), ADR 0013 (settings overlay), ADR 0015 (game patches)
- **Owner requirements in play:** a polished PC experience "similar to Azimuth"; the user provides their own disc; no
  emulator layer; the port's own UI in Hot Pursuit 2's visual language

## Context

Until now a player ran `tools/install-native.ps1`, chose the disc folder in a folder picker, waited in a console and
double-clicked `Play.cmd`. Settings existed only inside the game (F1). There was no place to see whether the disc and the
translated code were in order, nothing to do after an update but run the script again, and no way to manage saves.

Azimuth (the Forza wrapper by Almost There Games) is the reference the owner named: its launcher finds the games, shows
each with **Play** and **Settings**, has graphics presets per game, and offers save backups and a photo gallery (read from
public coverage of its 1.0 release; its own pages were not read). Its look and code were not used.

Two facts make a launcher able to do the whole setup on the player's PC:

- `hp2recomp package` compiles *and links* `hp2code.dll` itself (LLVM and LLD inside the executable): preparing the game
  needs no compiler on the player's PC, only `hp2recomp.exe`. On the development PC: 2.4 s translation, 26–28 s
  compilation (16 threads), 0.1 s link.
- The converter's manifest (`converter/data/slus20362_rom_manifest.tsv`) has the size and SHA-256 of all 27 files of the
  supported disc, so the launcher can check a copy file by file.

## Decision

A new program, `HotPursuit2Launcher.exe` (`launcher/`), sits next to the game in the game folder together with
`HotPursuit2Native.exe` and `hp2recomp.exe`.

- **Drawing:** Win32 + GDI+ (a Windows component; no new dependency), a 1280×720 logical layout scaled to the monitor's
  DPI, its own title bar on a frameless window (DWM shadow and rounded corners). **The game's own front-end style**,
  matched by eye against its main menu and shared with the in-game settings menu (`native/src/hp2_style.*`): a navy
  blueprint grid on near-black, brushed-steel strips (title and ticker), a heavy italic silver page title with a black
  outline (Arial Black, leaned), a red rule with a thin white one under it, menu rows on dark translucent bands with
  condensed bold outlined lettering (Bahnschrift SemiBold Condensed), the focus in orange with an orange underline, small
  list cells like the game's music list. Every image and letter is drawn by the program; no image or font of the game
  is used and none is in the repository.
- **Input:** mouse, keyboard and the first Xbox controller (XInput, loaded at run time): D-pad/stick move, A select,
  B back, LB/RB pages, Start plays.
- **First-run setup (when there is no usable disc):** 1 Disc — the drives that hold the game (a DVD or a mounted `.iso`,
  polled every 2 s) are offered for copying into `<game folder>\disc` (so the disc need not stay in), or the player
  chooses a folder with the disc's files (used in place, read-only); a wrong region or edition is named (from
  `SYSTEM.CNF`). 2 Check — every file against the manifest. 3 Prepare — `hp2recomp package` with a progress bar driven by
  its messages. 4 Ready — on a new installation the picture quality is set for the monitor (the guide's table: up to
  1200 lines 4x, up to 1600 lines 6x, above 8x).
- **Pages:** Play (status of disc and package, PLAY, play time, the in-game keys, the reason when the last session ended
  badly), Settings (the in-game menu's settings from the same `hp2native.ini`, with an explanation per row and the
  recommendation; "Internal resolution" is shown as *Picture quality*), Memory card (what is on the card, back up, restore
  — restoring keeps the current card as a backup first), Screenshots (F12 in the game; the newest also becomes the
  launcher's backdrop), Disc & setup (check all files, prepare again, change disc, desktop shortcut), About (what the
  project is, the AI-assisted note, credits, trademarks, links).
- **Staying in step with updates:** `HotPursuit2Native.exe --check-package` (0.2 s, writes no log) tells whether
  `hp2code.dll` belongs to this runtime and this disc; when it does not, PLAY becomes *PREPARE & PLAY*.
- **Playing:** the launcher hides while the game runs and comes back when it ends (or closes, if the player chose so). The
  game's own log decides whether it ended normally (`Stopped: the window was closed`); otherwise the reason is shown with
  *Open log* and *Report a problem*.
- **The game:** F12 saves the window's picture as PNG (WIC, on its own thread) in `<game folder>\screenshots`; the
  settings table of the overlay is shared with the launcher (`ui::SettingCount`, `ui::Setting`).
- `tools/install-native.ps1` builds and copies the three programs; `-Rom` is optional (without it the launcher asks for
  the disc), and it starts the launcher at the end (`-NoLaunch` not).

## Consequences

- A game folder is self-contained: it could be distributed as a prebuilt download (no game material in it) and a player
  would need no Visual Studio, LLVM build or command line. Publishing such a release is a separate decision of the owner.
- Saves are files under `<game folder>\saves`; whether the game saves and loads a career end to end is still unverified.
- `--selftest` (ctest `launcher_selftest`) draws every screen off-screen; `--screenshot <dir>` writes them as PNG;
  `--setup-from <dir>` runs the setup from a folder as if it were a drive.

## Verified (2026-11-27, the development PC)

- Setup from the ROM folder in an empty game folder: copy 8 s, check of all 27 files 6 s, prepare 22 s; Ready chose
  the picture quality for that screen. Play started the game; the launcher hid and came back after the game window was closed, with the session
  counted. `--check-package`: 0 with the matching package, 5 without the disc. F12 wrote PNG files during the intro.
- Not verified: a real DVD drive or a mounted `.iso` (none here), the restore of a real save, an Xbox controller in the
  launcher, other DPI scales than 100 %.

## Addendum (2026-11-29): readable settings page and a screenshot slideshow behind the launcher

- **Settings page.** The rows now follow the ini keys (`SettingRow::key`, checked by `--selftest`): the list had drifted from the
  in-game settings and showed the wrong rows. It is laid out in two columns in reading order (Up/Down walk them in that order):
  Picture and Filters at the left, 16:9 layout (side bars, HUD at screen edges, letterbox) and General at the right, each group with
  an amber heading and rule. Larger type (rows 21 px on 34 px bands, explanations 17 px), the focused row has an amber bar, orange
  lettering and underline and shows `‹ value ›`; values are the brightest text of a row; a plate along the bottom explains the
  focused row (and shows the recommended picture quality). A small amber diamond marks the recommended quality. Nothing was removed;
  new: **Launcher Background** (Screenshots / Classic, `[launcher] classic_background` in the launcher's ini).
- **Slideshow background.** With screenshots in `screenshots\` next to the launcher (PNG, BMP, JPG, newest first) the window shows
  them one after another: slow zoom and pan (Ken Burns), the picture shifting against the mouse (parallax, eased), a 1.2 s
  crossfade every 8 s. Decoding and scaling (to at most 1920x1080, premultiplied) run on a worker thread; the window thread only
  draws two ready bitmaps. The darkening, the translucent blueprint grid, the steel strips and the whole interface are drawn into
  one transparent layer that is rebuilt only when something changed, so a frame costs one photo draw and one blend (30 Hz timer,
  no frames while minimised or while the game runs; double buffered through the existing memory DC, so no flicker). Without
  screenshots, with only unreadable ones, or with the option set to Classic, the previous opaque background is used.
  Cost: GDI+ scales a window-sized picture in about 10 ms (25 ms with its "Bilinear" mode) but copies 1:1 in under 1 ms, so the slow zoom is rendered into a layer slightly larger than the window only about 4 times a second and every frame pans that layer with whole-pixel 1:1 copies (Ken Burns drift and parallax). Measured at 1280x720 with the layer approach: about 13% of one core (the first, per-frame scaled version took about 70%).

## Addendum 2026-12-07: progressive disclosure, button weights, layout tokens
- **Progressive disclosure.** Settings keeps only Picture always open; Filters, 16:9 Layout, General and Launcher fold under a header
  (triangle, title, option count, rule), closed by default. The same mechanism serves Setup ("Versions": Check for Updates, Older
  Versions) and Textures ("Advanced": Real-ESRGAN Folder, Retry Low-Quality, Clear HD Textures, Open Textures Folder). Rows of a
  closed group are not added as widgets: no hit-test, no keyboard/pad focus. A group header is a normal focus stop (Enter/A toggles).
  An armed "press again" button is disarmed when a group toggles, and an armed Clear keeps Advanced visible. Closing a group clamps
  the page scroll to the new end.
- **Persistence.** `[launcher] group.<id> = open|closed` (ids: filters, layout, general, launcher, versions, advanced; Picture is
  always open). Parsed in `LoadConfig`, written in `SaveConfig` (`Config::groupsOpen` bit mask); unknown values keep the default.
  Pure logic and y-layout live in `launcher/src/settings_groups.h` (test_settings_groups).
- **Button weights.** Primary (accent fill: Play, Back Up Now, Check All Files, wizard Let's Go / Play Now / Try Again), Secondary
  (everything else), Danger (red outline: Clear HD Textures, Clean Caches; both confirm with "press again"). Colours come from
  `Theme::btn` (`ButtonColors`, `theme.cpp FillButtons`); Performance Mode flattens them to opaque and nothing animates.
- **Layout tokens.** `launcher/src/layout.h` (`hp2layout`): spacing tokens (kGapXS/S/M/L = 8/12/20/32, kRowH 34, kBtnH 44) and pure
  `VStack/HStack/Grid` helpers (test_layout). Home, Saves, Setup, About, Wizard and Textures use them.
- **Themes.** Game, Simple and System (light/dark) share the same layout; only palettes and `ButtonColors` differ. `--selftest`
  renders all of them with groups closed and open and checks overlaps, hidden controls and panel bounds.

## Addendum 2026-12-09: Storage page, screenshots manager, Real-ESRGAN import, fonts and contrast

- **Storage page.** `storage.h` (pure, tested) classifies the data root into categories (cache, HD textures, base game, saves, screenshots, disc copy, other) with bytes and file counts; only cache and HD textures are deletable. The page measures on a worker thread (a texture pack is thousands of files); "Delete all cache" / "Delete all HD textures (keep base game)" are Danger buttons that arm on the first press (the note names size and Recycle Bin) and run on a second worker on the second press: buttons are disabled meanwhile and `kStorageDeleted` posts the result. Deletes go through `recycle.{h,cpp}` (Recycle Bin, never outside the data root; a drive without one needs one more explicit press, ADR 0026 addendum). The measure worker uses a gate mutex so a refresh requested while a pass ends is never lost.
- **Screenshots manager.** `shots.{h,cpp}` (list, selection, rename rules; test_shots). Thumbnail grid (448x252, only rows near the viewport), 1920x1080 hero, full-size viewer, multi-select (Ctrl/Shift click, X), delete to the Recycle Bin (press again), copy image, rename (F2), show in Explorer. Thumbnails are decoded from a memory copy of the file and the cached thumbnail/viewer bitmap is dropped before a delete or rename, so the launcher never holds a file open.
- **Real-ESRGAN import.** `esrgan_import.{h,cpp}`: "Import downloaded upscaler..." takes the official `realesrgan-ncnn-vulkan-20220424-windows.zip` (or a .rar via Windows `tar.exe`), rejects zip-slip, oversize and incomplete builds, verifies size and hash of every extracted file, runs a quick start check and installs under `tools\realesrgan`; the previous upscaler goes to the Recycle Bin (or is kept under a new name). The downloaded file is recycled only if the player leaves that option on. The launcher still downloads nothing. The manual folder option stays in Advanced.
- **Fonts and contrast policy.** Body, rows and help text use Segoe UI Variable; Bahnschrift is for titles, group headers and Play only. Minimum text size is 16 px (the label fitter shrinks to that floor, then ellipsizes: translations of setting labels must fit). Secondary text keeps at least 4.5:1 against its panel in all three themes and Performance Mode (checked in test_theme).
- **Strings.** Every new English string has a translation in all five other languages in `native/src/i18n.cpp`; labels that did not fit at the 16 px floor were shortened rather than the columns widened.

## Addendum: audio, dead zone, drag and drop, diagnostics, disc artwork (2026-12-09)
- **Audio group** (Settings): Master, Music, Effects, Radio in 5 % steps, `hp2native.ini [audio]` (`audio_gain.h`, `audio_ini.h`). The game applies them live
  (`audio::SetVolumes`: atomics read by the mixer, a per-class gain ramped across each ~5 ms buffer, no zipper noise) and writes the ini only when the F1 menu closes.
- **Stick Deadzone** (General): `[controls] deadzone`, 0-40 % (`deadzone.h`); the sticks are rescaled past the dead zone, so there is no jump at its edge.
- **Drag and drop:** an ISO/BIN/IMG or a folder dropped on the window sets the disc (`dropclass.h`; the message filter lets an elevated launcher receive drops).
- **About > Copy diagnostics** (`diagnostics.{h,cpp}`): system, settings and the last log lines; the user and PC names and any drive:/Users/<name> prefix are replaced by placeholders (also inside the log tail).
- **Disc Artwork** row, Restore Default Icon, Storage "Delete disc artwork": ADR 0035. Labels that did not fit the 16 px floor were shortened in es/pt/fr/de/it.
- **HD Textures:** when the game wrote quarantine.txt in the data root (ADR 0018 addendum) the page shows how many replacements were skipped and a "Regenerate Skipped Textures" button (the full Generate).

## Addendum 2026-12-11: Vibration row

General group, after Stick Deadzone: "Vibration", a dropdown Off / 25% / 50% / 75% / 100% (default 100%), stored as `[controls] rumble` (percent) in `hp2native.ini` and read by the game through `rumble_ini.h` (`HP2_RUMBLE` wins). It scales the strength of the controller motors; the game's own per-player Vibration option (on by default) still decides whether the game asks for vibration. Labels and help are in all six languages and `Vibration` is in the label-fit test list.
