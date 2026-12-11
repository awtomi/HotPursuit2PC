# ADR 0035 - Disc artwork and local branding (opt-in, never shipped)

Status: accepted (2026-12-09). Research: `docs/research/disc-art.md`. (Numbered 0035: 0032 was already taken.)

## Context
The launcher and installer were drawn with generic art. The game's own front end has a title logo and backgrounds on the player's disc.
Those images belong to Electronic Arts: the repository, the zip and the installer must never contain them.

## Decision
- **Run-time extraction on the player's PC.** `assets-pipeline` (`discart.{h,cpp}`, the `hp2assets` reader) finds the title logo and one hero
  background in `NFSHP2\ZDIR.BIN` / `ZZDATA.BIN` of the player's own disc folder (or the folder the launcher extracted from their ISO).
  `launcher/src/branding.cpp` upscales them x4 (alpha-aware Lanczos3, `lanczos.h`) and writes `<data root>\branding\` : `title-logo.png`,
  `hero.png`, `hp2.ico`, `manifest.txt` (each through a temp file and a rename, the manifest last; idempotent by disc records + tool version).
- **Opt-in setting.** Settings > Launcher > "Disc Artwork" (`[launcher] use_disc_art`, default off). Off: the drawn art is used and nothing is read.
  On: extraction runs once per session on a worker thread; the UI uses the files when they exist and falls back to the drawn art otherwise.
- **Data flow.** disc -> `Extract` (read-only) -> `<data root>\branding\*.png` -> Home (logo + dimmed hero), window icon (`WM_SETICON`),
  and, when chosen, the `.lnk` icon. Nothing leaves the PC (the only network call of the launcher stays the version check).
- **Shortcuts.** `shortcuts.cpp` touches only `Hot Pursuit 2 PC.lnk` / `Hot Pursuit 2 (PC).lnk` in the Desktop, Start Menu and the
  installer's group, and only when the link's target is this exe: it changes the icon location and nothing else, never creates or deletes
  a link. "Restore Default Icon" points them back at the exe's own icon. `HP2_SHORTCUT_DIRS` (a `;` list) replaces the folders for tests
  only; it is an environment variable, so it can only be set by whoever already runs the launcher.
- **Fallback art.** `installer/art/hp2.ico` is the only committed icon: hand-made (steel-blue tile + chevron), also the Setup icon.
- **Release guard.** `tools/check-release-branding.ps1` runs inside `package-release.ps1` on the staged folder (zip) and, with `-Installer`,
  on `installer/`: a `branding` folder, `title-logo.png`, `hero.png` or any `.ico` other than `installer/art/hp2.ico` aborts before the zip or
  Setup is made. `.gitignore` covers `branding/`. Self-test: `pwsh tools/check-release-branding.ps1 -SelfTest`.
- **Storage.** The Storage page lists "Branding" as deletable; "Delete disc artwork" sends the folder to the Recycle Bin.

## Never committed
Any pixel decoded from the disc (logo, hero, previews, `.ico` made from them), `ROM/`, ISO images, dumps, screenshots showing the artwork
(docs images are drawn with the fallback art). Research notes carry names, ids and sizes only.

## Consequences
Extraction needs the disc; a different disc/tool version re-extracts. A damaged PNG or missing file silently falls back to the drawn art.

## Addendum 2026-12-11: legible per-size icon
`ComposeIcon` now draws per-size art (tool version 3, so existing `hp2.ico` files are rebuilt): a steel-blue badge with a thick amber ring; 16-32 px show a simplified bold "2" (plus one chevron from 24 px), 40+ px show the logo at about 90 % width over a large chevron pair and "2".
The repo-safe fallback (`installer/art/hp2.ico`, `MakeIcon`) got bigger, bolder chevrons and a thicker amber rim; a taskbar-colour-independent silhouette is the goal, real taskbar look still needs a human check.
