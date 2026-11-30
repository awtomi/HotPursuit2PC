# v0.4.1 release checklist
Version bump (same 17 files as 3b1c1ba): CMakeLists.txt (project VERSION), README.md (2 lines) + README.{de,es,fr,it,pt-BR}.md,
docs/GETTING-STARTED{,.de,.es,.fr,.it,.pt-BR}.md, launcher/src/app.manifest, launcher/src/main.cpp (version string), tools/package-release.ps1 (example line 16).
`rg -n '0\.4\.0' --glob '!CHANGELOG.md'` must list nothing after the bump.
## CHANGELOG skeleton (insert above [0.4.0])
## [0.4.1] — 2026-11-29 — <short title>
### Fixed
- **Pause menu** no longer shows a seam where the panel is extended.
- **EA logo movie** has no grey lines at the band edges.
- **Main menu** grid band, red rules and right side are seamless.
- **Forest road shoulder** no longer shows a dark polygon.
- **Dust, tyre smoke and fire** are soft again, not square.
## Package
`pwsh tools/package-release.ps1 -Version 0.4.1` -> dist zip + SHA-256 printed (package-release.ps1:128-131).
Zip check: `Expand-Archive` to temp; list files; must be only launcher/game/hp2recomp/texture tool exes + docs/notices; FAIL on *.iso, SLUS_*, ROM, *.bin dumps, hp2code.dll, textures.
## Publish (only on owner's order)
git push origin main; git tag v0.4.1; git push origin v0.4.1
gh release create v0.4.1 dist\HotPursuit2PC-v0.4.1-win64.zip --title "v0.4.1" --notes-file <notes.md>  (notes = [0.4.1] section + last line `SHA-256: <hash>`)
## Owner install
1. Move old exes from download folder to D:\Claude Files\_to_delete\2026-11-29-downloaded-build-N (next free N).
2. Unzip, copy launcher/game/hp2recomp into "<dl>".
3. `HotPursuit2Native.exe --check-package --rom "<dl>\disc" --code "<dl>\hp2code.dll"` -> must report OK (regenerate hp2code.dll if fingerprint changed).
