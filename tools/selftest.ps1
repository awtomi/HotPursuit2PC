<#
.SYNOPSIS
  Unattended self-test of the native game: dev build + tests, then short scripted scenarios at 60 and 120 fps, with a
  PASS/FAIL table of frame statistics. Exit code 0 = everything passed, 1 = a gate failed.
.DESCRIPTION
  Scenarios (all through tools/native-test.ps1 -FastBoot, HP2_FRAMETIMES=1, test exe on another display, muted):
    menu   main menu: highlight moves and a sub menu (gated phase: Menu)
    race   Quick Race, throttle, pause menu at 68 s and resume at 74 s (gated phase: MidRace)
  Not covered yet: Starting Grid via Ultimate Racer Event 1 (the button script is not recorded in the repo; add it
  to $scenarios below once known).
  Gates per scenario and fps, on the gated phase only (entry transitions PreRace/RaceStart/boot-to-menu are
  reported but not gated): p99 frame <= P99Factor x nominal tick (16.68 ms), LONGSTALL = 0, STALL <= MaxStall,
  ticksLost <= MaxTicksLost, no crash (exit 0, log ends with "Stopped"/"Ran"). The 97 tests must be green
  (skip with -SkipTests).
.PARAMETER Fps        list of HP2_FPS values (default 60,120)
.PARAMETER Only       run just one scenario (menu|race)
.PARAMETER SkipTests  do not run `build.ps1 -Preset dev`
#>
[CmdletBinding()]
param(
  [string]$Fps = "60,120",   # comma separated HP2_FPS values
  [ValidateSet('', 'menu', 'race')][string]$Only = '',
  [switch]$SkipTests,
  [double]$P99Factor = 1.15,
  [int]$MaxStall = 5,
  [int]$MaxTicksLost = 0,
  [double]$Nominal = 16.68,
  [int]$Res = 3   # internal resolution 0..5 = 1x..8x (the stall gate at 8x is GPU-bound on this PC: see report)
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$native = Join-Path $repo '.cache\native'
$fail = $false
$rows = @(); $costs = @()

if (-not $SkipTests) {
  $t = & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'build.ps1') -Preset dev 2>&1
  $line = ($t | Select-String -Pattern 'tests passed|tests failed|\d+% tests' | Select-Object -Last 1)
  $ok = ($LASTEXITCODE -eq 0)
  $rows += [pscustomobject]@{ Scenario = 'dev tests'; Fps = '-'; Phase = '-'; p50 = ''; p99 = ''; max = ''; STALL = ''; LONG = ''; Lost = ''; Result = $(if ($ok) { 'PASS' } else { 'FAIL' }); Note = "$line".Trim() }
  if (-not $ok) { $fail = $true }
}

# press scripts are game seconds counted from the main menu's arrival (FastBoot)
$quick = ((0..9 | ForEach-Object { $t = 2 + 4 * $_; "cross@$t-$($t + 0.3)" }) + (0..12 | ForEach-Object { $t = 46 + 2 * $_; "cross@$t-$($t + 1.5)" })) -join ','
$scenarios = [ordered]@{
  menu = @{ Until = 20; Gate = 'Menu'; Press = 'down@5-5.2,down@6.5-6.7,up@8-8.2,cross@9.5-9.7,circle@11.5-11.7' }
  race = @{ Until = 82; Gate = 'MidRace'; Press = "$quick,start@68-68.2,start@74-74.2" }
}
foreach ($name in $scenarios.Keys) {
  if ($Only -and $Only -ne $name) { continue }
  $s = $scenarios[$name]
  foreach ($rate in ($Fps -split "[, ]+" | Where-Object { $_ } | ForEach-Object { [int]$_ })) {
    Get-Item (Join-Path $native 'frametimes.csv'), (Join-Path $native 'HotPursuit2Native-test-stutter.log') -ErrorAction SilentlyContinue | Remove-Item -Force
    $out = & (Join-Path $PSScriptRoot 'native-test.ps1') -Until $s.Until -FastBoot -Res $Res -Press $s.Press -RealSeconds 150 `
      -Env @{ HP2_FRAMETIMES = '1'; HP2_FPS = [string]$rate } 2>&1 | ForEach-Object { "$_" }
    $exit = if (($out -join "`n") -match '\(exit (-?\d+)') { [int]$Matches[1] } else { -1 }
    $stopped = [bool]($out | Where-Object { $_ -match '^(Stopped|Ran )' })
    $csv = Join-Path $native 'frametimes.csv'; $stl = Join-Path $native 'HotPursuit2Native-test-stutter.log'
    $crash = ($exit -ne 0) -or (-not $stopped) -or -not (Test-Path $csv) -or -not (Test-Path $stl)
    if ($crash) {
      $rows += [pscustomobject]@{ Scenario = $name; Fps = $rate; Phase = $s.Gate; p50 = ''; p99 = ''; max = ''; STALL = ''; LONG = ''; Lost = ''; Result = 'FAIL'; Note = "crash/incomplete (exit $exit)" }
      $fail = $true; continue
    }
    # frames of the turbo boot are not real time: ignore game seconds before the main menu (first Menu row at a real pace)
    $j = & py -B -I (Join-Path $PSScriptRoot 'selftest_stats.py') $csv $stl --from-game 0 | ConvertFrom-Json
    if ($j.cost.seconds -gt 0) { $costs += "$name@$rate cost/refresh over $($j.cost.seconds) s of racing: game $($j.cost.game) ms, VU1 $($j.cost.vu1), GS set-up $($j.cost.gsSetup), GS busy $($j.cost.gsBusy)%, GPU $($j.cost.gpu) ms; CPU game $($j.cost.cpuGame)%, gs $($j.cost.cpuGs)%, process $($j.cost.cpuProc)%" }
    foreach ($p in 'Menu', 'PreRace', 'RaceStart', 'MidRace') {
      $ph = $j.phases.$p
      if (-not $ph) { if ($p -eq $s.Gate) { $rows += [pscustomobject]@{ Scenario = $name; Fps = $rate; Phase = $p; p50 = ''; p99 = ''; max = ''; STALL = ''; LONG = ''; Lost = ''; Result = 'FAIL'; Note = 'gated phase never reached' }; $fail = $true }; continue }
      $st = [int]$j.stall.$p; $ls = [int]$j.longstall.$p
      $gated = ($p -eq $s.Gate)
      $verdict = 'info'; $note = ''
      if ($gated) {
        $verdict = 'PASS'
        if ($ph.p99 -gt $P99Factor * $Nominal) { $verdict = 'FAIL'; $note += "p99>$([math]::Round($P99Factor * $Nominal,2)) " }
        if ($ls -gt 0) { $verdict = 'FAIL'; $note += 'LONGSTALL ' }
        if ($st -gt $MaxStall) { $verdict = 'FAIL'; $note += "STALL>$MaxStall " }
        if ($ph.ticksLost -gt $MaxTicksLost) { $verdict = 'FAIL'; $note += "ticksLost>$MaxTicksLost " }
        if ($verdict -eq 'FAIL') { $fail = $true }
      }
      $rows += [pscustomobject]@{ Scenario = $name; Fps = $rate; Phase = $p; p50 = [math]::Round($ph.p50, 2); p99 = [math]::Round($ph.p99, 2); max = [math]::Round($ph.max, 1); STALL = $st; LONG = $ls; Lost = $ph.ticksLost; Result = $verdict; Note = $note.Trim() }
    }
  }
}
$rows | Format-Table -AutoSize | Out-String -Width 200
$costs
if ($fail) { 'SELFTEST: FAIL'; exit 1 } else { 'SELFTEST: PASS'; exit 0 }
