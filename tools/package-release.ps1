<#
.SYNOPSIS
  Makes the ready-to-run download: a zip with the launcher, the native game, the recompiler and the texture-pack maker
  (hp2-texup), plus the license, the third-party notices, the changelog and a short read-me. No game files go in it,
  and no Real-ESRGAN program or model (the launcher's optional HD Textures step uses a copy the player installs).
.DESCRIPTION
  0. refuses a version that is not the one in the sources (a release while launcher\nightly.txt exists: check-release-version.ps1);
  1. builds the release preset (unless -NoBuild; the recompiler needs LLVM, see tools/install-native.ps1);
  2. copies HotPursuit2Launcher.exe, nfshp2.exe, hp2recomp.exe and hp2-texup.exe into .cache\dist\HotPursuit2PC-v<version>-win64\;
  3. adds README.txt, LICENSE.txt, CHANGELOG.md, THIRD-PARTY-NOTICES.txt (LLVM and LLD, which hp2recomp.exe contains, and
     the notices of the optional tools that are not included) and THIRD_PARTY_NOTICES.md;
  4. refuses to continue if anything that looks like game data is in the folder, or anything made from the player's disc
     (a "branding" folder, title-logo.png, hero.png, an .ico other than installer/art/hp2.ico: tools/check-release-branding.ps1,
     self-test: pwsh tools/check-release-branding.ps1 -SelfTest);
  5. zips it next to the folder and prints the zip's SHA-256.
  The player unzips it anywhere and starts HotPursuit2Launcher.exe, which asks for their own disc and makes
  hp2code.dll from it on their PC.
  With -Installer -IsccPath <ISCC.exe> it also regenerates the wizard art and compiles installer\hp2.iss into
  .cache\dist\HotPursuit2PC-v<version>-setup.exe (ISCC.exe is never searched for).
.EXAMPLE
  pwsh tools/package-release.ps1 -Version 0.5.0
  pwsh tools/package-release.ps1 -Version 0.5.0 -Installer -IsccPath "<path>\ISCC.exe"
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string]$Version,
  [switch]$NoBuild,
  [switch]$Installer,
  [string]$IsccPath
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if ($Installer -and (-not $IsccPath -or -not (Test-Path -LiteralPath $IsccPath -PathType Leaf))) {
  throw "-Installer needs -IsccPath <full path to ISCC.exe of Inno Setup 6>; it was not given or does not exist: '$IsccPath'. ISCC is never searched for."
}

# a final version is never built while launcher\nightly.txt makes it a nightly (tools/check-release-version.ps1)
. (Join-Path $PSScriptRoot 'check-release-version.ps1')
Test-ReleaseVersion -Version $Version -Repo $repo

if (-not $NoBuild) {
  $build = & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'build.ps1') -Preset dist -NoTest 2>&1  # dist = release without the dev-only HUD (HP2_DEV_HUD=OFF, ADR 0042)
  if ($LASTEXITCODE -ne 0) { $build | Select-String -Pattern 'error|FAILED' | Select-Object -First 15; throw 'The release build failed.' }
}
$bin = Join-Path $repo '.cache\build\dist'
$files = @(
  (Join-Path $bin 'launcher\HotPursuit2Launcher.exe'),
  (Join-Path $bin 'native\nfshp2.exe'),
  (Join-Path $bin 'recomp\hp2recomp.exe'),
  (Join-Path $bin 'native\hp2-texup.exe')
)
foreach ($f in $files) { if (-not (Test-Path -LiteralPath $f)) { throw "Not built: $f" } }
Test-LauncherVersion -Version $Version -Launcher $files[0]  # (with -NoBuild it can be an earlier build)
# the test-only autopilot (ADR 0049) never ships: checked on the very executable that goes into the zip
$exeText = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes((Join-Path $bin 'native\nfshp2.exe')))
if ($exeText.Contains('HP2-AUTOPILOT-TEST-ONLY') -or $exeText.Contains('HP2_AUTOPILOT') -or $exeText.Contains('HP2_REPLAY')) { throw 'The release executable contains the test-only autopilot.' }

# nothing of the PC or person that built them may be inside the programs (tools/check-release-private.ps1)
. (Join-Path $PSScriptRoot 'check-release-private.ps1')
$needles = @(Get-LocalNeedles -Repo $repo)
Test-PrivateFiles -Items $files -Needles $needles

