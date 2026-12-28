# ADR 0037 - Tabbed LB/RB navigation, upscaler manager, startup controls card

Status: accepted (2026-12-11). Pkg2, Pkg3 and Pkg4 implemented and audited (commits 1febc3c, 6c02c89, bed5c2e, 8d712eb); see the implementation notes. Builds on ADR 0013 (F1 overlay), 0016 (launcher), 0017 (controls, i18n),
0024 (prepared texture cache), 0026 (HD methods), 0027 (glyph list), 0031 (themes, Performance Mode), 0036 (upscale method).
Packages: **Pkg2 = B (upscaler manager)**, **Pkg3 = A (tabbed navigation)**, **Pkg4 = C (startup controls card)**.

## Context (what the code has today)
- F1 overlay (`native/src/overlay.cpp`): one long list `kItems[]` (17 rows, indexed and saved by the launcher too, so its order is ABI
  for the launcher) + the HD row at `kHdSlot` + action rows Audio/Apply/Back/Quit; `Mode {List, ConfirmApply, ConfirmQuit, Audio}`.
  Drawn by GDI+ into a premultiplied BGRA buffer of the client size (`ui::Render`, gs.cpp:1045), uploaded once per change and blended
  by `present::Draw` (d3d11_present.cpp:1404) with the glint constant buffer `g_glintCb` (12 floats, b2).
- Overlay input: gs.cpp `PollMenuDevices` (gs.cpp:633) with `menurep::Timer` (170/55 ms, `native/src/menu_repeat.h`); XInput mask
  `0x303F` (no LB 0x0100 / RB 0x0200); keyboard arrows via `GetAsyncKeyState`; F1 = `ToggleMenu` (gs.cpp:749).
- Launcher (`launcher/src/main.cpp`): `enum class Page {Home, Settings, Controls, Saves, Screenshots, Textures, Setup, Storage, About}`;
  LB/RB and PgUp/PgDn/Tab already cycle pages with wrap (main.cpp:5293, 5444, 5853) except in the wizard; its own pad repeat
  (0.38 s / 0.11 s, main.cpp:5432). `Ctrl+E` is taken on the Screenshots page (main.cpp:4948).
- Glyphs (`native/src/input_glyphs.h`): `Kind::LB/RB/Key`, `Role::Pages` = LB/RB or PgUp/PgDn. Launcher includes `native/src`.
- Upscaling (ADR 0036): launcher.ini `[textures] hd_upscaler = standard|balanced|nomos|lanczos` (`launcher/src/hd_upscaler.h`,
  `Config::hdUpscaler`), cache identity `hdup::CacheKey` in `replace\disc\generated.ini`; hp2-texup `--method`, `--models-dir`
  (`native/src/upscale_method.h`); classifier `texup::PickModelFromStats` (`upscale_class.cpp`) with rules
  `cpu-art, soft-alpha, sky, vegetation, mask, asphalt, paint, ui, tiler, default`.
- Install locations today: Real-ESRGAN in `<launcher folder>\tools\realesrgan` (user import, `esrgan_import.cpp`, `kOfficialSha256`
  is EMPTY), Nomos pair in `<data root>\upscale-models` (allowlist `hp2models::kKnownModels`, per-file size + SHA-256 pinned).
  **No download URL is pinned anywhere.** `updater.cpp` already has https-only `Download` + `VerifySha256`.
- tex_cache (`tex_cache.h`): entries keyed by texture hash + PNG `Stamp`; header `fingerprint`; `Header::reserved[2]` and
  `IndexEntry::reserved` are free. In-game real-time upscaling (`texture_pack.cpp AutoMake`) uses only built-in CPU filters.
- The game never learns the launcher's Performance Mode (only `hp2style::look.performance` in the launcher process).

## Decisions

### A (Pkg3). One repeat/debounce state machine, one tab model
1. **Location:** `native/src/nav_repeat.h`, header-only, `namespace navrep`, no Windows headers. Rationale: `native/src` is already the
   shared header root of both exes (launcher targets add it to their include path; `menu_repeat.h`, `label_fit.h`, `input_glyphs.h`
   precedent), so no new `common/` include root and no CMake churn. `menu_repeat.h` keeps `Dirty`, `Swallow`, `SmoothFactor`; its
   `Timer` is replaced by `navrep::Repeater` in gs.cpp (then `Timer` and its tests are removed in the same commit).
2. **API (exact):**
   ```cpp
   namespace navrep {
   struct Timing { double debounceMs, delayMs, rateMs, tapMs; bool repeat; };
   inline constexpr Timing kDir{40.0, 240.0, 95.0, 220.0, true};   // arrows, D-pad, stick
   inline constexpr Timing kTab{40.0, 240.0, 95.0, 220.0, false};  // LB/RB, Q/E: one step per press
   static_assert(kDir.delayMs >= kDir.tapMs);                       // a tap < tapMs can never reach the first repeat
   struct Repeater {
     Timing t = kDir;
     enum class Phase : std::uint8_t { Idle, Held, Releasing } phase = Phase::Idle;
     double next = 0, upAt = 0;
     // nowMs: any steady clock in ms; pressed: the raw device state this pass. Returns the steps to apply (0 or 1).
     int Step(double nowMs, bool pressed);
     void Reset() { phase = Phase::Idle; }   // menu opened/closed, focus lost, modal opened
   };
   struct TabBar { int count = 1, index = 0; bool wrap = true;
     int Move(int delta);                     // returns the new index; wrap or clamp at the ends; count <= 1: no change
   };
   }
   ```
