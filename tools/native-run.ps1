<#
.SYNOPSIS
  Developer helper for the native runtime (ADR 0012): build (dist: HUD compiled out), rebuild
  the code package for its state layout, run it for a few seconds and show
  the end of its log. Everything stays in <repo>\.cache (git-ignored): the game in .cache\native, its saves, settings and
  log in a new, empty folder under .cache\test-data. The window opens on a monitor, never on a TV (tools/test-env.ps1).
.EXAMPLE
  pwsh tools/native-run.ps1 -Seconds 20
#>
[CmdletBinding()]
param([double]$Seconds = 20, [int]$Tail = 40, [switch]$NoPackage,
  [string]$Display = $(if ($env:HP2_TEST_DISPLAY) { $env:HP2_TEST_DISPLAY } else { 'auto' }))
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$out = Join-Path $repo '.cache\native'
New-Item -ItemType Directory -Force -Path $out | Out-Null
. (Join-Path $PSScriptRoot 'test-env.ps1')
$screen = Get-TestDisplay $Display
$build = & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'build.ps1') -Preset dist -NoTest 2>&1
if ($LASTEXITCODE -ne 0) { $build | Select-String -Pattern 'error|FAILED' | Select-Object -First 15; throw 'build failed' }
$rom = Join-Path $repo 'ROM\Need for Speed - Hot Pursuit 2 (USA)'
if (-not $NoPackage) {
  & (Join-Path $repo '.cache\build\dist\recomp\hp2recomp.exe') package (Join-Path $rom 'SLUS_203.62') (Join-Path $out 'hp2code.dll') | Select-Object -Last 1
}
Copy-Item (Join-Path $repo '.cache\build\dist\native\nfshp2.exe') $out -Force
$vars = @{ HP2_AUTOSAVE = '0'; HP2_DATA_DIR = (New-TestData $repo); HP2_DISPLAY = $screen.Id }  # (no autosave on developer runs)
$saved = @{}
foreach ($k in $vars.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k); Set-Item "env:$k" $vars[$k] }
try { & (Join-Path $out 'nfshp2.exe') --rom $rom --seconds $Seconds 2>&1 | Select-Object -Last $Tail }
finally { foreach ($k in $saved.Keys) { if ($saved[$k]) { Set-Item "env:$k" $saved[$k] } else { Remove-Item "env:$k" -ErrorAction SilentlyContinue } } }
