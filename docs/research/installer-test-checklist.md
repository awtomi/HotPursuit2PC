# Installer manual test checklist (upgrade and uninstall)

Build: `pwsh tools/package-release.ps1 -Version <ver> -Installer -IsccPath "<path>\ISCC.exe"`. Use a VM or a spare user if possible.
Data root = `%LOCALAPPDATA%\HotPursuit2PC`. Before each test put a marker file in `saves\mc0` and `textures` and note the folder state.

## Compile
- [ ] ISCC compiles with no error (watch: `CreateCustomForm`, `GetFileAttributesW` import, `%n` in custom messages, `FmtMessage`).

## Upgrade
- [ ] Fresh install (per-user). Start the launcher once, run the disc preparation so `hp2code.dll` exists.
- [ ] Rebuild with the SAME version, run the new setup: no directory page, same folder, shortcuts not duplicated, Add/Remove Programs shows the new "(build ...)" stamp, files in `{app}` have the new timestamps/sizes (binaries replaced).
- [ ] Same test with the launcher running: setup asks to close it (AppMutex / Restart Manager); after closing, files are replaced.
- [ ] Same test with the game running: setup offers to close it; nothing fails silently.
- [ ] Launcher after the upgrade: `hp2code.dll` is kept when the runtime is unchanged, re-prepared when the fingerprint no longer matches; saves, settings, textures untouched (markers intact).
- [ ] Tasks and components chosen before (no desktop icon, no texup) are remembered by the upgrade.
- [ ] Upgrade over an OLDER version (e.g. 0.5.4 setup, then 0.5.5): same checks.
- [ ] Setup of an OLDER version over a newer install: the downgrade question appears (default No); /SILENT proceeds without asking.
- [ ] Install "for all users" (admin), then run the setup again: it reuses the all-users mode and folder, no second entry in Add/Remove Programs (HKCU and HKLM).
- [ ] Unzip the portable zip, put saves in `saves\mc0`, pick that folder as destination: after the first launch the saves are copied to the data root (originals kept).

## Uninstall
- [ ] Uninstall, box left unchecked: all program files gone, "kept" message shown, data folder and markers intact.
- [ ] Uninstall, tick the box: warning dialog (error icon, default No) appears at once. Answer No: the box is unchecked again.
- [ ] Tick again, answer Yes, press Uninstall: last confirmation (default No). Answer No: back on the form (or cancel), nothing deleted.
- [ ] Tick, Yes, Uninstall, Yes: data folder deleted, result message shown, `Software\...\Uninstall` entry gone.
- [ ] Cancel on the form: nothing is uninstalled.
- [ ] Data folder missing: box disabled with the "does not exist" note.
- [ ] Data folder replaced by a junction (`mklink /J`) to a scratch folder: box disabled, "cannot be deleted automatically", target untouched.
- [ ] `unins000.exe /SILENT` and `/VERYSILENT`: program removed, data folder still present.
- [ ] `unins000.exe /VERYSILENT /DELETEUSERDATA=1`: data folder deleted; the uninstall log (`/LOG`) shows the deletion lines.
- [ ] Each of the six languages: form text fits without clipping (buttons visible), strings read naturally.