3. **Semantics of `Step`:** Idle + pressed = rising edge -> 1 step, `next = now + delayMs`, Held. Held + pressed: when `repeat` and
   `now >= next` -> 1 step, `next += rateMs` (if still `<= now`, `next = now + rateMs`: a stall gives one step, never a burst).
   Held + released -> Releasing, `upAt = now`, 0 steps. Releasing + pressed within `debounceMs` of `upAt` -> back to Held with the
   OLD timeline (contact bounce / stick jitter is not a new press). Releasing for `>= debounceMs` -> Idle. Consequences (tested):
   a tap shorter than 220 ms yields exactly 1 step; a hold of 240 ms + k x 95 ms yields 2 + k steps; `kTab` yields 1 per press.
   Devices with their own press events (WM_KEYDOWN) do not call a separate `Press`: gs.cpp polls `GetAsyncKeyState` for all keys and
   ignores WM_KEYDOWN for menu navigation while the menu is open (today's "fireOnEdge=false" path disappears).
4. **Both shoulders held:** each edge still steps once; no repeat for tabs anyway. LB+RB together is not a chord.
5. **Wrap / clamp:** F1 overlay tabs `Display, Audio, Controls, System` wrap (`TabBar{4, 0, true}`). Launcher pages wrap over the rail's
   pages (today's behaviour, Setup included only when it is in the rail). Tab input is **ignored, not queued** while a modal is up:
   overlay `Mode::ConfirmApply/ConfirmQuit`; launcher wizard, prompt, open dropdown (`g.drop.id >= 0`), screenshot viewer/rename
   (`g.ren.active`), binding capture (`g.capture.action >= 0`). Switching tab resets the direction `Repeater`s and keeps the pending
   values (`g_pend` covers every tab; Apply applies all tabs; the "pending" dot is shown on a tab label that has pending rows).
6. **Keys:** pad LB/RB; keyboard `Q`/`E` (no modifier; Ctrl/Alt/Shift held -> not a tab key, so `Ctrl+E` stays the Screenshots
   shortcut) plus the existing PgUp/PgDn/Tab in the launcher. In the launcher Q/E are not tab keys while a text field or capture
   has focus. The launcher's pad repeat (0.38/0.11 s) moves to `navrep::Repeater{kDir}` so both programs feel identical.
7. **F1 overlay tab contents** (membership table in overlay.cpp; `kItems[]` order and keys are NOT changed):
   Display = renderer, resolution, framerate, fullscreen, vsync, filter, aspect_ratio, side_bars, hud_edges, letterbox_wide,
   anisotropic, HD Textures, sharpen, scanlines, antialiasing. Audio = the 4 sliders of today's Audio panel (live, no Apply; the
   "Audio" row and `Mode::Audio` go away). Controls = controller_layout, mouse_menus, dead zone, rumble (both live like the sliders,
   `deadzone_ini.h`/`rumble_ini.h` already included). System = language, "Show controls card" (action), "Controls card at start"
   (Off/On), Quit to Windows. Footer on every tab: Apply changes, Back to game (Up/Down moves body -> footer -> body).
8. **Badges:** new `glyphs::Role::Tabs` -> pad `{LB}{RB}`, keyboard `{Key "Q"}{Key "E"}`; drawn with `hp2style::DrawGlyph` at the two
   ends of the tab strip, device from `glyphs::Current()`. Overlay strip: angled steel tabs (Game look always, ADR 0013), selected
   tab orange + underline; the underline slides with `menurep::SmoothFactor(18, dt)` unless reduce-motion. Launcher: badges at the top
   and bottom of the rail; Simple/System looks use flat tabs (`look.flat`), Performance Mode jumps (no slide, no glint).
9. **Reduce motion in the game:** the launcher mirrors its Performance Mode into hp2native.ini `[overlay] reduce_motion=0|1` when it
   saves `[launcher] performance` (the game never reads launcher.ini). Read by `overlay_ini.h` (shared with Pkg4).

### B (Pkg2). Upscaler manager
1. **Targets:** `Off` (no AI upscaler: every texture through the built-in CPU filters = today's `lanczos`), `All` (one upscaler for
   UI and World), `UI only` (UI via the AI upscaler, World via built-in), `World only` (reverse), `Custom` (independent UI and World
   upscalers). "Built-in" never needs a download. HD Textures On/Off (F1, `hd_option.h`) is unchanged and independent.
2. **Config (launcher.ini `[textures]`):** `upscale_target = off|all|ui|world|custom` (default `all`), `upscaler_all`, `upscaler_ui`,
   `upscaler_world` = registry id (defaults `realesrgan-x4plus`). The effective pair is `(ui, world)`: all -> (all, all), ui ->
   (ui, builtin), world -> (builtin, world), custom -> (ui, world), off -> (builtin, builtin).
3. **Migration** (`LoadConfig`, only when `upscale_target` is absent; old key read, never deleted): `standard` -> all/realesrgan-x4plus;
   `nomos` -> all/nomos8ksc; `lanczos` -> off; `balanced` -> custom, ui=realesrgan-x4plus, world=`auto` (the ADR 0036 classifier).
   `SaveConfig` keeps writing `hd_upscaler` (nearest equivalent; custom/ui/world -> `balanced` if world=auto else `standard`) for one
   release so an older launcher still runs. `Config::hdUpscaler` becomes derived.
4. **Registry** `launcher/src/upscaler_registry.h` (pure, constexpr table, extends - does not replace - `kKnownModels`):
   `struct Upscaler { const char* id, *display, *version, *specialty /* "ui"|"world"|"general"|"soft" */, *license, *runtime
   /* tool id needed to run it, "" = self */; const char* url /* https, "" = import only */; const char* zipSha256; std::span<const
   hp2models::FileSpec> files; bool builtin; };`
   Entries: `builtin` (Lanczos/Edge, builtin), `realesrgan-x4plus` (tool+model, version "0.2.5.0", general; url/zip hash EMPTY until
   the official release asset is pinned, `kOfficialSha256` stays the zip allowlist), `nomos8ksc` (model only, runtime
   `realesrgan-x4plus`, world, files = the pinned `kKnownModels` pair, url EMPTY), `auto` (virtual: the classifier routes per texture
   between nomos8ksc / realesrgan-x4plus / builtin; requires both installed, else demotes like `hdup::Effective`). **No URL or hash is
   invented**: an entry with an empty url shows "Import..." only; Download appears when url + zipSha256 are both set.
5. **Install dir:** `<data root>\tools\<id>\` (= `%LOCALAPPDATA%\HotPursuit2PC\tools\<id>\` in installed mode, the exe folder when
   portable, `userdata::Root()`), with `install.ini` (`id, version, zip_sha256, installed=<time>`). Legacy locations stay readable
   (`<launcher>\tools\realesrgan`, `cfg.esrganFolder`, `<data>\upscale-models`): found -> state `Legacy` (usable, offered "Move to
   new location" which copies then archives the old folder to `_to_delete`; nothing is deleted).
6. **Install state** (`InstallState Probe(const Paths&, const Upscaler&)`, sizes only, no hashing): `Builtin, NotInstalled, Installed,
   Outdated` (install.ini version != registry), `Damaged` (a pinned file missing / wrong size), `Legacy`, `MissingRuntime`
   (nomos8ksc without realesrgan-x4plus).
7. **Task flow** (`tasks.cpp`, new `Job::UpscalerInstall`, `StartUpscalerInstall(Progress&, const Paths&, std::string_view id,
   const fs::path& localSource /* empty = download */, void* window, unsigned done)`), one job at a time as today:
   `0.00-0.70` download to `<data>\tools\.staging\<id>\pkg.zip.part` (`hp2update::Download`, https only, 10 s connect timeout, one
   automatic retry on a network error, Cancel honoured) -> `0.70-0.75` `VerifySha256(zipSha256)` -> `0.75-0.92` `hp2esrgan::ExtractZip`
   (same `Limits`, `IsSafeEntryName`) into staging -> `0.92-0.97` every `files[]` size + SHA-256 (`hp2models` rule) and
   `ValidateInstall` for tools -> `0.97-1.00` swap: old `tools\<id>` renamed to `tools\_to_delete\<id>-<yyyymmdd-hhmmss>`, staging
   renamed in, `install.ini` written last (its absence = not installed). Errors map to the existing wording families (`Corrupt`,
   `Mismatch`, `WriteFailed`, `Cancelled`, new `NetworkFailed`, `NotDownloadable`); any failure leaves the previous install intact and
   moves the partial download to `_to_delete` (a hash mismatch is never kept as a cache). Import (local zip/folder) is the same flow
   from step 3. A download happens only on the user's explicit button press; nothing about the player is sent.
8. **Categories:** pure `texup::Category CategoryOf(const Choice& c, bool glyphListed)` in `upscale_class.h`:
   `UI` when `glyphListed` or `c.rule` is `cpu-art` or `ui`; else `World` (soft-alpha, sky, vegetation, mask, asphalt, paint, tiler,
   default). The cascade itself is unchanged (24/24 of ADR 0036 still holds). hp2-texup routes: category -> slot upscaler -> model
   (`auto` slot = `ResolveModel(Balanced, ...)`; builtin slot = `Model::Lanczos` / CPU art as today). New args in `upscale_method.h`:
   `--ui-upscaler <id> --world-upscaler <id> --only-category ui|world`; `--method` stays as an alias (standard = both x4plus).
   hp2-texup writes `replace\disc\ui.txt` (UI hashes, glyph-list format, `ParseGlyphList` reused).
9. **texture_pack.cpp at run time** runs no AI. It reads `ui.txt` next to `glyphs.txt` into `g_uiHashes`; `CategoryOf(hash)` =
   glyph or ui list -> UI, else World; used for `StatsText` ("ui N / world M") and by the cache build (key below). `AutoMake`
   (real-time method) is unchanged on purpose (Flat -> Edge, photo -> Lanczos+sharpen): same output as before.
10. **Cache key:** generated.ini gains `upscale_target=<t>`, `upscaler.ui=<id>@<version>[:<sha256 of model .bin>]`,
    `upscaler.world=...`. `hdup::Canon` generalises to `CanonPair(ui, world)`; the all-x4plus pair canonicalises to `""` (an old
    folder = Standard, bit-identical rule of ADR 0036). `Changed()` returns a per-category mask, so a change of only the UI slot
    regenerates only UI textures (`--only-category ui --retry-model-change`). tex_cache: `Header::reserved[0]` = FNV-1a 64 of
    `CanonPair` (0 for ""), `IndexEntry::reserved` = `category (bit 0: 1 UI) | slotUpscalerIndex << 8`. Layout and
    `kVersion`/`kEncoderVersion` stay (no forced rebuild, SSD rule); a header profile != generated.ini profile = "not up to date".
11. **Launcher UI** (Textures page, Upscaler section): "Upscale target" dropdown, then one ("All") or two ("Custom") upscaler
    dropdowns filtered by specialty (non-matching specialties listed below a divider), each with state chip
    (Installed / Not installed / Update / Damaged / Built-in) and Download / Import / Repair button; progress uses the existing job bar.

### C (Pkg4). Startup controls card
1. **When:** once per game start, at the first presented non-movie frame after the boot movies (`shownMovie == 0` and the GS has
   drawn >= 30 frames), if `[overlay] startup_controls=1` (default 1). Never over a full-screen movie, never while F1 is open.
2. **Content** (live bindings via `glyphs::ForAction(glyphs::Current(), cfg, action)`; device switch redraws the card):
   title "Controls"; rows Accelerate, Brake, Steer (left/right pair), Nitro (`kBoost`), Handbrake, Look back, Change view, Pause;
   divider; "Settings menu" = F1 / Back+Start; "Switch tabs" = Q E / LB RB; "Screenshot" = F12; footer "Shown at every start -
   change in System" (one line). 8 + 3 rows, two columns (label left, glyphs right).
3. **Layout:** design space 1280x720 like the overlay, card 420x(46 + rows x 30 + 34) at bottom-right, 24 px margins, inside the 4:3
   safe area when `aspect != 0`. Game look: angled translucent steel panel, steel title strip, orange accent rule, condensed bold
   labels; label width budget 230 design px via `hp2style::FitLabel` (shrink to 78 %, then ellipsis).
4. **Animation:** `native/src/startup_card.h` pure state machine `Card { Phase {Hidden, In, Shown, Out}; float Opacity(now); float
   OffsetY(now); void Show(now, reduceMotion); void Dismiss(now); bool Tick(now); }`: ease-out cubic in 280 ms (opacity 0->1, slide
   24 px up), shown until `7000 ms` after the in-animation ends, ease-in cubic out 220 ms. `reduce_motion=1` (Performance Mode):
   instant in/out. F1 dismisses immediately (out animation, or instant) and opens the menu as usual; Esc/Back/any pad button
   (via the existing pad edge) dismisses without passing that press to the game only while the card is shown (`menurep::Swallow`).
5. **Rendering (D3D11 native resolution):** `startup_card.cpp` renders the card ONCE with GDI+ at its real pixel size
   (`scale = clientH / 720`) into its own premultiplied BGRA buffer (card-sized, not client-sized). `present::Draw` gets an optional
   `const present::Layer* card` (`pixels, w, h, x, y, opacity, offsetY, changed`); d3d11_present.cpp uploads it to `g_card`
   (same `Upload` helper), sets the viewport to the card rect (offset by `offsetY`), binds `g_psOverlay` with the premultiplied blend
   and an extended overlay CB: `g_glintCb` grows from 12 to 16 floats (`opacity, 0, 0, 0`; the shader multiplies its output by
   opacity; the F1 overlay passes 1). Animation costs one draw per frame, no GDI+ per frame. Software renderer path: no card.
6. **Setting:** hp2native.ini `[overlay] startup_controls=0|1` + `reduce_motion` in `native/src/overlay_ini.h` (Load/Save like
   `deadzone_ini.h`, env override `HP2_STARTUP_CARD=0|1`). Launcher Settings: toggle "Controls card at start" in the Controls
   group. F1 System tab: "Controls card at start" Off/On row (pending, applied by Apply like other rows) and "Show controls card"
   action row, which sets `ui::TakeShowCard()` (atomic, like `TakeQuit`): gs.cpp closes the menu and calls `card.Show`.

### i18n (English is the key, `native/src/i18n.cpp` rows; budgets in characters, all 6 languages must fit)
| English key | Budget | es | pt | fr | de | it |
|---|---|---|---|---|---|---|
| Display | 12 | Pantalla | Tela | Affichage | Anzeige | Schermo |
| Audio (exists) | 12 | Audio | Áudio | Audio | Audio | Audio |
| Controls | 12 | Controles | Controles | Commandes | Steuerung | Comandi |
| System | 12 | Sistema | Sistema | Système | System | Sistema |
| Dead zone | 24 | Zona muerta | Zona morta | Zone morte | Totzone | Zona morta |
| Rumble | 24 | Vibración | Vibração | Vibrations | Vibration | Vibrazione |
| Show controls card | 28 | Mostrar controles | Mostrar controles | Afficher les commandes | Steuerung anzeigen | Mostra comandi |
| Controls card at start | 32 | Controles al iniciar | Controles ao iniciar | Commandes au démarrage | Steuerung beim Start | Comandi all'avvio |
| Accelerate / Brake / Steer | 18 | Acelerar / Frenar / Girar | Acelerar / Frear / Virar | Accélérer / Freiner / Diriger | Gas / Bremse / Lenken | Accelera / Frena / Sterza |
| Nitro / Handbrake | 18 | Nitro / Freno de mano | Nitro / Freio de mão | Nitro / Frein à main | Nitro / Handbremse | Nitro / Freno a mano |
| Look back / Change view / Pause | 18 | Mirar atrás / Cambiar vista / Pausa | Olhar para trás / Mudar câmera / Pausa | Regard arrière / Changer de vue / Pause | Zurückblicken / Ansicht / Pause | Guarda dietro / Cambia visuale / Pausa |
| Settings menu / Switch tabs / Screenshot | 18 | Menú de ajustes / Cambiar pestaña / Captura | Menu de opções / Trocar aba / Captura | Menu réglages / Changer d'onglet / Capture | Einstellungen / Tab wechseln / Screenshot | Menu impostazioni / Cambia scheda / Screenshot |
| Shown at every start - change in System | 48 | Se muestra al iniciar; cámbialo en Sistema | Exibido ao iniciar; altere em Sistema | Affiché au démarrage ; modifiable dans Système | Bei jedem Start; änderbar unter System | Mostrato all'avvio; modificabile in Sistema |


Pkg2 keys (translations written by Pkg2 in all 6 languages, within the budget; es given as the reference):
- 22 chars each: Upscale target (Destino de escalado), Off (No), All (UI + World) (Todo (IU + mundo)), UI only (Solo IU), World only
  (Solo mundo), Custom (Personalizado), UI upscaler (Escalador de IU), World upscaler (Escalador del mundo), Built-in filter (Filtro integrado).
- 16 chars each (state chips / buttons): Installed, Not installed, Update available, Damaged, Built-in, Download, Import..., Repair
  (reuse the wording of the existing "Upscaler: Installed / Not installed" rows).
- 56 chars each (job status): Downloading {0}..., Verifying..., Installing..., Download failed: {0}. Try again., This upscaler can only be imported.
Budgets come from the slots: tab label 12 (4 tabs in the 700 px card at the tab font), card label 18 (230 px column), row labels 32
(the overlay's label column). `test_label_fit`-style check: a new test feeds every new key x 6 languages through `FitLabel` with a
fixed average-advance measure and fails when any would be ellipsized.

## Pkg2 implementation notes (2026-12-11, deviations from section B)
- New files: `launcher/src/upscaler_registry.h` (pure), `launcher/src/upscaler_install.h/.cpp` (probe + install flow with an injected `DownloadFn`), tests
  `test_upscaler_registry`, `test_upscaler_install`. `hd_upscaler.h` is kept unchanged (legacy method type, migration and the equality tests of the
  old cache keys); the pair logic lives in the registry instead of delegating from `hdup`.
- No URL and no zip hash is pinned: every registry entry is import-only, `Downloadable()` is false, the slot button shows "Import..." (it opens the existing
  Real-ESRGAN zip import / "Add upscale model..." dialogs, which keep installing to the legacy folders and are probed as `Legacy`). The download flow
  (`StartUpscalerInstall`) is complete and unit-tested against a local fake file source; the UI starts it when an entry gets a pinned url + hash.
- Cache identity: the four ADR 0036 methods keep their old `generated.ini` words and cache keys (a (builtin, builtin) pair is `lanczos`, (nomos, nomos) is
  `nomos;<model>`, (x4plus, auto) is `balanced;<model>`), so existing folders are not regenerated; other pairs are `pair;ui=<token>;world=<token>`.
  generated.ini gains `upscale_target`, `upscaler.ui`, `upscaler.world` and `profile=<fnv hex>` (only when the pair is not Standard).
- The prepared cache header profile (`Header::reserved[0]`) is passed by the launcher as `hp2-texup --prebuild --profile <hex>:<ui idx>:<world idx>`;
  `Check()` compares it with `profile=` of generated.ini (absent = 0 = Standard, so an older cache stays up to date). `ui.txt` is written next to `glyphs.txt`
  by hp2-texup only when `--ui-upscaler`/`--world-upscaler` is given; `texture_pack` reads it (`IsUiHash`) for the "ui N / world M" counters.
- `--only-category` is passed when exactly one slot changed (with `--retry-model-change`); `hp2-texup` reads `hp2-upscale-classes.txt` from the parent of
  `--models-dir` or of its parent (the new `<data>\tools\nomos8ksc` layout).
- Not done in this package: "Move to new location" for Legacy installs, and moving the Real-ESRGAN / Nomos importers to `<data>\tools\<id>`.

## File-by-file change list

### Pkg2 (B, upscaler manager) - launcher + hp2-texup + texture cache; touches NO overlay/gs/present file
- `launcher/src/upscaler_registry.h` (new): `Upscaler` table, `Target`, `ParseTarget/Key`, `EffectivePair`, `Migrate(oldMethod)`,
  `CanonPair`, `ChangedMask`, `InstallState` + pure `ClassifyState(sizes, ini)`.
- `launcher/src/hd_upscaler.h`: `CacheKey/IniLines/Changed/MethodArgs` delegate to the pair; Standard stays `""` / no new args.
- `launcher/src/upscale_models.h/.cpp`: unchanged table; `ModelsDir` keeps the legacy path for reading; add `ToolsDir(root, id)`.
- `launcher/src/tasks.h/.cpp`: `Config` new keys + migration; `Job::UpscalerInstall`; `StartUpscalerInstall`; `ProbeUpscaler`;
  `FindRealesrgan` also looks in `<data>\tools\realesrgan-x4plus`.
- `launcher/src/main.cpp`: Textures page Upscaler section (target dropdown, 1-2 upscaler dropdowns, state chip, buttons);
  `kTexUpscaler` reused for the target, new ids `kTexUpUi, kTexUpWorld, kTexUpAction`.
- `native/src/upscale_class.h/.cpp`: `enum class Category {UI, World}`, `CategoryOf`.
- `native/src/upscale_method.h`: `--ui-upscaler/--world-upscaler/--only-category`, `ResolveModelFor(category, slot, ...)`.
- `native/src/texup_main.cpp`: per-category routing, `ui.txt`, generated.ini pair lines.
- `native/src/texture_pack.h/.cpp`: `g_uiHashes`, `CategoryOf(hash)`, stats; `tex_cache_build.cpp` / `tex_cache.h`: profile hash in
  `Header::reserved[0]`, category/slot in `IndexEntry::reserved` (comment the new meaning).
- `native/src/i18n.cpp`: B rows only (one contiguous block "---- upscaler manager ----").
- Tests: `launcher/tests/test_upscaler_registry.cpp` (new target in launcher/CMakeLists.txt), extend `test_hd_upscaler.cpp`,
  `test_upscale_models.cpp`, `native/tests/test_upscale_class.cpp`, `test_upscale_method.cpp`, `test_tex_cache.cpp`.

### Pkg3 (A, tabs) - owns overlay.cpp structure and the menu input
- `native/src/nav_repeat.h` (new) + `native/tests/test_nav_repeat.cpp` (new `hp2_add_test(test_nav_repeat ...)` in native/CMakeLists.txt,
  header only). One test covers both exes (same header); the launcher only adds `#include "nav_repeat.h"` in main.cpp.
- `native/src/menu_repeat.h`: remove `Timer` (moved), keep the rest; `native/tests/test_menu_repeat.cpp`: drop Timer cases.
- `native/src/overlay.h/.cpp`: `Tab` enum, membership table, `Mode::Audio` removed, tab strip + badges in `Render`, `Navigate` gets
  `Input::PrevTab/NextTab`, `Signature` includes the tab, mouse hit test of the strip, System rows incl. the two card rows, and the
  seam `bool TakeShowCard()` (atomic flag; Pkg3 ships it, Pkg4 consumes it).
- `native/src/overlay_ini.h` (new, shared seam): `[overlay] startup_controls`, `reduce_motion` Load/Save. Pkg3 creates it (the System
  row and reduce_motion need it); Pkg4 only reads it.
- `native/src/gs.cpp`: `PollMenuDevices` uses `navrep::Repeater` for arrows/D-pad and `kTab` for Q/E/LB/RB (mask `0x303F | 0x0300`).
- `native/src/input_glyphs.h/.cpp`: `Role::Tabs`; `native/tests/test_input_glyphs.cpp` extended.
- `launcher/src/main.cpp`: `PollController` repeat -> `navrep`; Q/E in `WM_KEYDOWN` (no modifiers, not in text/capture); rail badges;
  modal guard on PrevPage/NextPage; mirror `reduce_motion` when Performance Mode is saved.
- `native/src/i18n.cpp`: A rows only (block "---- tabs ----").

### Pkg4 (C, startup card) - new files; one hook each in gs.cpp and present
- `native/src/startup_card.h` (new, pure: phases, easing, timing) + `native/tests/test_startup_card.cpp` (new target).
- `native/src/startup_card.cpp` (new, GDI+ render of the card from `glyphs::ForAction`), added to `hp2-native` sources.
- `native/src/present.h`, `native/src/d3d11_present.cpp`: `present::Layer`, `g_card` texture, viewport draw, CB 12 -> 16 floats,
  opacity in `g_psOverlay`.
- `native/src/gs.cpp`: one block in the window loop after the overlay block (show/tick/upload) and one line in `ToggleMenu`
  (`card.Dismiss`); consumes `ui::TakeShowCard()` in `MenuInput`.
- `launcher/src/main.cpp`: "Controls card at start" toggle in Settings > Controls group (writes via `overlay_ini.h`).
- `native/src/i18n.cpp`: C rows only (block "---- controls card ----").
- `native/tests/test_present_hooks.cpp`: unchanged API check still passes (Draw gets a defaulted parameter).

## Shared-code seams (so Pkg3 and Pkg4 do not conflict)
- **Order:** Pkg2 is independent (any time). Pkg3 lands before Pkg4; Pkg4 rebases on it. If run in parallel, Pkg4 codes against the
  contract below and its overlay.cpp diff must be empty.
- **Contract owned by Pkg3:** `overlay_ini.h` (`overlayini::LoadStartupCard/SaveStartupCard/LoadReduceMotion`), `ui::TakeShowCard()`,
  the System tab rows. Pkg4 never edits overlay.cpp/overlay.h or `PollMenuDevices`.
- **gs.cpp:** Pkg3 edits only `PollMenuDevices`/`MenuInput` input mapping (gs.cpp:614-681); Pkg4 adds a separate block after the
  overlay render block (gs.cpp:1042-1051) and a line in `ToggleMenu`. Distinct hunks.
- **present::Draw:** only Pkg4 changes it (defaulted trailing parameter, existing callers untouched).
- **i18n.cpp:** each package appends its own labelled block at the end of the table (no interleaving); key collisions checked by the
  existing duplicate-key test.
- **launcher main.cpp:** Pkg2 = Textures page functions; Pkg3 = input (`PollController`, WM_KEYDOWN switch, rail paint); Pkg4 =
  Settings Controls group row. No shared function.
- `ui::Settings`, `kItems[]` and the `NativeState` ABI are not changed by any package (no hp2code.dll regeneration).

## Test plan
- `test_nav_repeat` (new): tap 50/150/219 ms -> 1 step; hold 239 ms -> 1; 240 -> 2; 240 + 95k -> 2 + k; bounce (release 30 ms, press)
  keeps the timeline and adds no step; release 41 ms then press -> new edge; stall of 2 s -> 1 step; `kTab` hold 3 s -> 1; Reset;
  `TabBar` wrap 3 -> 0 and 0 -> 3, clamp variant, count 1 and 0.
- `test_input_glyphs`: `Role::Tabs` keyboard = Q,E; pad = LB,RB.
- `test_upscaler_registry` (new): targets parse/round trip; every `Migrate` case incl. unknown -> all/x4plus; `EffectivePair` x 5
  targets; `CanonPair(x4plus, x4plus) == ""`; `ChangedMask` only-UI / only-World / both; entries with empty url are not
  downloadable; no entry has a url without a zip hash; nomos files equal `kKnownModels`; install-state classification table
  (missing file, wrong size, older version, legacy path, missing runtime).
- `test_upscale_class`: `CategoryOf` for every rule name + glyph flag; the 24/24 rows unchanged.
- `test_upscale_method`: new args parse/err, `--method` alias, per-category model resolution with nomos missing (demotes to Std).
- `test_tex_cache`: header profile round trip; reserved==0 legacy cache reads as Standard profile; entry category bits.
- Task flow (`test_upscaler_install`, new, no network): `StartUpscalerInstall` with a local zip fixture built in the test (as
  `test_esrgan_import` does) - ok swap, hash mismatch keeps the old install and moves the partial to `_to_delete`, cancel mid
  extract, unsafe entry name, `install.ini` written last; download step behind an injected `DownloadFn` (fake: success, network
  error then success = retry once, two errors = `NetworkFailed`).
- `test_startup_card` (new): in/out durations, ease monotonic and 0/1 at ends, auto-dismiss at 280 + 7000 ms, Dismiss during In,
  reduce-motion instant, Show twice restarts.
- i18n fit test: every new key x 6 languages within budget.
- Manual (owner, release build, 0 LM Studio models loaded): F1 tabs with pad + keyboard, Q/E in launcher, card at start in Game look
  and with Performance Mode on, 4K and 1080p crispness. `pwsh tools/build.ps1 -Preset dev` must stay green (all tests).

## Risks
- **No pinned download URL / zip hash** for Real-ESRGAN or Nomos: Download stays hidden until a release asset is pinned by hand;
  the feature ships as "Import" + manager. Hashes must never be guessed.
- Moving Real-ESRGAN to `<data>\tools\` with users who have the legacy folder: both are read; precedence = new > cfg folder > legacy.
- Category misroutes: the classifier was fitted on 24 samples; a font misread as World gets the World upscaler. Glyph list wins
  (ADR 0027) and the override table (`upscale_overrides.h`) can force it.
- Partial regeneration by category depends on `.quality` records knowing their category; older records lack it -> treated as
  changed once (one full regeneration, stated in the UI before Generate).
- Replacing `menurep::Timer` (170/55 ms) with 240/95 ms makes the F1 menu repeat slower; intended (one feel for both programs),
  but list scrolling over 15 Display rows takes longer - Home/End-like jumps are not added in this ADR.
- Q/E in the launcher could clash with future text fields; guarded by the focus rule. In game, Q/E only act while F1 is open.
- The card layer adds a second overlay texture and viewport draw; the CB growth must stay 16-byte aligned (64 bytes).
- GDI+ card render on a device change (keyboard <-> pad) while animating: re-render keeps the phase (state machine is separate).
- `IndexEntry::reserved` reuse: any external tool reading the cache must ignore it (only ours exist).

## Pkg3 implementation notes (2026-12-11, deviations from section A)
- Done: `nav_repeat.h` (+ `test_nav_repeat`), `menurep::Timer` removed, F1 tabs Display/Audio/Controls/System with LB/RB + Q/E (poll-based, WM_KEYDOWN ignored
  for arrows and Q/E), `Role::Tabs`, `overlay_ini.h`, `ui::TakeShowCard()`, launcher `In::PrevTab/NextTab` (LB/RB via `navrep::kTab`, Q/E without modifiers,
  ignored under wizard/prompt/viewer/rename/dropdown/binding capture), rail badges, pad repeat on `navrep::kDir`, Performance Mode mirrored to `[overlay] reduce_motion` in `SaveConfig`.
- Not done: the sliding tab underline (the overlay picture is redrawn only when `Signature` changes; the selected tab jumps), so `reduce_motion` has no reader in
  the overlay yet (Pkg4's card reads it). Rumble now takes effect live (`rumble::Live()`), like the dead zone. "Show controls card" is accepted only with no pending changes;
  it sets the flag and closes the menu (Pkg4 consumes `TakeShowCard`). A held direction key re-triggers one step when a tab switch resets the repeaters.

## Pkg4 implementation notes (2026-12-11, deviations from section C)
- New: `native/src/startup_card.h` (pure `Card`, `Trigger`, `Place`), `startup_card_draw.h` + `startup_card.cpp` (GDI+ render at real size), `native/tests/test_startup_card.cpp`.
  `present::Layer` (defaulted trailing `Draw` parameter), `g_card` texture, constant buffer 12 -> 16 floats (`gFade.x` = faded share, so an unwritten buffer means opaque).
  gs.cpp: one block after the overlay render (show / tick / upload / consume `ui::TakeShowCard()`), `ToggleMenu` dismisses, Esc dismisses (and is not passed to the game) while the card is up.
- The card sits in the 4:3 picture rectangle (`present::PictureRect`) in 4:3 mode, otherwise in the client; scale = min(height / 720, safe width x 0.5 / 420).
- Trigger: >= 30 non-movie game frames after a movie came and went (600 frames when the start has no movie); a movie that starts while the card is up cancels it and the card is due again.
- Not done: dismissing on any pad button (it would close the card while navigating the game's menus; the pad's Back + Start chord opens F1, which dismisses it); the controller press is therefore never swallowed.
- Development hooks: `HP2_CARD_SHOW=1` shows the card at the first picture (over movies too), `=pad` draws the controller legend.
- Launcher: Settings > General row "Controls card at start" (id -17, `[overlay] startup_controls` through `overlay_ini.h`); i18n block "---- controls card ----" and the budget test in `test_label_fit`.

## Addendum (2026-12-11, acceptance)
- Audit fixes in 8d712eb (gs.cpp, test_nav_repeat). Dev build: 88/88 tests, 0 C4xxx; release build 0 C4xxx; launcher `--selftest` ok.
- Per-upscaler Download stays hidden: no URL or SHA-256 is pinned yet. Enabling it needs both pinned in the registry first.
- Open: sliding tab underline (overlay redraws only on Signature change), `reduce_motion` has no overlay reader yet.

## Addendum (2026-12-12, launcher and game reduce-motion split)
- Supersedes A9 (mirroring): the launcher's setting, renamed "Reduce animations and effects" (ini key `[launcher] performance` unchanged), is launcher-only and `SaveConfig` no longer writes `[overlay] reduce_motion`. The game owns that key: F1 > System > "Reduce in-game animations" (default 0; also keeps the experimental 120 FPS mode at 60).
- Earlier builds mirrored launcher performance=on into the game ini as `reduce_motion=1`; existing values are neither migrated nor overridden. Test: `launcher_reduce_animations_is_not_mirrored_into_the_games_reduce_motion`.

## Addendum (2026-12-12, launcher page transitions)
- Page-to-page transitions in the launcher, with the pure logic in `launcher/src/page_transition.h` (unit-tested in `launcher/tests/test_page_transition.cpp`; no drawing, no clock). Styles, `[launcher] page_transition = game|slide|fade|wipe|off`, default `slide`:
  Game (the old page leaves to the right, the new one enters from the right, clipped at the panel edge, no fade; strips of the page lag by ~0 / 35 / 105 / 175 px at 960 px width, top first; 150 ms out + 210 ms in with a quint-out), Slide (28 px, ease-out-cubic with a 160 ms fade, direction follows the navigation order), Fade Rise (140 ms, 10 px rise), Wipe (200 ms slanted wipe), Off.
- Drawing (`main.cpp`): `GoPage` keeps the old page as a transparent bitmap of the panel; while the engine runs, the new page is drawn into a second bitmap each frame (it registers the controls at their final places, so input is never held up) and both are composed clipped to the panel. The page title, the panel frame, the rail, the hints and the background stay fixed. Navigating again snaps the running transition. The UI timer asks for frames only while it runs (one more after the end, for the settled page).
- "Reduce animations and effects" forces Off whatever is chosen; `--selftest`, `--clip-audit` and `--screenshot` run with transitions disabled. `--screenshot` also writes `launcher-transition-<style>.png` (Home to Settings, held at 50 % of the style's time).
- Settings > Launcher > "Page Transitions" (6 languages). Not done: the optional red title echo of the Game style; the first-run (wizard) steps do not animate.

### Addendum: F1 row descriptions
- The F1 card has a description strip (two 14 px wrapped lines, steel/faint colour) between the body and Apply/Back; the card grew by 20 design px. It shows the text of the current row (`g_selected`, which mouse hover already moves, or the pad/keyboard focus), including Apply and Back; hidden under confirmation dialogs. No animation, so reduce_motion needs no special case.
- Table `native/src/row_help.h` (row id -> English sentence, which is also the i18n key); ids come from the setting keys, slider ids, `show_card`, `quit`, `apply`, `back`. `test_row_help` fails on a missing id, a missing translation or a text over 110 characters. The old HD-1x and reduce-motion hints were folded into the descriptions.

## Addendum (2026-12-12, Settings organization by task)
- The launcher's single Settings page (33 rows in the groups Picture / Filters / 16:9 Layout / General / Audio / Launcher) is split by task. New rail order (`enum class Page`, which is also the order of LB / RB, Q / E, PgUp / PgDn and of the page transitions' forward / back): Home, Display, Performance, Controls, Audio, HD Textures, Launcher, Saves, Screenshots, Setup, About (11 pages, rail pitch 41 px). Storage is no longer a page.
- `kRows` keeps its rows and ini keys; each row now names its page (`SettingRow::page`). Display: aspect ratio, screen mode, speed units, scaling filter, sharpness, scanlines, side bars, HUD at the edges, 16:9 letterbox. Performance: preset, picture quality (resolution), frame rate, vsync, antialiasing, anisotropic, renderer (+ Reset to Defaults, or the Native Edition note). Audio: the four volumes. Launcher: language, after the game, background, theme, appearance, interface scale, cinematic background, reduce animations, page transitions, disc artwork. Controls: the layout pickers and the key table, then "Game controls" (mouse in menus, stick deadzone, vibration, controls card at start). Settings pages have no collapsible groups; rows fill two columns in reading order, the explanation plate stays along the bottom.
- Controls and Setup now scroll (like HD Textures); Controls shows the plate under the table. Setup absorbed Storage as a collapsible "Storage" group (closed by default; `hp2groups::kStorage`, ini `group.storage`): data folder, usage per category, Open Data Folder, Refresh and the three deletes; the numbers are measured when the group is shown. The Home "Settings" button opens Display. Old `group.picture` ... `group.launcher` ini keys are ignored (no migration needed: the last page is not persisted). "Refresh Artwork" stays in Setup (a button, not a row).
- Selftest: `CheckSettingsPage` (exactly the page's rows exist, no overlap, no scrolling at Interface Scale <= 100), screenshots `launcher-display|performance|audio|launcher|controls|setup-storage` replace `settings*` / `storage`.

## Addendum (2026-12-12): F1 tabs by task
- The in-game F1 menu mirrors the launcher organization: 5 tabs `Display | Performance | Audio | Controls | System` (`ui::kTabCount` 5, `TabBar{5, 0, true}`, wraps; LB/RB/Q/E unchanged). ini keys unchanged.
- Display: aspect_ratio, fullscreen, filter, sharpen, scanlines, side_bars, hud_edges, letterbox_wide. Performance: framerate, vsync, resolution, antialiasing, anisotropic, hd_textures, renderer.
  Audio: the four volumes. Controls: controller_layout, mouse_menus, deadzone, rumble, "Show controls card", startup_controls. System: language, reduce_motion, Quit to Windows.
- `kMaxBody` 15 -> 8 (card is shorter; `kApplyY` and the description strip derive from `kBodyEnd`). `g_pend` still covers every tab; the amber pending dot is per tab.
- Tab width is 105 px (was 132): the Performance label falls back to the short key "Perf." (translated: Rend., Desemp., Perf., Leist., Prest.) when it would be cut. Not verified on screen (no headless overlay screenshot).
- The launcher's "Controls card at start" help now says "F1, Controls tab" (6 languages).

## Addendum (2026-12-12): F1 Apply shortcut
- `Input::Apply` from any tab/row: XInput X (legend glyph follows [controls] glyphs: "X" / Square; Start still applies) and F5 (free: F1/F11/F12 are the only global keys; the game keys are not read in the menu). Same path as the Apply row (no dialog is involved); no-op without pending changes; ignored while a confirmation is open. Pure bindings in `native/src/apply_shortcut.h` (test_apply_shortcut). Row help for Apply names the shortcut; the legend shrinks its text (16 -> 11 px) instead of clipping. Not verified on screen.
