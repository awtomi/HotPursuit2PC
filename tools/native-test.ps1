<#
.SYNOPSIS
  Scripted test run of the native runtime: build (the code package only when recomp/ changed), run to a game time with
  scripted pad presses, faster than real time by default, and collect the pictures and a short log summary.
  Everything goes to <repo>\.cache\native\test\<date time>\ (git-ignored): at_<s>.png (game frame), shot_<s>.png (window,
  post-processing and settings menu included), native.log.
  With HP2_REPLAY set (ADR 0050) the script's exit code is the replay's: 0 passed, 20 mismatch, 21 refused, 22 ended early,
  23 nothing compared, any other the game's own. A replay is refused (21) when hp2code.dll is older than recomp\ or the exe
  was not built from this tree. With HP2_RECORD set, a recording that was not written ends with 24.
.PARAMETER Until      game seconds to run (59.94 refreshes per second; the game's own time, independent of the PC's speed)
.PARAMETER Press      HP2_PRESS script, e.g. "start@124-124.3,cross@176-176.3" (game seconds)
.PARAMETER DumpAt     game seconds for game-frame pictures, e.g. "130,176"
.PARAMETER ShotAt     game seconds for window pictures
.PARAMETER Turbo      'max' (default: refreshes as fast as the game allows), a factor like '4', or '1' (real time, with sound)
.PARAMETER TurboUntil game second where the run goes back to real time, 'menu' (the main menu's arrival; default with
                      -FastBoot) or 'none'. Menus animate on real-time timers: scripted menu navigation runs in real time.
.PARAMETER FastBoot   skip the intro and the title (Start pulses until the menus' music starts, ~40 s of game instead of
                      ~150 s); then -Until, -Press, -DumpAt and -ShotAt count from the main menu's arrival
.PARAMETER Grep       extra log patterns for the summary (regex)
.PARAMETER Env        extra environment variables for the run, e.g. @{ HP2_GS_THREADS = '0' }
.PARAMETER Display   monitor for the game window, never a TV (tools/test-env.ps1): 'auto' (default; $env:HP2_TEST_DISPLAY if set), an
                      index, or part of a monitor's name
.PARAMETER DataDir    data folder of an earlier run of the same series (under .cache\test-data; default: a new, empty one)
.PARAMETER Autosave   let the run turn autosave on and save (HP2_AUTOSAVE=1), only to test saving, restarting and loading: refused
                      unless the data folder is under .cache\test-data. Every other run keeps autosave off.
.PARAMETER Race       -FastBoot and the scripted Quick Race (-Press adds to it): into a race without intro, movies or cameras
.PARAMETER Res       internal resolution 0..5 = 1x..8x (default 5); -Env @{ HP2_RES = '2' } wins
.PARAMETER Interactive  for a person testing: the window takes focus, real keyboard/controller work, sound plays
.EXAMPLE
  pwsh tools/native-test.ps1 -Until 60 -FastBoot -DumpAt "40,55"
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)][double]$Until,
  [string]$Press = '',
  [string]$DumpAt = '',
  [string]$ShotAt = '',
  [string]$Turbo = 'max',
  [string]$TurboUntil = '',
  [switch]$FastBoot,
  [switch]$NoBuild,
  [double]$RealSeconds = 0,  # real-time safety limit (default: twice the game time plus a minute)
  [string]$Grep = '',
  [hashtable]$Env = @{},
  [string]$Code = '',  # another code package (e.g. one built with HP2_TRACE_ENTRIES=1 for function-entry traces)
  [string]$Preset = 'release',  # dev = optimised with debug symbols (HP2_SAMPLE=1 profiles name functions with them)
  [string]$Display = $(if ($env:HP2_TEST_DISPLAY) { $env:HP2_TEST_DISPLAY } else { 'auto' }),
  [string]$DataDir = '',
  [switch]$Race,
  [int]$Res = 5,
  [switch]$Interactive,
  [switch]$Autosave
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$out = Join-Path $repo '.cache\native'
$rom = Join-Path $repo 'ROM\Need for Speed - Hot Pursuit 2 (USA)'
New-Item -ItemType Directory -Force -Path $out | Out-Null
. (Join-Path $PSScriptRoot 'test-env.ps1')
$screen = Get-TestDisplay $Display  # (throws before anything is built or launched)
$data = New-TestData $repo $DataDir
# (the autotest build, with the test-only autopilot of ADR 0049, keeps its own copy and log beside the normal test copy)
$stem = if ($Preset -eq 'autotest') { 'nfshp2-autotest' } else { 'nfshp2-test' }
if ($Autosave) { Assert-IsolatedData $repo $data }
if ($Race) { $FastBoot = $true; $Press = (@($Hp2QuickRacePress, $Press) | Where-Object { $_ }) -join ',' }

