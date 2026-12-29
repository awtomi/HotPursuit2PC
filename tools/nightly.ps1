<#
.SYNOPSIS
  Builds, tests, packages and installs the nightly into its own play folder, keeping saves, settings and textures.
.DESCRIPTION
  The version is project(VERSION) plus the number in launcher\nightly.txt: v<version>-nightly.<N>. Raise N for each new
  nightly and write docs\nightly\v<version>-nightly.<N>.md (the script refuses without it).
  Steps: 1 dev build and all tests (the clip audits run from a short data folder: a long worktree path would be "cut");
  2 package (tools\package-release.ps1); 3 replace the program files of -Dest (every replaced file is moved to
  D:\Claude Files\_to_delete, nothing is deleted); 4 prepare the game again only when nfshp2.exe says its package is stale.
  It refuses while the nightly is open and never writes into another play folder. It does not push, tag or publish.
.EXAMPLE
  pwsh tools/nightly.ps1
#>
[CmdletBinding()]
param(
  [string]$Dest = 'D:\Claude Files\WIP\HotPursuit2PC-play\nightly',
  [string]$Rom = 'D:\Claude Files\WIP\HotPursuit2PC\ROM\Need for Speed - Hot Pursuit 2 (USA)',
  [string]$Archive = 'D:\Claude Files\_to_delete',
  [string]$Scratch = 'D:\Claude Files\WIP\HotPursuit2PC\.cache\scratch',
  [switch]$SkipTests
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$n = (Get-Content -LiteralPath (Join-Path $repo 'launcher\nightly.txt') -TotalCount 1).Trim()
if ($n -notmatch '^\d+$') { throw 'launcher\nightly.txt must hold the nightly number.' }
if ((Get-Content -Raw -LiteralPath (Join-Path $repo 'CMakeLists.txt')) -notmatch '(?m)^\s*VERSION (\d+\.\d+\.\d+)') { throw 'No project version.' }
$version = "$($Matches[1])-nightly.$n"
$notes = Join-Path $repo "docs\nightly\v$version.md"
if (-not (Test-Path -LiteralPath $notes)) { throw "Write the change notes first: $notes" }
$Dest = [IO.Path]::GetFullPath($Dest)
if ((Split-Path -Leaf $Dest) -like 'stable*') { throw "Refused: $Dest is a stable folder." }

function Assert-NightlyClosed {
  $open = Get-Process -Name HotPursuit2Launcher, nfshp2, hp2recomp, hp2-texup -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -and $_.Path.StartsWith($Dest + '\', [StringComparison]::OrdinalIgnoreCase) }
  if ($open) { throw "The nightly is open ($(($open.Name | Sort-Object -Unique) -join ', ')). Close it and run this again." }
}
Assert-NightlyClosed

# ---- 1. build and test ----
if (-not $SkipTests) {
  & (Join-Path $PSScriptRoot 'build.ps1') -Preset dev -NoTest
  & ctest --test-dir (Join-Path $repo '.cache\build\dev') -E '^launcher_clip_audit' -j 8 --output-on-failure
  if ($LASTEXITCODE -ne 0) { throw 'Tests failed.' }
  $exe = Join-Path $repo '.cache\build\dev\launcher\HotPursuit2Launcher.exe'
  $keep = $env:HP2_LAUNCHER_DIR, $env:HP2_DATA_DIR
  $env:HP2_DATA_DIR = ''
  $runs = foreach ($lang in 0..5) {
    $env:HP2_LAUNCHER_DIR = Join-Path $Scratch "nca$lang"
    New-Item -ItemType Directory -Force -Path $env:HP2_LAUNCHER_DIR | Out-Null
    Start-Process -FilePath $exe -ArgumentList '--selftest', '--clip-audit', "$lang" -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $Scratch "nca$lang.log")
  }
  $env:HP2_LAUNCHER_DIR, $env:HP2_DATA_DIR = $keep
  $runs | ForEach-Object { $null = $_.Handle; $_.WaitForExit() }
  $failed = @($runs | Where-Object { $_.ExitCode -ne 0 })
  if ($failed) { throw "Clip audit failed: see $Scratch\nca*.log" }
  Write-Host 'Clip audit: 6 languages passed.'
}

# ---- 2. package ----
& pwsh -NoProfile -File (Join-Path $PSScriptRoot 'package-release.ps1') -Version $version
if ($LASTEXITCODE -ne 0) { throw 'Packaging failed.' }
$staged = Join-Path $repo ".cache\dist\HotPursuit2PC-v$version-win64"
$zip = "$staged.zip"

# ---- 3. install: program files only ----
Assert-NightlyClosed
$stamp = Get-Date -Format 'yyyy-MM-dd'
$batch = Join-Path $Archive ("$stamp - HP2 nightly refresh\" + (Get-Date -Format 'HHmmss'))
$moved = @()
function Move-Aside([string]$file) {
  $rel = $file.Substring($Dest.Length + 1)
  $to = Join-Path $batch $rel
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
  Move-Item -LiteralPath $file -Destination $to
  $script:moved += $rel
}
New-Item -ItemType Directory -Force -Path $Dest | Out-Null
$new = @(Get-ChildItem -LiteralPath $staged -Recurse -File | ForEach-Object { $_.FullName.Substring($staged.Length + 1) })
$new += Split-Path -Leaf $zip
$manifest = Join-Path $Dest 'nightly-files.txt'
if (Test-Path -LiteralPath $manifest) {
  foreach ($old in Get-Content -LiteralPath $manifest) {
    $p = Join-Path $Dest $old
    if ($old -and $new -notcontains $old -and (Test-Path -LiteralPath $p)) { Move-Aside $p }
  }
}
foreach ($rel in $new) {
  $src = if ($rel -eq (Split-Path -Leaf $zip)) { $zip } else { Join-Path $staged $rel }
  $to = Join-Path $Dest $rel
  if (Test-Path -LiteralPath $to) {
    if ((Get-FileHash -LiteralPath $to).Hash -eq (Get-FileHash -LiteralPath $src).Hash) { continue }
    Move-Aside $to
  }
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
  Copy-Item -LiteralPath $src -Destination $to
}
Set-Content -LiteralPath $manifest -Value $new -Encoding utf8

$cmd = Join-Path $Dest 'Play nightly.cmd'
if (-not (Test-Path -LiteralPath $cmd)) {
  Set-Content -LiteralPath $cmd -Encoding ascii -Value @'
@echo off
rem Nightly build: all saves, settings, caches and logs stay in this folder.
set "HERE=%~dp0"
set "HP2_DATA_DIR=%HERE:~0,-1%"
set "HP2_SHORTCUT_DIRS=%HERE%no-shortcuts"
set "HP2_TEX_DIR="
set "HP2_LAUNCHER_DIR="
start "" "%HERE%HotPursuit2Launcher.exe"
'@
}
$ini = Join-Path $Dest 'launcher.ini'
if (-not (Test-Path -LiteralPath $ini)) { Set-Content -LiteralPath $ini -Encoding ascii -Value "[disc]`r`nfolder=$Rom" }

# ---- 4. the game package, only when stale ----
$keep = $env:HP2_DATA_DIR, $env:HP2_LAUNCHER_DIR, $env:HP2_TEX_DIR, $env:HP2_SHORTCUT_DIRS
$env:HP2_DATA_DIR = $Dest; $env:HP2_LAUNCHER_DIR = $null; $env:HP2_TEX_DIR = $null; $env:HP2_SHORTCUT_DIRS = Join-Path $Dest 'no-shortcuts'
try {
  function Test-Package {
    if (-not (Test-Path -LiteralPath (Join-Path $Dest 'hp2code.dll'))) { return $false }
    $p = Start-Process -FilePath (Join-Path $Dest 'nfshp2.exe') -ArgumentList '--check-package', '--rom', "`"$Rom`"" -WorkingDirectory $Dest -WindowStyle Hidden -PassThru -Wait
    return $p.ExitCode -eq 0
  }
  if (-not (Test-Package)) {
    foreach ($f in 'hp2code.dll', 'hp2code.txt') { $p = Join-Path $Dest $f; if (Test-Path -LiteralPath $p) { Move-Aside $p } }
    Write-Host 'Preparing the game package...'
    Start-Process -FilePath (Join-Path $Dest 'HotPursuit2Launcher.exe') -ArgumentList '--prepare-test', "`"$Rom`"" -WorkingDirectory $Dest -Wait
    if (-not (Test-Package)) { throw "The game package is not ready: see $Dest\prepare.log" }
  }
}
finally { $env:HP2_DATA_DIR, $env:HP2_LAUNCHER_DIR, $env:HP2_TEX_DIR, $env:HP2_SHORTCUT_DIRS = $keep }

if ($moved) {
  $log = Join-Path $Archive 'README.md'
  Add-Content -LiteralPath $log -Encoding utf8 -Value "| $stamp | $(Split-Path -Leaf (Split-Path -Parent $batch))\$(Split-Path -Leaf $batch) | $Dest | $($moved.Count) program files | replaced by nightly $version |"
}
Write-Host "Installed v$version in $Dest"
Write-Host "Zip: $zip"
Write-Host "SHA-256 $((Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash.ToLowerInvariant())"
