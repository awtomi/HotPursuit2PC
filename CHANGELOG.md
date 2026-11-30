# Changelog

Everything that changed, newest version first. While the project is young (0.x), a new minor version means "a big step";
there are no promises about compatibility between them yet.

Downloads are on the [Releases page](https://github.com/awtomi/HotPursuit2PC/releases). No game files are ever included:
you need your own disc of the North American PS2 release (SLUS-20362).

## [Unreleased]

### Changed

- **HD textures without playing first.** The *Collect Textures* step is gone. The launcher now reads the textures straight from
  your disc and makes the HD versions (**Generate HD Textures**, automatic after the game is prepared, one progress bar,
  resumable), or the game makes them in real time while you play, or both (**Method** on the HD Textures page).
  **Clear HD Textures** (asked twice) removes only the files the launcher can make again from the disc.
- Textures smaller than the memory they sit in (car skins, HUD gauges) now match their HD versions reliably.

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