$name = "HotPursuit2PC-v$Version-win64"
$dist = Join-Path $repo '.cache\dist'
$out = Join-Path $dist $name
$zip = Join-Path $dist "$name.zip"
if ((Test-Path -LiteralPath $out) -or (Test-Path -LiteralPath $zip)) {
  # an earlier package of the same version is moved aside, never deleted
  $aside = Join-Path $dist ("_previous\" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
  New-Item -ItemType Directory -Force -Path $aside | Out-Null
  foreach ($old in $out, $zip) { if (Test-Path -LiteralPath $old) { Move-Item -LiteralPath $old -Destination $aside } }
}
New-Item -ItemType Directory -Force -Path $out | Out-Null
foreach ($f in $files) { Copy-Item -LiteralPath $f -Destination $out }
# the launcher's .pth import looks for <launcher dir>\tools\convert-pth-to-ncnn.ps1 (launcher/src/tasks.cpp)
$toolsOut = Join-Path $out 'tools'
New-Item -ItemType Directory -Force -Path $toolsOut | Out-Null
foreach ($t in 'convert-pth-to-ncnn.ps1', 'convert_pth_to_ncnn.py') {
  Copy-Item -LiteralPath (Join-Path $PSScriptRoot $t) -Destination $toolsOut
}
foreach ($t in 'convert-pth-to-ncnn.ps1', 'convert_pth_to_ncnn.py') {
  if (-not (Test-Path -LiteralPath (Join-Path $toolsOut $t) -PathType Leaf)) { throw "Release guard: tools\$t is missing from the staging folder (the launcher's .pth import needs it)." }
}
Copy-Item -LiteralPath (Join-Path $repo 'LICENSE') -Destination (Join-Path $out 'LICENSE.txt')
Copy-Item -LiteralPath (Join-Path $repo 'CHANGELOG.md') -Destination $out
Copy-Item -LiteralPath (Join-Path $repo 'THIRD_PARTY_NOTICES.md') -Destination $out

# third-party notices: hp2recomp.exe links LLVM and LLD (Apache License 2.0 with LLVM Exceptions)
$llvmSrc = Get-ChildItem (Join-Path $repo '.cache\third_party') -Directory -Filter 'llvm-*' |
           Where-Object { Test-Path (Join-Path $_.FullName 'llvm\LICENSE.TXT') } | Select-Object -First 1
if (-not $llvmSrc) { throw 'The LLVM source (for its license text) was not found under .cache\third_party.' }
# LLVM's support library has parts under their own terms, which LLVM's LICENSE.TXT does not repeat
$support = Join-Path $llvmSrc.FullName 'llvm\lib\Support'
$firstComment = { param($file) [regex]::Match((Get-Content -Raw -LiteralPath $file), '(?s)/\*[- ]*\r?\n.*?Copyright.*?\*/').Value }
$parts = [ordered]@{
  'Regular expression library (llvm/lib/Support/COPYRIGHT.regex)' = Get-Content -Raw -LiteralPath (Join-Path $support 'COPYRIGHT.regex')
  'xxHash (llvm/lib/Support/xxhash.cpp)'                          = & $firstComment (Join-Path $support 'xxhash.cpp')
  'ConvertUTF (llvm/include/llvm/Support/ConvertUTF.h)'           = & $firstComment (Join-Path $llvmSrc.FullName 'llvm\include\llvm\Support\ConvertUTF.h')
  'BLAKE3 (llvm/lib/Support/BLAKE3/LICENSE)'                      = Get-Content -Raw -LiteralPath (Join-Path $support 'BLAKE3\LICENSE')
  'strlcpy, used by the regular expression library (llvm/lib/Support/regstrlcpy.c)' = & $firstComment (Join-Path $support 'regstrlcpy.c')
  'MSVCSetupApi.h, used by LLD (llvm/include/llvm/WindowsDriver/MSVCSetupApi.h)'     = [regex]::Match((Get-Content -Raw -LiteralPath (Join-Path $llvmSrc.FullName 'llvm\include\llvm\WindowsDriver\MSVCSetupApi.h')), '\A(?:[ \t]*//[^\n]*\n)+').Value
}
$llvmParts = ''
foreach ($k in $parts.Keys) {
  if (-not $parts[$k]) { throw "Release guard: no license text for $k." }
  $bar = '=' * 80
  $llvmParts += "`r`n$bar`r`n$k`r`n$bar`r`n`r`n" + $parts[$k]
}
$notices = @"
HotPursuit2PC $Version - third-party notices

hp2recomp.exe contains LLVM and LLD ($($llvmSrc.Name), https://llvm.org), used as the recompiler's code generator and
linker. They are distributed under the Apache License v2.0 with LLVM Exceptions; the full texts follow.
nfshp2.exe contains an anti-aliasing filter adapted from NVIDIA FXAA 3.11 by Timothy Lottes (BSD 3-Clause); its notice
and the other third-party items of this release are listed further down (THIRD_PARTY_NOTICES.md).

Need for Speed and Hot Pursuit are trademarks of Electronic Arts Inc. This project is not affiliated with or endorsed
by Electronic Arts or Sony Interactive Entertainment, and it contains none of their files.

================================================================================
LLVM (llvm/LICENSE.TXT)
================================================================================

"@ + (Get-Content -Raw -LiteralPath (Join-Path $llvmSrc.FullName 'llvm\LICENSE.TXT')) + @"

================================================================================
LLD (lld/LICENSE.TXT)
================================================================================

"@ + (Get-Content -Raw -LiteralPath (Join-Path $llvmSrc.FullName 'lld\LICENSE.TXT')) + $llvmParts
# THIRD_PARTY_NOTICES.md (the whole list, with the notices of the optional tools that are not included) travels with it
$optional = @"

================================================================================
All third-party items (THIRD_PARTY_NOTICES.md)
================================================================================

"@ + (Get-Content -Raw -LiteralPath (Join-Path $repo 'THIRD_PARTY_NOTICES.md'))
Set-Content -LiteralPath (Join-Path $out 'THIRD-PARTY-NOTICES.txt') -Value ($notices + $optional) -Encoding utf8

$readme = @"
HotPursuit2PC $Version - Need for Speed: Hot Pursuit 2 (PS2) running natively on Windows
https://github.com/awtomi/HotPursuit2PC

No game files are included. You need your own disc of the North American PlayStation 2 release (SLUS-20362), in a DVD
drive or as an .iso image you made of it (the launcher reads the .iso as it is).

1. Unzip this folder anywhere you like (for example C:\Games\HotPursuit2PC). Keep the programs together.
2. Start HotPursuit2Launcher.exe. Windows may warn that the program is unrecognised (it isn't signed):
   click "More info", then "Run anyway".
3. The launcher finds your disc or takes your .iso, copies and checks it, and prepares the game from it (about a minute).
   You need about 4 GB free, or about 8 GB with HD textures.
4. Press Play. In the game: F1 settings, F12 screenshot, Alt+Enter full screen.

Needs Windows 10 or 11 (64-bit) and a Direct3D 11 graphics card. Settings, saves and screenshots are kept in this
folder, or in %LOCALAPPDATA%\HotPursuit2PC when installed with the setup program. The game keeps your progress only
with autosave on, or after you save by hand (Options > Save/Load). Guides in six languages, known problems and help: see the web page above (docs/GETTING-STARTED.md).

What's in here:
  HotPursuit2Launcher.exe   the launcher (start this one)
  nfshp2.exe     the game's runtime
  hp2recomp.exe             translates the game's program from your disc into hp2code.dll, on your PC
  tools\                    scripts the launcher uses to import a .pth upscaler (convert-pth-to-ncnn.ps1, convert_pth_to_ncnn.py)
  hp2-texup.exe             makes the optional HD texture pack from textures your game collected (launcher: HD Textures)
  CHANGELOG.md              what changed in each version
  LICENSE.txt               MIT license of this project
  THIRD-PARTY-NOTICES.txt   license texts of LLVM and LLD (inside hp2recomp.exe), followed by the list below (with the FXAA notice)
  THIRD_PARTY_NOTICES.md    the list of third-party items: inside the programs, the setup program, optional downloads and tools

HD textures are optional. The launcher's HD Textures page can use Real-ESRGAN for sharper results. It is not included: its
"Improve textures" button can download it after you confirm, or you add your own copy (see the notices). It is never
downloaded without that confirmation, and the built-in filter works without it.
"@
if ($Version -match '-nightly\.\d+$') {
  $readme = "NIGHTLY BUILD $Version - a test build, not a release. It is not tested as a release is.`r`nWhat is new and what is untested: NIGHTLY-NOTES.md`r`n`r`n" + $readme
  Copy-Item -LiteralPath (Join-Path $repo "docs\nightly\v$Version.md") -Destination (Join-Path $out 'NIGHTLY-NOTES.md')
}
Set-Content -LiteralPath (Join-Path $out 'README.txt') -Value $readme -Encoding utf8

# nothing from the game may ship: disc images, the game's program, dumps, the translated code, saves, settings
$bad = Get-ChildItem -LiteralPath $out -Recurse -File | Where-Object {
  $_.Name -match '(?i)\.(iso|bin|img|mdf|nrg|cso|pdb|ini|ps2|dll)$|^SLUS_|^SLES_|^SCUS_|hp2code|mc0'
}
if ($bad) { $bad | ForEach-Object { Write-Host "Not allowed in the package: $($_.FullName)" -ForegroundColor Red }; throw 'Game data or local files in the package.' }
# nothing made from the player's disc may ship either: the launcher's local artwork (a "branding" folder, title-logo.png, hero.png) and
# any icon other than installer/art/hp2.ico (tools/check-release-branding.ps1; throws, so no zip is made)
. (Join-Path $PSScriptRoot 'check-release-branding.ps1')
Test-BrandingTree -Folder $out
if ($Installer) { Test-BrandingTree -Folder (Join-Path $repo 'installer') -Root $repo }

# everything staged (programs, scripts, notes); a refused folder is moved aside so installer\hp2.iss cannot pick it up
try { Test-PrivateFiles -Items $out -Needles $needles }
catch {
  $refused = Join-Path $dist ("_previous\refused-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
  New-Item -ItemType Directory -Force -Path $refused | Out-Null
  Move-Item -LiteralPath $out -Destination $refused
  throw
}

Compress-Archive -Path (Join-Path $out '*') -DestinationPath $zip -CompressionLevel Optimal
# release guard on the finished zip: the .pth converter scripts must be inside
Add-Type -AssemblyName System.IO.Compression.FileSystem
$za = [System.IO.Compression.ZipFile]::OpenRead($zip)
try { $entries = @($za.Entries | ForEach-Object { $_.FullName -replace '\\', '/' }) } finally { $za.Dispose() }
foreach ($t in 'tools/convert-pth-to-ncnn.ps1', 'tools/convert_pth_to_ncnn.py') {
  if ($entries -notcontains $t) { throw "Release guard: $t is missing from $zip." }
}
$hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash.ToLowerInvariant()
Get-ChildItem -LiteralPath $out | Format-Table Name, Length -AutoSize | Out-String | Write-Host
Write-Host ("{0}  ({1} MB)" -f $zip, ((Get-Item -LiteralPath $zip).Length / 1MB).ToString('N1', [cultureinfo]::InvariantCulture))
Write-Host "SHA-256 $hash"
Write-Host "Paste this as the LAST line of the release notes:"
Write-Host ("SHA-256 (``{0}``): ``{1}``" -f (Split-Path -Leaf $zip), $hash)

# Optional: the Inno Setup 6 installer (installer\hp2.iss). Only with -Installer; the path to ISCC.exe is always given
# explicitly (nothing is searched, installed or downloaded here).
if ($Installer) {
  $setupArt = Join-Path $PSScriptRoot "make-installer-art.ps1"
  & pwsh -NoProfile -File $setupArt | Out-Null
  if ($LASTEXITCODE -ne 0) { throw "Could not generate the installer art (tools\make-installer-art.ps1)." }
  # build stamp (time + short commit): a rebuild with the same version is told apart in Add/Remove Programs
  $stamp = Get-Date -Format 'yyyyMMdd-HHmm'
  $commit = (& git -C $repo rev-parse --short HEAD 2>$null)
  if ($LASTEXITCODE -eq 0 -and $commit) { $stamp += "-$commit" }
  & $IsccPath "/DAppVersion=$Version" "/DBuildStamp=$stamp" "/DSourceDir=$out" /Q (Join-Path $repo "installer\hp2.iss")
  if ($LASTEXITCODE -ne 0) { throw "ISCC failed to compile installer\hp2.iss." }
  $setup = Join-Path $dist "HotPursuit2PC-v$Version-setup.exe"
  try { Test-PrivateFiles -Items $setup -Needles $needles }
  catch {
    $refused = Join-Path $dist ("_previous\refused-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
    New-Item -ItemType Directory -Force -Path $refused | Out-Null
    Move-Item -LiteralPath $setup -Destination $refused
    throw
  }
  $setupHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $setup).Hash.ToLowerInvariant()
  Write-Host $setup
  Write-Host ("SHA-256 (``{0}``): ``{1}``" -f (Split-Path -Leaf $setup), $setupHash)
}