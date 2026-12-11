# ADR 0029: Windows installer (Inno Setup) and user data location

Status: accepted (v0.5.0)

## Context
The portable zip stays, but players want a normal installer with Start Menu entries and a clean uninstall, without needing
administrator rights and without losing saves on update.

## Decision
`installer/hp2.iss` (Inno Setup 6; input = the folder `tools/package-release.ps1` builds; output `HotPursuit2PC-v<ver>-setup.exe`).
- `PrivilegesRequired=lowest` with `PrivilegesRequiredOverridesAllowed=dialog`: "just for me" (per-user, `%LOCALAPPDATA%\Programs`) is
  the default; "for all users" (administrator, Program Files) is a choice. The AppId is fixed so updates and the uninstaller recognise it.
- Programs are installed read-only; the player's data (saves, settings, screenshots, textures, caches) lives in
  `%LOCALAPPDATA%\HotPursuit2PC` (`installed.flag` marks an installed copy, `userdata.h` resolves the paths). It survives updates and
  uninstalling; the uninstaller says where it was kept. The portable zip keeps its data next to the programs.
- The installer holds no game files: no ROM, ISO, BIOS or SLUS content. The launcher reads the player's own disc afterwards.
- `package-release.ps1` builds the installer only when `ISCC.exe` is found (PATH, per-user or x86 Program Files); otherwise it prints
  that the step was skipped and the zip is still produced.

## Addendum (I1, 2026-12): classic wizard, art, uninstall
- `WizardStyle=classic`, window caption "Hot Pursuit 2 PC Setup Wizard" (no third-party installer branding). Pages: Welcome, License (MIT),
  Information (`installer/legal-note.txt`: the disc is not included, own SLUS-20362 required), Destination, Components (launcher + game +
  recompiler fixed; hp2-texup optional), Tasks (Start menu, desktop), Ready, Install, Finish ("Launch Hot Pursuit 2 PC launcher").
- Wizard images (`installer/art/*.bmp`, 24-bit; side banner 164x314 and 2x, header 55x55 and 2x) come from `tools/make-installer-art.ps1`
  (System.Drawing; launcher palette, abstract shapes and the text "HP2 PC" only, no game assets). The 2x banner (~600 KB) is git-ignored
  and regenerated on demand.
- The uninstaller removes only installed program files (+ `installed.flag`, `hp2code.dll`). The data root (saves, screenshots, settings,
  textures, caches) is never deleted by it; it tells the player where the data stays.
- Languages: English, Spanish, Brazilian Portuguese, French, German, Italian (every wizard text, custom message and the information page `legal-note-<xx>.txt` are translated per language; the MIT license text stays in English).
- `package-release.ps1 -Installer -IsccPath <ISCC.exe>` builds the setup; the path is never searched for and a missing path fails early.
  This supersedes the PATH/Program Files lookup above.

## Consequences
The updater (ADR 0028) prefers the setup asset. The version is passed with `/DAppVersion`: one source for zip and setup names.

## Addendum: Upgrade behaviour (2026-12)
Static audit of `installer/hp2.iss` (not yet exercised by a compiled setup; see docs/research/installer-test-checklist.md).

| Item | Result |
|---|---|
| Stable `AppId` | PASS (`{6F1D3B7E-...}`, never changed) |
| Same dir / tasks / components / group on upgrade | FIXED: explicit `UsePreviousAppDir`, `UsePreviousTasks`, `UsePreviousSetupType`, `UsePreviousGroup`, `DisableDirPage=auto` (dir page skipped when an install exists) |
| Per-user vs all-users: no second install | FIXED: `UsePreviousPrivileges=yes` reuses the existing mode (HKCU or HKLM uninstall key). Only an explicit `/ALLUSERS` or `/CURRENTUSER` can create a parallel install |
| Running launcher/game | FIXED: `CloseApplications=yes` + `CloseApplicationsFilter` (launcher, game, hp2code.dll, hp2recomp, hp2-texup) and `AppMutex=HotPursuit2PC.Launcher` (the launcher's mutex). `RestartApplications=no`: the game is never relaunched by setup. Locked files that cannot be closed make Inno offer a reboot replace, not a silent skip |
| Same-version rebuild overwrites | PASS: all `[Files]` use `ignoreversion` (always replace, any version or timestamp) |
| Displayed version | FIXED: `/DBuildStamp=` (package-release.ps1: time + short commit) gives "0.5.5 (build 20261211-1530-abc1234)" in `AppVersion`/DisplayVersion; `VersionInfoVersion` stays numeric |
| Stale files | PASS: nothing is renamed or removed between builds so no `[InstallDelete]` is needed; add entries there when a packaged file is renamed |
| `hp2code.dll` / `installed.flag` after upgrade | PASS: neither is in the package, so the upgrade keeps them. The launcher validates `hp2code.dll` with `HotPursuit2Native.exe --check-package` (fingerprint of runtime + disc) and re-prepares it when a new runtime no longer matches; `installed.flag` is rewritten every install and holds no state |
| Shortcuts | PASS: Inno rewrites the same `{group}`/`{autodesktop}` entries (no duplicates); `UsePreviousTasks` keeps the player's choice |
| User data untouched | PASS: `%LOCALAPPDATA%\HotPursuit2PC` is in no `[Files]`, `[InstallDelete]` or `[Dirs]` entry |
| Downgrade | FIXED: `InitializeSetup` reads DisplayVersion from the uninstall key (HKCU, then HKLM); an older setup over a newer install asks (default No); silent runs proceed and log it |
| Upgrade over a portable zip folder | PASS: setup writes `installed.flag`; the game's first-run migration (`userdata.cpp` MigrateFirstRun) copies `saves\mc0` and the ini files to the data root, verified, originals kept |
| `AppMutex` | FIXED: added (the launcher creates `HotPursuit2PC.Launcher`; the native game has no mutex, so it is covered by `CloseApplications`) |

## Addendum: Uninstall: optional user-data deletion (2026-12)
The uninstaller still keeps the player's data by default. A custom page at the start of the uninstall offers "Also delete my user data",
unchecked. Checking it opens an error-style warning (saves, screenshots, HD textures, settings and caches are deleted permanently, cannot
be recovered) with default button No; declining unchecks the box. Pressing Uninstall with the box checked asks a last confirmation
(default No; No cancels the whole uninstall). Guards:
- Only `{localappdata}\HotPursuit2PC` is ever deleted, resolved with `ExpandConstant`; the last path component must be exactly
  `HotPursuit2PC`, the path must be at least 20 characters and absolute, not a drive root, not inside or equal to `{app}`, and `{app}`
  must not be inside it.
- A reparse point / junction as that folder is refused (nothing deleted, a message says so).
- `DelTree(path, True, True, True)` only after the guards pass; the result is logged (`Log`) and shown.
- Silent uninstalls (`/SILENT`, `/VERYSILENT`) keep the data unless `/DELETEUSERDATA=1` is on the command line.
- Addendum: `CreateCustomForm` (no-argument form rejected by ISCC, signature varies across 6.x) was replaced by message boxes: a Yes/No/Cancel
  question (default No) then the last confirmation; the checkbox form is gone. `UsePreviousPrivileges` was dropped (not certain to exist; install mode is remembered by default).
- The data root can also be redirected (`HP2_DATA_DIR`, `HP2_LAUNCHER_DIR`, portable install next to the exe). The uninstaller cannot know
  a per-session environment variable, so only the standard root is offered; the form says that another location is untouched.
