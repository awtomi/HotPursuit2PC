<#
.SYNOPSIS
  Short, separate two-player split screen run (tools/route/split.txt): enter the race, capture both halves, pause, resume,
  end the game. Not part of route-test.ps1, so that the route's timing stays comparable. About 3 to 4 minutes (estimate).
.DESCRIPTION
  A test run has no controllers, so both pad ports get the same input: this cannot show that each side pauses or steers on its
  own (docs/route-test.md says which hook is missing). The race is not finished or quit through its menu. No save, no timing
  judged, no baseline. Results: .cache\split\<date time>\. Exit 0: every step ran, the split car screen and a pause screen
  were seen and there is no error line; 1 otherwise. Look at the pictures: nothing judges them.
.PARAMETER NoBuild   use the autotest exe already in .cache\native
#>
[CmdletBinding()]
param(
  [switch]$NoBuild,
  [string]$Display = $(if ($env:HP2_TEST_DISPLAY) { $env:HP2_TEST_DISPLAY } else { 'VG259QM5A' })
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$tmp = Join-Path $repo '.cache\tmp'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$env:TEMP = $tmp
$env:TMP = $tmp
if (-not $NoBuild) {
  $build = & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'build.ps1') -Preset autotest -NoTest 2>&1
  if ($LASTEXITCODE -ne 0) { $build | Select-String -Pattern 'error|FAILED' | Select-Object -First 15; throw 'build failed' }
  Copy-Item (Join-Path $repo '.cache\build\autotest\native\nfshp2.exe') (Join-Path $repo '.cache\native\nfshp2-autotest.exe') -Force
}
$stamp = Get-Date -Format 'yyyy-MM-dd_HHmmss'
$dir = Join-Path $repo ".cache\split\$stamp"
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$data = Join-Path $repo ".cache\test-data\split_$stamp"

$h = @{ HP2_AUTOPILOT = (Join-Path $PSScriptRoot 'route\split.txt'); HP2_FPS = '60'; HP2_DYNRES = '0' }
$out = & (Join-Path $PSScriptRoot 'native-test.ps1') -FastBoot -NoBuild -Preset autotest -Turbo 1 -Res 5 -Until 400 -Env $h `
  -Display $Display -DataDir ".cache\test-data\split_$stamp" 2>&1 | ForEach-Object { "$_" }
$out | Set-Content (Join-Path $dir 'out.txt')
$head = $out | Where-Object { $_ -match '^run: (.*?)  \(exit (-?\d+)' } | Select-Object -First 1
if (-not $head -or $head -notmatch '^run: (.*?)  \(exit (-?\d+)') { throw "no run folder from native-test.ps1: $($out | Select-Object -Last 5)" }
$runDir = $Matches[1]; $code = [int]$Matches[2]
Copy-Item (Join-Path $runDir 'native.log') (Join-Path $dir 'native.log')
Add-Type -AssemblyName System.Drawing
foreach ($f in Get-ChildItem $data -Filter 'shot_split_*.bmp' -ErrorAction SilentlyContinue) {
  $b = [Drawing.Bitmap]::new($f.FullName)
  $b.Save((Join-Path $dir "$($f.BaseName).png"), [Drawing.Imaging.ImageFormat]::Png)
  $b.Dispose()
}

$log = @(Get-Content (Join-Path $dir 'native.log'))
$problems = @(
  if ($code -ne 0) { "the game ended with exit code $code" }
  if (-not ($out -match '^display check: OK')) { 'the window was not on the chosen monitor' }
  if (-not ($log -match '^autopilot: done ')) { 'the script did not finish' }
  $log -match '^autopilot: FAIL'
  if (-not ($log -match '^screen: .*"Select Car2P"')) { 'the two-player car screen was never shown' }
  if (-not ($log -match '^screen: .*"Pause')) { 'no pause screen' }
  $log -match '(?i)\berror\b|\bcrash|no native code|exception|device was lost' -notmatch '^Audio: output closed'
  foreach ($n in 'split_cars', 'split_race', 'split_pause', 'split_resumed') {
    if (-not (Test-Path (Join-Path $dir "shot_$n.png"))) { "no capture $n" }
  }
)
$log -match '^(screen: |pad: players |autopilot: (begin|end|FAIL))' | Select-Object -Last 30
"results: $dir"
if ($problems.Count) { $problems | Select-Object -First 10 | ForEach-Object { "FAIL: $_" }; exit 1 }
'RESULT: steps passed (look at the pictures)'
exit 0