if (-not $NoBuild) {
  $build = & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'build.ps1') -Preset $Preset -NoTest 2>&1
  if ($LASTEXITCODE -ne 0) { $build | Select-String -Pattern 'error|FAILED' | Select-Object -First 15; throw 'build failed' }
  $dll = Join-Path $out 'hp2code.dll'
  $newest = Get-ChildItem (Join-Path $repo 'recomp') -Recurse -File | Sort-Object LastWriteTime -Descending | Select-Object -First 1
  if (-not (Test-Path $dll) -or $newest.LastWriteTime -gt (Get-Item $dll).LastWriteTime) {
    & (Join-Path $repo '.cache\build\release\recomp\hp2recomp.exe') package (Join-Path $rom 'SLUS_203.62') $dll | Select-Object -Last 1
  }
  # tests run their own copy, so a game the user has open is not disturbed (a running exe cannot be replaced)
  Copy-Item (Join-Path $repo ".cache\build\$Preset\native\nfshp2.exe") (Join-Path $out "$stem.exe") -Force
}

$run = Join-Path $out ('test\' + (Get-Date -Format 'yyyy-MM-dd HHmmss'))
New-Item -ItemType Directory -Force -Path $run | Out-Null
$vars = @{ HP2_PRESS = $Press; HP2_DUMP_AT = $DumpAt; HP2_SHOT_AT = $ShotAt; HP2_FAST_BOOT = $(if ($FastBoot) { '1' } else { '' }) }
if ($FastBoot -and -not $TurboUntil) { $TurboUntil = 'menu' }
if ($Turbo -ne '1') { $vars.HP2_TURBO = $Turbo; if ($TurboUntil -and $TurboUntil -ne 'none') { $vars.HP2_TURBO_UNTIL = $TurboUntil } }
$vars.HP2_DEV_RUN = '1'  # marks a debug run: the dev HUD (fps / smoothness, top right) shows by itself in builds that have it (ADR 0042)
$vars.HP2_RES = [string]$Res  # 8x internal resolution by default (-Env HP2_RES wins)
$vars.HP2_STARTUP_CARD = '0'  # (the controls card would eat the first scripted press)
$vars.HP2_NO_MESSAGEBOX = '1'
if (-not $Interactive) {
  # a test run must not disturb the person at the PC: no focus, no real input, no sound (the audio runs as in play, at volume 0)
  $vars.HP2_NO_ACTIVATE = '1'; $vars.HP2_NO_INPUT = '1'
  if (-not $env:HP2_AUDIO_SILENT) { $vars.HP2_AUDIO_SILENT = '1' }
}
foreach ($k in $Env.Keys) { $vars[$k] = [string]$Env[$k] }
# not to be overridden: a monitor (never the TV), this run's own data folder, and no autosave (but for -Autosave, checked above)
$vars.HP2_DISPLAY = $screen.Id; $vars.HP2_DATA_DIR = $data; $vars.HP2_AUTOSAVE = $(if ($Autosave) { '1' } else { '0' })
# record / replay (ADR 0050), from -Env or the caller's shell; a replay wins over a recording, as in the game
$replaying = [bool]$(if ($vars.ContainsKey('HP2_REPLAY')) { $vars.HP2_REPLAY } else { $env:HP2_REPLAY })
$recording = -not $replaying -and [bool]$(if ($vars.ContainsKey('HP2_RECORD')) { $vars.HP2_RECORD } else { $env:HP2_RECORD })
if ($replaying) {
  $stale = Get-StaleCode $repo $(if ($Code) { (Resolve-Path $Code).Path } else { Join-Path $out 'hp2code.dll' })
  if ($stale) { "replay: FAILED (refused): $stale (exit 21)"; exit 21 }
  $tree = Get-TreeBuild $repo  # (as it is now, before the run)
}
$saved = @{}
# (an empty value removes the variable: the runtime treats a set but empty variable as set, e.g. HP2_FAST_BOOT)
foreach ($k in $vars.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k); if ($vars[$k]) { Set-Item "env:$k" $vars[$k] } else { Remove-Item "env:$k" -ErrorAction SilentlyContinue } }
$watch = [Diagnostics.Stopwatch]::StartNew()
try {
  Push-Location $repo
  # real-time limit as a safety net: the game-time limit (--until) ends the run
  $codeArgs = if ($Code) { @('--code', (Resolve-Path $Code).Path) } else { @() }
  & (Join-Path $out "$stem.exe") --rom $rom @codeArgs --until $Until --seconds $(if ($RealSeconds -gt 0) { $RealSeconds } else { [math]::Max(60, $Until * 2 + 60) }) 2>&1 | Out-Null
  $code = $LASTEXITCODE
} finally {
  Pop-Location
  foreach ($k in $saved.Keys) { if ($saved[$k]) { Set-Item "env:$k" $saved[$k] } else { Remove-Item "env:$k" -ErrorAction SilentlyContinue } }
}
$watch.Stop()

