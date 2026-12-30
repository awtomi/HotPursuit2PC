# Changelog

Everything that changed, newest version first. While the project is young (0.x), a new minor version means "a big step";
there are no promises about compatibility between them yet.

Downloads are on the [Releases page](https://github.com/awtomi/HotPursuit2PC/releases). No game files are ever included:
you need your own disc of the North American PS2 release (SLUS-20362).

## [Unreleased]

### Added
- Nightly builds only, a developer tool: "Import texture pack (.zip)" on the HD Textures page.

### Changed
- Car paint textures are no longer sent to Real-ESRGAN (it redrew badges), and a result the model smooths too much is replaced by the classic filter.
- The release check refuses game textures and texture packs inside packages.
- The release check refuses a final version whose launcher would call itself a nightly (launcher/nightly.txt still there), a wrong number, and a launcher left from an earlier build.

### Fixed
- "PRESS START", the line of text under the menus, "LOADING..." and the memory card messages were soft and unevenly spaced at 1080p and 1440p: they now use the same sharp, even letters as at 4K.
- The same letters: the right leg of R, K and k ended in a curve; its foot is square again, as in the game's own font ("PRESS START").
- Select Car at 16:9: a logo leaving the strip at the left no longer shows a scrap of itself near the left edge of the screen.
- Menus with small text (Setup, Options): the first line ("Opponents") kept the old, unevenly spaced letters. The game cuts its top two texel rows at the panel's edge; cut letters are now recognised too.
- Select Car at 16:9: the manufacturer logos fade out under the left arrow as in the original, instead of being cut off while still bright.
- Select Car at 16:9: the brand strip, its arrows and the "Cars Unlocked / NFS Points" line keep their 4:3 distance to the right edge, and the orange divider between car classes no longer disappears behind a logo.
- Select Car at 16:9: the white box stands around the selected manufacturer again (it stayed 64 columns to the left of the strip).
- Select Car at 16:9: the car and its turntable stand in the middle of the picture.
- Select Car at 16:9: the empty turntable shown while a car loads stands where the car's own does and is no longer cut off at the left, nor followed by a faint strip to the edge of the screen.
- Select Car at 16:9: the grid along the top keeps its line spacing and brightness out to both edges, without a notch where the 4:3 picture ended.
- Select Car at 16:9: the now-playing box and Help stay at the left edge while a song's name shows (they jumped to the old 4:3 border).
- Select Car for two players at 16:9: the colour columns and the "Power" line stay in one piece (parts of them were moved to the edges), and the strip of colour at the right is gone.
- Select Car: Square (X on an Xbox controller) opens the car's figures; one press opened and closed them at once, so only the voice was heard.
- Select Car at 16:9: the car's figures (Square / X) stay in one piece in the middle; their letters were drawn beside their bars.
- HD textures made again (the logos of "Press Start" and the main menu, the letters, and every other one) were hidden by the earlier files: these went to textures\replace\_to_delete, inside the folder the game reads, and counted as the player's own. The game no longer reads a _to_delete folder, and earlier files go to textures\_to_delete.
- HD textures: smooth dark pictures (the empty platform shown while the car changes) came out as a few flat bands. "Retry Low-Quality Textures" makes them again, once, in a pack made earlier.
- The copy of the memory card made at the first start of another version: when it fails, the Home page now says so, the launcher does not go straight to the game, and the next start tries again (it was silent and never tried again).
- That copy is made before the new version changes any setting, also when a question is open at the start or the version before kept no number. A copy that fails halfway leaves nothing behind, the settings files are checked like the card, and a card that cannot be read is no longer taken for an empty one.
- The copy made before an update was trusted for good: if the update was cancelled, a later install of that version by hand made no new one. It now counts only while it holds the card exactly as it is.
- Updating a portable copy: the launcher opened its downloads folder and said "unzip into this folder", which made a second copy there, without your saves. The checked zip is now put next to the program, a message names that folder and stays until you close it, and then the folder opens with the zip selected.
- "Delete all cache" and "Clean Caches" remove only the update files the launcher downloaded. A copy of the program unzipped in the downloads folder went with them, with any saves made in it.
- An update that finished downloading while the game was open started its setup over the running game. It now waits until the game is closed.
- With "go straight to the game" and "close the launcher after the game" both on, the offer of a new version opened behind the game and was never seen. The launcher now stays open after the game when it has something to ask.
- "Starting the game... press any key to stay here" took only the keys the menu uses. Every key, mouse button and controller input stops it now, and Enter or A no longer starts the game at once.

## [0.6.1] — 2026-12-29

### Added
- **Update channel** (Disc & Setup > Versions): **Stable** (default) or **Nightly**, in six languages. Stable never offers a pre-release. Nightly offers the newest of the nightly builds (pre-releases tagged v0.6.2-nightly.N) and the releases. A nightly is the same program in the same folder, with the same saves and settings.
- A way back: with a nightly installed, switching to Stable offers the latest release, even though it is older. In the installed version the setup asks to confirm installing an older version.
- Before the updater installs anything, and at the first start of another version, the memory card and the two settings files are copied to saves\backups\ (named "before switching"; the Memory Card page restores the card from it). If the copy fails, nothing is installed.

### Changed
- A portable copy is updated in its own folder: close the launcher and unzip the download over it (before: unzip next to it, which made a second copy).

### Fixed
- Memory Card page: **Back Up Now**, **Export Backup**, **Open Saves Folder**, **Open Data Folder** and **Restore From a .zip** did not do their job; each opened a list of another page's setting (most of them a sound volume). Present in 0.6.0.

## [0.6.0] — 2026-12-28

### Added
- **Improve textures** button on the HD Textures page: after you confirm (licence, source and size are shown), the launcher downloads Real-ESRGAN (about 45 MB, official GitHub release v0.2.5.0), checks its SHA-256, installs it, makes the HD textures, redoes the low-quality ones and prepares them. Nothing is downloaded without that confirmation; it is not part of the installer. The upscaler's Download button does the same download, and its GitHub / Releases button now opens the repository that has that file. Adding it by hand still works.

### Changed
- HD textures made without Real-ESRGAN and Real-ESRGAN added afterwards: the HD Textures page now says so under the main button, and Generate Again (or Improve textures) redoes only the low-quality ones (nothing starts by itself).
- The five game logos (loading page and title, English and French; menu corner) are made at 4x with the Real-ESRGAN photo model, their letters get straight, even edges, and the "TM" and the title's copyright line are drawn again. These sharper logos need Real-ESRGAN: the Improve textures button can download it after you confirm, or you add your own copy. Without it, or with the built-in filter, they are as before. If your HD textures were made before this version, the HD Textures page offers Improve textures and says why: one press makes the five logos (and anything else that is missing or low quality), not the whole pack (old files go to textures\_to_delete). It is not offered when the UI upscaler is the built-in filter.
- Text is drawn with sharper edges and the same black outline: race display labels and times (Lap, Lead, Trail, Record, Current), menus, the pause menu, the BUSTED picture and split screen. Seen at 3x and 8x; at 1x the letters are unchanged.
- Even letters: from 3x, every letter of the menus, titles, pause, BUSTED picture and race display is drawn from a geometric outline, so stems, corners and the black outline (as thick as before) are the same on all of them. Five of the six fonts take their shapes from the Arial and Impact installed with Windows; the wide italic is worked out from your own disc, once, when the launcher prepares the game (some 15 seconds); if that was skipped, the first game does it in the background. Without those fonts the text stays as it was.
- Even spacing: letters stand where the text's own pen puts them, no longer cut to whole columns ("Pl ayer 1"), and pairs with too much or too little white are corrected. Lines keep their width. The point and the colon of race times stand closer.
- The screen titles ("Main Menu", "World Racing" and the others in that large italic letter) are drawn just as sharp.
- Redrawn sharp: the mini-map, the rear-view mirror frame, the X and stars panel, the dial numbers and the button icons. They are prepared in the background, so the first moments of a race can still show the old art.
- Controller buttons: the triangle is green, the cross blue, the square pink and the circle red, so each is told apart at a glance. The disc's own pictures give triangle and cross the same blue, and circle and square the same red. In the game's own icons this needs 3x internal resolution or higher: at 2x only the triangle clearly changes, at 1x the disc's pictures are drawn.
- Arrest picture (BUSTED): it shows the PC's date and time, with the month in full.
- When the memory card holds no save yet, the game's autosave is turned on (not under the PlayStation 2 Native Edition profile). An existing save keeps its own choice. Progress is kept only with autosave on or after a save by hand. Saving a career from start to finish has not been tested.
- Autosave overwrites the save without asking; the save before it is kept. Saving by hand (Options > Save/Load) still asks, and the PlayStation 2 Native Edition profile asks before every autosave, as the console did.
- The setup no longer starts HD textures by itself: its last screen asks, with the space they need. Every generation checks the free space first.
- Reset to Defaults puts back only the Display or Performance page in front; the language and controls stay.
- Change Disc opens the Disc step (drive, .iso or folder). Without a disc there is no green tick, Play reads Choose your disc, and Skip Setup leaves the setup unfinished.
- A portable copy updates with the zip. The new copy offers to bring saves, settings and disc from the old folder, and the question about older versions warns about saves.
- The upscaler device is called Automatic (recommended) instead of Safe (Direct3D 12).
- New one-page player guide, docs/PLAY.md, in six languages.
- Closing the window (X, Alt+F4) after a race that has not been followed by a save shows the "Quit to Windows?" question first; closing a second time quits. A Windows shutdown is not held up.
- Keyboard steering in a race moves to full lock over a quarter of a second of game time instead of at once. `[controls] keyboard_steering` in hp2native.ini: 1 this (default), 0 the old full lock, 2 direction buttons only (the game's own digital steering). Controller steering is unchanged. How it feels has not been judged.
- Heavy dust or smoke is drawn at half the internal resolution and laid over the full picture (4x and up), so that 8x can be kept through a full-screen cloud. On by default; cloud edges against nearer objects look slightly different. Turn it off with Low-resolution dust (F1 menu, Performance, or the launcher), or `[graphics] lowres_dust=0` in hp2native.ini.

### Fixed
- One long frame less in a race: cached textures that are no longer used are given back a few at a time instead of thousands at once.
- Fewer long frames in the heaviest moments of a race: less processor time per triangle, so other work on the PC is felt less.
- 16:9 race display: the stars fly into their holes and the lit X stays with its strip, the wrong-way icon glides into place without a jump, and the radar squares under the mirror are evenly spaced.
- 16:9, arrest picture: the REC mark, date, time and stars panel stand at the screen edges.
- 16:9 menus: on several screen changes the first picture of the new screen is no longer laid out as the old one (a gap in the Select Track thumbnail strip, the corner logo at its 4:3 place).
- HD textures: the faint line at the left of the speedometer is gone; edges of cut-out art that ends at one side are no longer blended into the other.
- Fixed: a grey band beside the Select Car picture in 16:9 with "Side bars: Matched edges".
- Fixed: a letter of the "locked car" text on Select Car was drawn far to the right.
- A failed window resize, and the half-size dust pass switching itself off, are now written to the log.
- On-screen overlays of other programs (RivaTuner Statistics Server and similar) stay where they are set; they could jump to another place when F1 opened or closed, and while the controls card was up at the start.
- Races at 6x and above with an HD texture pack no longer drop frames all along the road: the 3D scene is filtered by the graphics card instead of the game's own slower filter. The picture is practically the same; the in-race display and the menus' own art and text are unchanged (3D cars and scenery seen in menus are filtered like the race). `[graphics] hd_filter` in hp2native.ini still decides if you set it (0 the old filter, 1 the graphics card everywhere).
- 16:9, after a finished event: the autosave screen's title is no longer pulled apart (it was treated as the race HUD and its ends moved to the screen edges).
- Installed copy, `nfshp2.exe` opened directly on an empty data folder: the older settings (controls, volumes, graphics) are taken over again, not replaced by first-run defaults.
- A second copy of the game on the same data folder says that the game is already running and closes before it writes anything, so two copies can no longer overwrite each other's saves and settings. Copies on different data folders still run side by side.
- The HD filter's hardware setting now applies to roads, dust and other 3D surfaces too (it only changed flat pictures before). The default setting looks as before.
- Pause in 16:9: the logo no longer lands at its 4:3 place in some pauses, and pieces of the scenery behind the menu are no longer shifted along with it.
- Select Car in 16:9: the selected brand's logo and its neighbours are back, on both sides of the white box as in 4:3.
- Heavy dust with HD textures no longer stutters: the dust texture is now always the game's own (an HD copy added no detail and cost several times as much), and lighter dust clouds are reduced too. Light dust has slightly softer edges.
- More kinds of crash leave their line in the game's log (abort, std::terminate, pure virtual call, invalid parameter, stack overflow), with the thread that failed.
- Sound comes back by itself after the output device is lost or when one is plugged in later, and follows a change of the default device. Tested with a simulated loss only, not by unplugging a device.
- A second controller with a stuck or drifting input no longer takes over from the one in use; it takes a new press or a clear movement. Not tried with real controllers.
- Bringing saves and settings from an older copy: when it fails, this copy's settings stay as they were, and a second time no longer replaces the settings kept from the first.
- Heavy smoke or dust: a picture that has not changed is no longer copied and presented again while the next frame is being drawn. With an overlay that hooks Present (RTSS and the like) those repeats could turn a slow frame into a freeze of 100 to 300 ms.
- Video memory no longer grows to about 2 GB at 8x when the game clears its video memory in small pieces (seen after an arrest camera): those buffers start small and are freed when unused.
- Automatic resolution finds its way back to the chosen scale after a cloud (it asked for a GPU frame time that reads about a whole frame at any scale), waits longer each time a step up has to be taken back, and steps down again sooner when one step is not enough.
- The launcher no longer restores a memory card backup while the game is running.
- Saving a second time over an existing save works: opening the save folder was answered as denied.
- The memory card is written safely: an interrupted write leaves the previous save as it was, and the replaced save is kept in `saves\_previous`. Before the first change of each run the whole card is also copied to `saves\backups` (before saving), the newest 10 of which are kept and can be restored in the launcher. Overwriting no longer grows `saves\_deleted`.
- Logs: the previous run's log is kept, crashes are recorded, the log has no personal paths, and reports remove whole paths. Folders with any letters in their names work.
- A lost graphics device ends the game with the reason and a message.
- HD textures work in a source install (hp2-texup.exe is copied).
- The disc copy checks the free space and keeps what an earlier attempt already copied.
- A disc or game program other than the supported North American one is refused with a message that says why, in the launcher and in the game. The launcher checks the files before it copies them.
- Launcher and game choose and rate the same graphics card, also on a first start without the launcher. The message for a card without Direct3D 11 shows once; the Play page says it afterwards.
- Job and artwork error messages that appeared in English are translated.
- Texts corrected: what is downloaded and sent, which F1 tab holds frame rate, controls card and animations, and the free space needed.
- A controller in any of the four XInput slots works in the game and in the F1 menu, also after unplugging and replugging; the vibration follows it. Not tried with real controllers.
- The controller is ignored while the game window is not in focus, and the sticks are centred while the F1 menu is open.
- 120 FPS: the pacing guard no longer drops to 60 because of the GPU timestamp span alone (it includes idle gaps); it needs presents/s below 97 % of the target or a lost tick, and is evaluated only in steady state (race, 3 s after a movie or turbo).
- Launcher: a Nomos8kSC pair converted locally from the .pth is now recognised as installed in the Upscaler list (the provenance note is named after the model id, which the install check did not look for).

## [0.5.10] — 2026-12-12

### Experimental presentation multiples and Auto-match
- Frame rate gains 180 FPS (3x), 240 FPS (4x), 360 FPS (6x) and Auto-match, all labelled Experimental, next to the existing 120 FPS (old settings files keep their meaning). The SAME game frame is presented 2 to 6 times per tick: the game speed stays 60 and there is no interpolation, so this is not more game FPS.
- Auto-match picks the largest multiple the display can show (up to 4x by default; `present_cap_n` in the `[graphics]` section of hp2native.ini, 1 to 6) and re-decides when the monitor or its refresh rate changes. A multiple the screen or the GPU cannot sustain falls back to 60 with the reason in native.log. `HP2_FPS` accepts 30, 60, 120, 180, 240, 360 or auto.
- When the GPU cannot sustain a multiple it now steps down one level at a time (6x, 4x, 3x, 2x, then 60) instead of dropping straight to 60, and probes the higher level again after 60 calm seconds (the wait doubles per failed probe, up to 600 s) only if the measured cost predicts it fits. Your chosen mode is a ceiling. Every change is written to native.log with its reason.

### Experimental 120 FPS no longer falls back to 60 for the whole session
- The pacing guard demanded the GPU cost of a whole frame to fit half a tick (7.5 ms), so 120 FPS latched back to 60 on healthy menus. It now compares the GPU work per tick with the tick (85 %), counts lost ticks as real misses, and retries 120 after 60 s (doubling up to 10 min) instead of staying at 60 until restart. ADR 0038 addendum. Not judged visually; race phase not tested.

## [0.5.9] — 2026-12-12

### DPI awareness of the game
- The game now declares Per-Monitor-V2 DPI awareness in its manifest (like the launcher). On mixed-DPI setups (for example a 4K TV at 150 % next to 100 % monitors) it is no longer scaled and blurred by Windows, and full screen covers the real monitor. A DPI change moves a normal window to Windows' suggested rectangle and never resizes a full-screen one. ADR 0040 addendum. Not tested on real mixed-DPI hardware.

### Monitor selection
- New **Monitor** setting (launcher Display page, F1 Display tab): Auto (main monitor) or any connected monitor, listed as `Monitor N: name WxH @Hz`. In the game the window moves to the chosen monitor at once (full screen covers it); at start the window opens on it.
- Saved in `hp2native.ini [display]` by the monitor's identity, so re-ordering monitors does not change it. A monitor that is unplugged falls back to the main one (noted in native.log) and the choice is kept for when it returns. Plugging / unplugging while playing re-places the window.
- native.log's `display:` line now names the monitor in use. Not tested on a real multi-monitor setup. ADR 0040.

### Pacing for 144 Hz / VRR displays
- On a display whose refresh is not a multiple of 59.94 Hz (144, 165, 100 Hz ...) and with tearing support, frames are presented with ALLOW_TEARING on the exact tick grid instead of `Present(1)` (uneven cadence). With FreeSync / G-Sync enabled for windowed games this gives a true 59.94 Hz cadence; without it tearing can be visible.
- 120 FPS (experimental) is now allowed on such displays from 125 Hz up (144 and 165 Hz included); below that, or without tearing support, it still falls back to 60 with a reason in native.log. native.log's `display:` line shows `present tearing-present|vsync|immediate`.
- `HP2_PRESENT_MODE=vsync` restores the old vsync behaviour; the V-Sync setting is the other escape. ADR 0038 addendum 2. Not tested on real 144 Hz / VRR hardware.

### Pacing on 240 Hz+ displays
- With V-Sync on and a refresh of 240 Hz or more (tearing-capable swap chain), frames are presented with ALLOW_TEARING and paced by the exact tick grid instead of `Present(1)`, avoiding the periodic slot slip at 360 Hz. Unchanged below 240 Hz. `HP2_PRESENT_MODE=vsync|tearing|auto` forces a mode.
- 120 FPS (experimental) now falls back to 60 when an overlay Present hook is seen (reason "present hook"); `HP2_ALLOW_HOOK_120=1` overrides.
- native.log always records `display: ...` (refresh, vsync, sync interval, tearing, hook, framerate mode, plan, reason) at startup and on changes. ADR 0038 addendum. Untested on real 360 Hz hardware.

### F1 menu: Apply shortcut
- Apply changes works from any tab and row: X on a controller (shown as Square under the PlayStation glyph style; Start still works) and F5 on the keyboard. The footer legend shows it; off while a confirmation is open. ADR 0037 addendum.

### F1 menu: tabs by task
- The in-game F1 menu now has 5 tabs like the launcher: Display, Performance, Audio, Controls, System. Frame rate, V-Sync, resolution, anti-aliasing, anisotropic, HD textures and renderer moved to Performance; "Show controls card" and "Controls card at start" moved to Controls; System keeps Language, Reduce animations and Quit. ADR 0037 addendum.

### Launcher: settings organized by task
- The Settings page is split by task: new page rail Home, Display, Performance, Controls, Audio, HD Textures, Launcher, Saves, Screenshots, Setup, About. Display (picture and 16:9 layout), Performance (preset, quality, frame rate, vsync, antialiasing, anisotropic, renderer, Reset), Audio (volumes), Launcher (language, theme, scale, background, transitions, artwork) and Controls (the pickers and key table, plus "Game controls": mouse in menus, deadzone, vibration, controls card). No collapsed "General" group any more; ini keys unchanged.
- Storage is no longer a page: its folder, usage table, Refresh and deletes are a "Storage" group on Setup (closed by default). Controls and Setup scroll when needed. Home > Settings opens Display. ADR 0037 addendum.

### In-game F1 menu: row descriptions
- A two-line description strip above Apply/Back explains the hovered (mouse) or focused (pad/keyboard) row, in all 6 languages. Data-driven (`native/src/row_help.h`), unit-tested (`test_row_help`: every row id, every language, at most 110 characters). It replaces the two ad-hoc hints (HD 1x, reduce motion); no fade, so it is reduce_motion safe.

### Launcher: .pth import tool probe
- "Import .pth model" now probes python (torch + spandrel) and pnnx before skipping the portable-runtime offer: the Windows Store python stub or a Python without torch/spandrel on PATH no longer silently breaks the conversion; a broken python_path / pnnx_path shows a clear error.

### Launcher: Nomos status fix
- An imported Nomos8kSC whose Real-ESRGAN x4plus runtime is missing now shows "Needs Real-ESRGAN" (not "Not installed") with a matching hint; model import results and a cancelled .pth runtime download stay visible on the Upscaler page. 6 languages.

### Launcher: page transitions
- **Page Transitions (Settings > Launcher):** subtle animation when you change page. Slide (default, 28 px with a short fade, direction follows the page order), Game (inspired by the game's own menus: the page leaves to the right and the new one enters from the right, clipped at the panel edge, with the rows landing one after another), Fade Rise, Wipe (slanted) or Off. Stored in `launcher.ini` (`[launcher] page_transition`). "Reduce animations and effects" turns every transition off; navigating again mid-transition snaps it, so input is never held up. 6 languages. `--screenshot` also writes one mid-transition picture per style.

### Upscalers: sources and .pth import
- **Clear sources:** the upscaler section is split into three labelled cards: Built-in (bundled), Downloadable (ncnn, ready to use: Real-ESRGAN from github.com/xinntao/Real-ESRGAN, Nomos8kSC on OpenModelDB) and Import your own. New **Import .pth model...** button (with a `.pth` badge) next to **Import ncnn model folder...**. Six languages.
- **Portable conversion runtime (enabled, not yet verified on real hardware):** the .pth import can use a pinned portable Python + torch + spandrel + pnnx in `<data>\tmp\pth-runtime`, downloaded only after a dialog that lists every file, host, size (about 195 MB download, about 800 MB on disk estimate) and folder, and only on an explicit Yes. Every file is checked by size and SHA-256; the folder is offered for deletion afterwards (also after a failure or a cancel) and only that exact folder can be removed. The manifest is fully pinned (see `docs/research/pth-portable-runtime.md`); a suitable Python or pnnx you already have (`python_path`, `pnnx_path`, PATH) is used first. No real download or conversion has been run yet.

### First-run setup (OOBE)
- **Guided first run:** Language, Disc (skipped when your disc is already valid), Quick Setup (Recommended, Balanced, Quality, Low-end), Effects, Controls and a Summary where every line takes you back to its step. Skip Setup is on every step and applies the recommended picture profile and the right controls for your device. Existing installs are never asked; "Run Setup Again" is on Home. 120 FPS is never chosen for you (see ADR 0039).
- **Controls step:** pick Classic (PS2), Modern (triggers), Keyboard (default) or Custom (opens the Controls page); each card shows a schematic with accelerate, brake, handbrake, nitro, camera and pause. Press a button or key to light its label. A controller is detected through XInput; with none found the keyboard is preselected. A checkbox sets "Controls card at start". Six languages.
- **Controls step redesign:** Classic / Modern / Keyboard / Custom are now tabs (LB/RB, Q/E, arrows) with a horizontal slide (instant with Reduce animations), over a large generic gamepad or keyboard diagram with leader lines to each action. New "Button labels" option (Xbox / PlayStation: A B X Y or Cross Circle Square Triangle, Options / Create), label-only, saved as `[controls] glyphs` and also used by the in-game controls card and F1 legend; also on the Controls page.

### Launcher animations vs game animations
- **Renamed:** the launcher's "Performance Mode" is now "Reduce animations and effects" (6 languages), and it applies to the launcher only.
- **Split:** the launcher no longer writes `[overlay] reduce_motion` into `hp2native.ini`. The game has its own F1 > System row, "Reduce in-game animations" (default off; it also makes the experimental 120 FPS mode run at 60). Existing `reduce_motion` values are left untouched: players who had the launcher setting on were given `reduce_motion=1` in the game ini by earlier builds and may want to review that row.

### Edition probe and patch guards
- **`hp2-disc-probe`:** read-only CLI that reports names, sizes, hashes and the runtime patch words of an ISO or extracted disc against a hash-only edition registry (`docs/disc-probe.md`). The runtime now verifies each patched word and disables its patches, 16:9 and screen-aware features on an unknown executable.

### Pacing and Experimental 120 FPS
- **Pacing core:** a drift-free vblank grid with an adaptive hybrid wait (sleep, then spin) keeps frame times flat; the swap chain latency follows 1/RefreshHz. Race-start max frame time went from 17.0/17.1 ms to 16.77/16.79/16.77 ms (p99 16.69). Details and honest limits: ADR 0038.
- **Texture upload budget** (`HP2_UPLOAD_BUDGET_MB`) and **PSO prewarm** with a `pso_seen.bin` list of pipelines seen before, so races start with no pipeline-state creation hitches.
- **Auto-resolution:** steps down at once after 2 consecutive render-bound seconds below 50% of the target frame rate (was about 5 s in mid-race GPU-saturation bursts); race-start dips never trigger it.
- **Experimental 120 FPS:** 2 presents per 60 Hz simulation tick; game motion stays at 60 and frames are duplicated (no interpolation). It falls back to 60 automatically when it cannot hold: refresh that is not a multiple of 60, movies, turbo, reduce_motion, an RTSS present hook, etc. Option in F1 and in the launcher, translated into the 6 languages. Not yet verified on a 120 Hz or faster display.
- **Frametime phases CSV** (`HP2_FRAMETIMES`) for diagnosing where a frame spends its time; `HP2_TIMER_RES` and `HP2_FRAME_LATENCY` for experiments.
- **reduce_motion:** the tab underline no longer slides when reduce_motion is on.
- **Audit fixes:** `pso_seen.bin` drops invalid keys and is capped at the load limit; the legacy model migration stops at the first failed copy.

### Upscaler sources
- **Direct .pth import:** `Add model...` accepts the Nomos8kSC `.pth` (allowlisted by SHA-256), converts it with your own Python (torch+spandrel) and pnnx via `tools/convert-pth-to-ncnn.ps1`, and marks the result "Converted locally". The converter script also runs standalone.
- **GitHub link and Import from Downloads:** the upscaler manager links to the model's GitHub page and can import the files from your Downloads folder; legacy model folders are migrated. No hashes are pinned because the GitHub digest was null, so the per-upscaler Download button stays hidden.

### Interface wave
- **No clipped text:** launcher labels are measured and shortened or wrapped at every language and interface scale, with a test that fails if any label would be cut.
- **Upscaler manager (Textures page):** choose what the upscaler applies to (UI, World or Custom targets) and manage each upscaler on its own (install state, import, remove). Each upscaler has its own cache identity, so switching never reuses another one's results. Honest note: the per-upscaler "Download" button stays hidden until a real URL and SHA-256 are pinned; today you import the files yourself.
- **LB/RB tabs:** the F1 in-game menu is now split into tabs and the launcher pages switch the same way, with LB/RB on a pad (Q/E on the keyboard). One shared repeat controller (40 ms start step, 240 ms first delay, 95 ms repeat) is used by both.
- **Startup controls card:** a short card showing the controls appears after the intro movies. It can be switched off (Settings > General, "Controls card at start") or shown again from F1; Esc or F1 dismisses it.

### Branding
- **Legible icon:** the shortcut/launcher icon is no longer the wide logo squeezed into a square: per-size art on a steel-blue badge with a thick amber border, a big bold "2" glyph at 16-32 px (taskbar sizes) and logo + chevrons + "2" from 40 px, sharpened; the fallback icon is bolder too. Disc-art icons are rebuilt on the next start.

### HD generation
- **GPU device-lost protection:** the upscaler can lose the GPU (`vkQueueSubmit failed -4`) and still exit 0 with garbage files; hp2-texup now reads its output, discards the affected results and retries with safer settings (`-j 1:1:1`, half batches, one file at a time), and the launcher reports textures that could not be upscaled.

### Installer
- **Safer updates and optional data deletion:** the setup reuses the existing install (folder, per-user/all-users mode, tasks), always replaces the program files even for a rebuild of the same version (the build stamp is shown in Add/Remove Programs), closes a running launcher or game first and asks before installing an older version over a newer one. The uninstaller keeps your data by default; a new unchecked option "Also delete my user data" (warning plus final confirmation, only `%LOCALAPPDATA%\HotPursuit2PC`; silent uninstalls need `/DELETEUSERDATA=1`) removes saves, screenshots, textures, caches and settings permanently.

### Controls
- **Vibration:** the game's rumble now reaches XInput controllers. The pad area now reports two actuators (scePadInfoAct), so the game sends its actuator align (RPC 8) and direct data (SifSetDma of the libpad command block); the heavy motor drives the left motor and the light on/off motor the right one, stopped in menus, pause, on focus loss and at exit. New Settings row "Vibration" (Off, 25-100 %, `[controls] rumble`, `HP2_RUMBLE`; `HP2_RUMBLE_LOG=1` prints the computed values). Notes: docs/research/rumble.md.

### Launcher
- **Storage page:** shows what the data folder holds (cache, HD textures, base game, saves, screenshots, disc copy, other) with sizes and file counts. "Delete all cache" and "Delete all HD textures (keep base game)" press-twice buttons send the files to the Recycle Bin, run in the background and never touch saves, screenshots, your disc copy or the base game. A drive with no Recycle Bin asks for an explicit extra confirmation before deleting permanently.
- **Screenshots manager:** thumbnail grid with count and size, full-size viewer (arrows, Esc), multi-select, delete to the Recycle Bin, copy image, rename, show in Explorer. Thumbnails never keep a file open, so delete and rename always work.
- **Real-ESRGAN import:** "Import downloaded upscaler..." installs the official .zip (or a .rar Windows can read) for you after checking it (no unsafe names, size limits, hash of every file); status Installed / Not installed, "Open GitHub page", optional recycle of the downloaded file.
- **Fonts and contrast:** Segoe UI Variable for body text, Bahnschrift for titles, 16 px minimum, secondary text at least 4.5:1 in every theme.
- **Installer:** Inno Setup classic wizard (Hot Pursuit 2 PC Setup Wizard) with art, components, data-location page and uninstall data choices (not yet compiled in this build).
- **Translations:** all new text in Spanish, Portuguese, French, German and Italian; shorter labels so "Speed Units", "Video Memory" and "Picture Quality" are no longer cut off.

### Added since the last wave
- **Audio sliders:** Master, Music, Effects and Radio volume (launcher Settings and the in-game F1 menu), changed live without clicks.
- **Stick Deadzone:** adjustable 0-40 % with smooth rescaling past it.
- **Drag and drop:** drop your disc image or folder on the launcher.
- **Copy diagnostics (About):** a ready-to-paste report with your user name, PC name and home folder removed.
- **Disc Artwork (optional, off by default):** the launcher can read the title logo and a background from your own disc, keep them on your PC only, and use them on Home, the window icon and shortcuts. "Restore Default Icon" and "Delete disc artwork" undo it. Nothing from the disc is ever shipped.
- **HD Textures:** unreadable or wrong-size replacements are skipped, listed, and the page offers to regenerate them.
- **Faster test runs and frame-time logging** for diagnosing stutter.

### Fixed
- **Striped 2D menu/UI textures** with HD replacements (the road-grain bias no longer alters the HD texel scale).
- Shorter Spanish, Portuguese, French, German and Italian labels so nothing is cut off at the 16 px minimum.

## [0.5.5] — 2026-12-02 — 16:9 HUD & Select Car polish, road mip grain, launcher UX

### 16:9 HUD & rendering
- **Select Car widescreen:** Edge-to-edge 16:9 letterbox bands, left-anchored vehicle make/model header, clean grid bar U-tiling without repeated edge columns, linear full-screen transition quads, and bounded pending-HD vehicle hold.
- **Radar & light strip:** Grouped left/right radar halves with shared anchor and 4:3 default aspect in 16:9, plus uniform X-mapping (LightStripMapX) for the 10-cell mirror light bar.
- **Road detail & halos:** Decoded GS TEX1.K LOD bias on 3D draws to preserve asphalt grain at distance, softened 3D brake/reverse light halos, and fixed non-power-of-two UV wrapping (HdWrap).

### Launcher & HD textures
- **Textures & settings:** Added 1x (originals without glyph shader) alongside 2x / 4x / 8x as the first selector on the Textures page, moved the Performance Mode toggle to Settings > Launcher, and tightened dropdown layouts.
- **Texture pack override:** Loose replacement files in 	extures\replace\ now take priority over packed entries in hd-pack.hp2tc.

## [0.5.4] — 2026-12-02 — Native Vulkan auto, estimator, interface scale

### HD textures
- "auto" now uses the fastest native Vulkan GPU (about 17x faster than the Direct3D 12 layer). The run itself is the probe: if the
  native device fails or returns black/garbled results, the affected textures are redone on the Safe device (Lanczos as the last
  resort) and the verdict is remembered per machine, GPU and driver in `gpu-verdict.ini` (written atomically).
- The HD Textures page shows an estimated time that follows the scale, Hardware Usage and GPU choice.
- A 2x / 4x / 8x guide under the scale selector.

### Launcher
- Interface Scale with scrolling pages, a slow cinematic background (off in Performance Mode, which is now clearer), refreshed
  buttons and typography, and the new texts translated into every language.

### Fixes (external audit)
- No out-of-range device access when no Safe device exists; verdict file lines are sanitized and de-duplicated; stricter texture
  name parsing and estimate guards; scroll range reset on page or scale change; keyboard focus order of the Guide and Reset buttons.

## [0.5.3] — 2026-12-01 — One upscaler process per run

### HD textures
- Real-ESRGAN now starts once per run over a whole folder of textures (up to 4096 textures / 256 million input pixels, scaled down
  for the lighter presets and limited by RAM) instead of once per batch, so the model and shaders load once and the GPU load is steady
  with thousands of small textures. Big sets are split into a few runs; the next run's inputs are written while the current one works.
- The CPU stage (quality check, colour restore, PNG encoding) starts on each result as soon as its file is complete, while the
  upscaler keeps working on the rest. A file is only read when the upscaler no longer holds it open and it ends with a full PNG.
- Unchanged: results are bit-identical to 0.5.2, `-t 0`, `-j` per preset, the retry of rejected textures on the Safe device (groups
  of 16), the Lanczos fallback, the 120 s stall watchdog, cancel, progress by finished textures; Background pauses between chunks.
- The run summary reports tool runs, processes started, and tool-running time against the pipeline's wall time.

## [0.5.2] — 2026-12-01 — Steadier GPU use with many small textures

### HD textures
- Batches are now sized by a budget of input pixels (up to 16 million) and up to 1024 textures, on top of the video memory estimate, so
  many tiny textures no longer pay the upscaler's fixed per-run cost 64 at a time. The caps scale with the preset's video memory share
  (lower presets keep smaller batches). Textures are grouped by size; results are bit-identical and `-t 0` is unchanged.
- The inputs of the next batch are written while the GPU works on the current one (double buffered); finished input folders are removed.
- The run summary reports the batch count and the average batch size.

## [0.5.1] — 2026-12-01 — Hardware presets that do what they say

### HD textures
- The six Hardware Usage presets now count the logical processors (16 logical: 14 / 12 / 9 / 7 / 4 / 2 threads) and send `--usage`
  and `--threads` explicitly to hp2-texup; an unknown value in `launcher.ini` is reported in `texup.log`, never silently Balanced.
- Real-ESRGAN `-j` per preset (Maximum 4:4:6 ... Background 1:1:1, `-t 0` unchanged), batches of at most 64 textures sorted by size,
  process priority applied to hp2-texup and the upscaler (Background: idle priority, low I/O, short pauses).
- Double buffering: the next batch runs on the GPU while the CPU judges, restores and saves the previous one; same bytes as before.
  The reference Lanczos enlargement is made once per texture. The fastest discrete GPU (most video memory) is chosen by default.
- `texup.log` is no longer empty: written line by line, with one consolidated summary at the end (phases, threads, GPU, `-j`, memory).
- The launcher shows the threads, GPU, `-j` and video memory in use while generating.

### Launcher
- "1 thread" / "1 hilo" / "1 CPU-Thread" ... singular forms in all six languages.

## [0.5.0] — 2026-12-01 — A launcher of your own, faster HD textures

### Launcher

- **Dropdowns and clear labels**: choices open as dropdowns; resolution and profile labels are translated and easier to read.
- **Three themes and Performance Mode**: Game UI Inspired, Simple Game UI and System UI (light or dark); Performance Mode drops translucency and animations for slow PCs (ADR 0031).
- **Updates and installer**: a GitHub updater (install now, later or skip; the download is checked against its SHA-256), an older-versions manager and a Windows installer, per-user or for all users, with your data kept in `%LOCALAPPDATA%` (ADR 0028, 0029).
- **Cache cleaner**: removes only files that can be made again.
- **Six languages**: English, Spanish, Brazilian Portuguese, French, German and Italian.
- **Memory card backups**: back up, export and restore; **speed units**: Auto, KPH or MPH (ADR 0032).
- **PlayStation 2 Native Edition profile**: 4:3, 1x, 30 fps, no HD textures, no filters; your own settings come back when you leave it (ADR 0030).
<!-- KOFI-START: uncomment (remove this line and the KOFI-END line) once the Ko-fi link exists
- **Ko-fi support section** in the READMEs and the launcher's About page.
KOFI-END -->
- **HD Textures page**: the Hardware Usage row and its explanation now sit in their own columns and no longer overlap the Real-ESRGAN Guide button.

### HD textures and tools

- **Faster generation**: a parallel pipeline and batched Real-ESRGAN; output after the tool is bit-identical to before.
- **Hardware Usage**: six presets from Maximum (90%) to Background (15%), Balanced by default (ADR 0033).
- **UI Pack manifest** and validator for third-party interface art (ADR 0027).

## [0.4.2] — 2026-12-01 — HD textures, smoother menus

### Launcher and UI

- **HD Textures page**: the launcher can generate HD textures from your disc, let the game make them in real time, or combine both; Clear removes only regenerable files.
- **Launcher menus**: focused items turn orange instantly, a red echo of the lettering fades out behind them (as in the original menu), activating flashes gold, and mouse hover moves focus.
- **Real-ESRGAN Guide**: the HD Textures page includes a six-language guide with steps, 2x/4x/8x trade-offs, and fallback advice.
- **Now-playing banner**: at 16:9, the banner and its panel stay whole, and long song titles remain in the left corner group.
- **Launcher text fit**: the Real Time description fits its lines in Spanish, Portuguese, and French, and Home status lines no longer end in ellipses.
- **Launcher slideshow**: the slideshow uses sub-pixel drift, parallax, continuous residual zoom, and a lighter compositor that updates only while motion occurs.
- **Launcher layout**: the Extreme note sits under Reset, the Textures section gains a 16 px row inset, and option rows use clearer wording.
- **Disc source**: the launcher can select an .iso file and read it directly without mounting.
- **Prepare Textures**: after the game is prepared, the launcher can build a BC7 texture cache in the background with progress, cancel, and status.
- **Home settings**: Home shows internal resolution and HD texture scale, with a Scale and Memory section for video memory and RAM caches.
- **Performance presets**: launcher presets from Minimum to Ultra recommend settings from your screen, GPU, CPU, and RAM.

### Graphics, widescreen and textures

- **Small textures**: car skins and HUD gauges now match their HD versions reliably when they are smaller than the memory they sit in.
- **Seamless wrapping**: ordinary pictures are no longer treated as tiling textures, reducing incorrect seamless edge handling.
- **Cropped textures**: 1x copies now repeat the picture's edge past the crop.
- **Menu text**: menu screens use the game's plain bilinear text, and HUD soft width scales with internal resolution for 8x/16x displays.
- **Loading screen**: the loading screen extends its side, and upscaled tiling textures get seamless wrapping.
- **Title screen 16:9**: the Press Start picture's flat edges continue to the window edges, and side bars remain seamless at the band edge.
- **EA logo ending**: bars, centering shift, and the movie look are held while the last picture fades.
- **Pause screen 16:9**: edge strips are filtered like their quad and continued from the band edge.
- **Texture pack colors**: transparent texels restore the colour underneath, fixing dark polygons in forest dirt.
- **Race minimap**: the track picture is no longer sampled out of reach (colour-only RGBAQ writes kept Q at 0 after the 0.4.1 Q fix).
- **Title screen specks**: fixed by checking the crop key before the full GS hash.
- **Prepared textures**: noisy images below 30 dB stay RGBA8, and BC7 quality appears in the summary.

### Controls

- **Mouse menus**: hover selects, click accepts, right click goes back, and wheel changes values in game menus.
- **Options and Escape**: Options sub-screens support mouse navigation, and Escape works contextually: Start in races, Back in menus.
- **Mouse navigation**: wheel notches keep the held selection, dimmed highlights keep their row, lists are detected from aligned lines, and Select+Start no longer reaches the game.

### Fixes and performance

- **Overlay compatibility**: Present is called inside the graphics lock when an overlay hooks Present, fixing RTSS flicker or white textures.
- **HD upload safety**: HD texture uploads validate sizes against GPU limits, count only valid bytes, and remember failed hashes.
- **Memory budgets**: HD VRAM and RAM cache budgets are configurable, with automatic mip skipping, LRU eviction, and status reporting.
- **Auto-resolution**: GPU targets are sized by use, video memory is logged, auto-resolution steps down on severe stalls, and steps back up after 20 calm seconds.
- **Low-end performance**: the game thread sleeps in idle loops, spin windows scale with CPU count, RAM caches scale with memory, and process hygiene is improved.
- **Shader cache**: shader bytecode is cached under the executable's cache\shaders folder for faster startup.
- **Software fallback**: if the GPU supports less than Direct3D 11.0, the game shows a clean message and falls back to software rendering.
- **Stutter logging**: thread names and per-thread CPU appear in the stutter log, with worker pools only after the software rasteriser shows a picture.

## [0.4.1] — 2026-11-29 — Seamless edges, soft smoke

### Fixed

- **Dust, tyre smoke and fire** are soft again instead of square or faceted (the GS RGBAQ register's Q value is now
  latched the way the console does it).
- **Seamless 16:9 extensions** on the pause menu and the front end: strips keep their colours to the screen edge, the
  mirrored blueprint grid lines up with the grid lines, and the vignette continues without a dark stripe.
- **EA logo movie**: no grey lines beside the logo.
- **Main menu**: the NFS logo is pinned to its corner, and the now-playing banner no longer covers the Help prompt.

### Known problems

- Some HD texture packs replace a forest road-shoulder texture with a dark image (a pack issue, not the game's).

## [0.4.0] — 2026-11-29 — Designed for widescreen

### Added

- **Full 4:3 to 16:9 adaptation.** The game was drawn for a 4:3 screen; in a 16:9 window it now looks made for it:
  - **Race HUD at the screen edges.** The minimap, tachometer, position, laps and standings sit at the edges of the
    widescreen picture and move with their boxes; centred messages (countdown, +points lines) are kept whole.
    Setting: *HUD at screen edges*.
  - **Front end fills the frame.** The blueprint grid is extended to both screen edges (mirrored), and header bars,
    panels and strips reach the edges. The corner logo, now-playing banner and button prompts are pinned to the real
    corners and slide in from the real edge.
  - **Pause menu, quit confirmation and Starting Grid** are anchored to the 16:9 frame; their centred content is
    unchanged.
  - **Letterbox edge to edge.** The game's own letterbox (pre-race camera, countdown, Starting Grid) can be removed
    (*Remove letterbox (16:9)*) or extended to both screen edges (*Letterbox to screen edges*).
  - **Movies.** The EA logo has matching white side bars and is centred from its first frame; the intro movie is fitted
    to the window and centred from the first frame to the last; the movie player's junk strip is never shown.
  - **Side bars that blend.** Menus, loading screens and movies continue the picture's edges (matched, or one solid
    colour where the picture is flat) and keep them across a full-screen movie, with no black sides at the end of the
    EA logo. Settings › *Side bars*: Black or Matched edges (default Matched).
  - **Screen detection from game memory**, so the pause menu and screen changes are recognised reliably.
- **Anisotropic filtering** for texture-pack textures (Off to 16x, default 16x), in the F1 menu and the launcher. Roads
  stay sharp into the distance.
- **Mouse in the F1 menu**: hover to select, click to change, wheel, right-click to go back. The pointer hides itself
  while you play with the keyboard or pad.
- **Launcher settings page** redesigned in two readable columns, and a **screenshot slideshow** background with
  parallax, using about 13% of one CPU core (it was about 70%).

### Performance

- **Smoother at 8x.** In the second playtest the countdown ran at 44 fps and races stalled for 100-200 ms; the countdown and races now run at or near 60 fps, with fewer and shorter stalls.
- **Texture content cache**: textures the game uploads again share one decoded copy, so the GPU texture and its HD
  replacement are kept. A texture's identity covers only the blocks it reads.
- **Block uploads**: image transfers are assembled and compared a GS block at a time.
- **Palette reuse**: loading a palette that has not changed is answered from a snapshot.
- **Present outside the graphics lock** and a **waitable swap chain**: the presenter waits for a free slot first, so
  the renderer is no longer held up behind the display.
- **Anisotropic taps scale with internal resolution** (at 8x fewer taps are enough), reducing the GPU back-pressure
  behind the long stalls.
- Fewer per-primitive lookups, reused DMA/VIF buffers, and a cheaper vblank check.

### Changed

- **Smoke and dust edges** are more accurate: the faint haze around each puff is off by default and fades out in a
  ramp instead of a step.
- **Sharper race HUD text** at high internal resolutions: magnified glyphs keep their outlines, and text animating out no
  longer splits.
- **F1 menu**: a moving glint across the lettering.

### Fixed

- **Pause menu text** in the corners no longer flickers or disappears between pages; it is kept for 30 frames.
- **Race HUD** messages (such as the +points line) keep their place when their width changes (kept for 30 frames).
- **Front-end edges**: the blueprint grid no longer mirrors onto the right edge of preview and HELP screens; slide-ins
  no longer pop at the band edge; no gap on HELP and pause lines.
- **Main menu preview** no longer pops in and out on large pictures.
- **F1 menu**: the glint band no longer freezes, and moving the selection with the wheel no longer counts as a changed
  setting.
- **Texture packs** with the same image but a different palette no longer pick the wrong replacement.
- **Movies**: the shape is chosen when the movie starts, so a later movie no longer gets the wrong bars; the black box
  around a picture is measured with a small tolerance and the picture is centred exactly.
- **Launcher slideshow** no longer drops or repeats pictures when the screenshot list changes.
- **Diagnostics**: a failed swap-chain Present (and a removed or reset GPU device) is logged to `native.log`; the
  development GPU timer switches itself off if its queries cannot be created.

## [0.3.0] — 2026-11-28 — HD textures and 16x

### Added

- **HD texture packs.** The game's textures are dumped as you play, then upscaled on your PC with Real-ESRGAN (not
  included; you install it) or with Lanczos, by `hp2-texup`. The launcher has a new *HD Textures* page with Make and
  Cancel buttons and progress. Flat menu and HUD art stays on Lanczos.
- **Live 16x internal resolution** (Extreme), with automatic fallback to the largest scale that fits or allocates, and a
  video-memory gate in the launcher (greyed out under 6 GB of dedicated video memory, with the reason shown).
- **Controls legend with the detected device's glyphs** (pad buttons or key caps) in the F1 menu and the launcher.
- **Modern controls** layout (A stops driving the car during races; menus keep A as accept).
- **Test mode**: runs on another display, without focus, real input or sound; 8x by default.
- **Six languages** for the new pages and notices (i18n).
- Real-ESRGAN, realesrgan-ncnn-vulkan and ncnn notices (not bundled; downloaded by the user).

- **Side bars match the picture.** Menus, loading screens and the EA logo are 4:3 pictures in a 16:9 screen: the bars
  beside them now continue the picture's edges (white beside the EA logo) instead of staying black. Races are not
  touched. Settings › *Side bars*: Black or Matched edges (default).
- **Texture packs (first steps).** The GPU renderer can draw higher-resolution versions of the game's textures: with
  `HP2_TEX_DUMP=1` it writes every texture it uses to `textures\dump`, and images in `textures\replace` (2×, 4× … the
  size) are drawn in their place, with smooth filtering. `hp2-texup` makes such images from the dump on your PC.
  Nothing is downloaded and no game files are shared: packs are made from your own disc.

### Fixed

- **GPU allocation check.** Render target and depth allocation read the view pointer before the Create call, so every
  allocation looked failed; the calls are now sequenced and the HRESULT is logged.
- **HUD letters and the mirror's edge no longer bleed at high resolutions**: bilinear samples of flat 2D quads are
  clamped to the 1x edge range.
- **HD textures no longer flash in races.** Road and tree textures from a texture pack switched between the HD and the
  original look while racing. A replaced texture is now always drawn HD, from the moment it is loaded.
- **Side bars: the EA logo is centred, and menu bars stay put.** The game draws its front end a few pixels off-centre,
  and with matched bars the EA logo looked shifted to the left. The picture is now moved so the logo sits in the
  middle. In menus the bars line up with the 4:3 picture's edges. They no longer drop out or jump when you move between
  items: their colours blend over a quarter of a second.
- **Smoke and dust no longer show square outlines.** The game's smoke sheets surround each puff with a faint haze
  (3% opacity) that ends in a hard square at the particle's edge. One particle hides it, but dozens of overlapping ones
  stacked it into visible boxes. That haze is now left out, and blending rounds down like the PS2 does.

## [0.2.0] — 2026-11-27 — The native port

The first version you can download and play. The game runs as native Windows code (no emulator), translated on your
PC from your own disc.

### Added

- **Native game** (`HotPursuit2Native.exe`): the game's own code and its vector-unit microprograms are translated to
  x64 with LLVM. `hp2recomp.exe` makes `hp2code.dll` from your `SLUS_203.62`, on your PC. The console's hardware is
  replaced with PC services: kernel and threads, DMA, VIF1 and GIF, disc and files, a memory card kept as files, and
  controllers.
- **Direct3D 11 renderer**: internal resolution from 1x to 8x (averaged down to your screen, so higher is smoother),
  sharp bilinear, bilinear or nearest scaling, sharpening, scanlines and **anti-aliasing (FXAA)**. Borderless full
  screen, and movies fill the screen.
- **16:9 and 60 fps** by default, thanks to the community's patches for this game. Both can be switched off.
- **Sound**: EA Trax music, engines and effects, the police radio and the movies' sound, from a mixer modelled on the
  PS2's sound chip.
- **Launcher**: finds your disc (DVD drive or mounted `.iso`), copies and checks it, prepares the game, and then starts
  it with one click. Settings with a recommendation for your screen, memory card backups and a screenshot gallery
  (F12). Works with mouse, keyboard or controller, in the game's own front-end style.
- **Controls**: a Classic (PS2) and a Modern (triggers) controller layout; every key and button can be remapped, and
  the defaults come back with one click.
- **Six languages** for the launcher and the in-game menu: English, Spanish, Portuguese (Brazil), French, German and
  Italian.
- **In-game settings menu** (F1, or Select+Start), including *Quit game*.

### Fixed

These came up while testing the first native builds:

- **Races hold a steady 60 fps at high internal resolutions.** Every frame the game reads a few depth pixels around
  the sun to dim its glare, and the renderer used to wait for the graphics card to finish the whole frame before
  answering. At 6x a race dropped to about 40 frames per second. Zone Freeze and Zone Zoom skip that test, which is why
  they stayed smooth. The answer now comes from a frame or two earlier, without waiting.
- About 40% less work per frame on the game's thread in races.
- **Music and the police radio pause with the pause menu** and carry on where they stopped. Before, the song kept
  playing under the menu, ran out early and the game skipped to the next one.

### Known problems

- Saving and loading a career have not been tested from start to finish.
- No reverb or volume envelopes in the sound yet; no depth fog, mipmaps, dithering or lines in the graphics yet.
- No rumble or steering wheel support. The game reads throttle and brake as on/off buttons.
- The game's own text is in English (that's how this disc ships); the launcher and the menu follow your language.
- Switching between 16:9 and 4:3 takes effect after a restart.
- Tested on one PC so far. The programs aren't signed, so Windows SmartScreen may ask before the
  first start (*More info* → *Run anyway*).

## [0.1.0] — 2026-11-12 — Milestone 1: the converter

Not published as a download; it's the starting point the native port grew from.

- **Converter** (command line and Windows app): checks your dump against the known files of SLUS-20362, unpacks and
  lists the game's data archives, and builds a game folder (portable or installed), with resumable stages.
- **Disc image tools**: an ISO 9660 builder and reader.
- **Reference launcher** on the Play! emulator core with a virtual disc: the game played from the converter-made
  folder. It's kept as a development reference (to compare against); the native game doesn't use any of it.

[0.2.0]: https://github.com/awtomi/HotPursuit2PC/releases/tag/v0.2.0
[0.1.0]: https://github.com/awtomi/HotPursuit2PC/tree/v0.1.0
