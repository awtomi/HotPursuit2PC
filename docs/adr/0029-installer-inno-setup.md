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