Copy-Item (Join-Path $data "$stem.log") (Join-Path $run 'native.log')
foreach ($f in "$stem-stutter.log", 'frametimes.csv', 'autopilot-input.csv') {
  if (Test-Path (Join-Path $data $f)) { Copy-Item (Join-Path $data $f) (Join-Path $run $f) }
}
Add-Type -AssemblyName System.Drawing
foreach ($f in Get-ChildItem $out -File | Where-Object { $_.Name -match '^(at|shot)_.*\.bmp$' }) {
  $dest = Join-Path $run $f.Name
  Move-Item $f.FullName $dest -Force
  $b = [Drawing.Bitmap]::new($dest)
  $w = [math]::Min(960, $b.Width); $h = [int]($b.Height * $w / $b.Width)
  $s = [Drawing.Bitmap]::new($b, $w, $h)
  $s.Save([IO.Path]::ChangeExtension($dest, '.png'), [Drawing.Imaging.ImageFormat]::Png)
  $s.Dispose(); $b.Dispose()
}

$log = Join-Path $run 'native.log'
$replayLines = @()
if ($replaying) {
  # a replay passes only on the game's own "OK" verdict: an exe without the replay code (another -Preset) ends with 0 and none
  $verdict = Select-String -Path $log -Pattern '^replay: (OK:|FAILED )' | Select-Object -Last 1
  $passed = [bool]($verdict -and $verdict.Line.StartsWith('replay: OK:'))
  if ($code -eq 0 -and -not $passed) { $code = 23 }
  $last = if ($verdict -and ($code -eq 0 -or -not $passed)) { "$($verdict.Line) (exit $code)" }
  else { "replay: FAILED (no passing verdict in the log, exit $code)" }
  # which exe recorded and which one replayed; an OK counts only for the exe built from this tree
  $build = Select-String -Path $log -Pattern '^replay: recorded by build ' | Select-Object -Last 1
  if ($build) { $replayLines += $build.Line }
  if ($code -eq 0) {
    $built = if ($build -and $build.Line -match '; this build (\S+)$') { $Matches[1] } else { 'not named' }
    if ($built -ne $tree) { $code = 21; $last = "replay: FAILED (refused): the exe is build $built, the tree is $tree (exit 21)" }
    elseif ($tree.EndsWith('-dirty')) { $last += ' [dirty build: not proof of a fix]' }
  }
  $replayLines += $last
}
if ($recording) {
  if ($code -eq 0 -and -not (Select-String -Path $log -Pattern '^replay: recorded \d+ pad changes')) { $code = 24 }
  if ($code -ne 0) {
    $why = Select-String -Path $log -Pattern '^replay: recording FAILED' | Select-Object -Last 1
    $replayLines += if ($why) { "$($why.Line) (exit $code)" } else { "replay: recording FAILED (nothing written, exit $code)" }
  }
}
"data: $data"
Test-RunDisplay $screen $log
"run: $run  (exit $code, $([math]::Round($watch.Elapsed.TotalSeconds)) s real for $Until s of game)"
$perf = Select-String -Path $log -Pattern '^perf: vblank \d+, ([\d.]+)' | ForEach-Object { [double]$_.Matches[0].Groups[1].Value }
if ($perf) { "speed: refreshes/s min $([math]::Round(($perf | Measure-Object -Minimum).Minimum,1)) avg $([math]::Round(($perf | Measure-Object -Average).Average,1)) max $([math]::Round(($perf | Measure-Object -Maximum).Maximum,1))" }
$pattern = '^(Stopped|Ran |Turbo|Audio|menu|hook |fast boot)' + $(if ($Grep) { "|$Grep" } else { '' })
Select-String -Path $log -Pattern $pattern | Select-Object -First 40 | ForEach-Object { $_.Line.Substring(0, [math]::Min(220, $_.Line.Length)) }
Get-ChildItem $run -Filter *.png | ForEach-Object { "picture: $($_.FullName)" }
if ($replayLines) { $replayLines; exit $code }  # 0 passed, 20 mismatch, 21 refused, 22 ended early, 23 nothing compared, 24 not recorded
