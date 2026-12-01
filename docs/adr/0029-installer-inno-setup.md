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

## Consequences
The updater (ADR 0028) prefers the setup asset. The version is passed with `/DAppVersion`: one source for zip and setup names.
