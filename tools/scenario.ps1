<#
.SYNOPSIS
  Named test scenarios on top of native-test.ps1, with a short summary instead of the whole log (for people and agents:
  one command, about ten lines of output). Always builds first (incremental), so it never runs a stale executable.
.PARAMETER Scenario
  logo   boot to the EA logo (a movie, 4:3 in 16:9): shots at 19 and 22 s; prints the logo's horizontal centre (0.500 = middle)
  menu   main menu, moving the highlight down, down, up, into a menu and back: shots every second; prints the side bars'
         brightness (left, right) per shot - bars that drop out or jump show at once
  race   Quick Race with throttle (random track and car): prints refreshes/s and the GS, texture pack and GPU figures of the
         last perf windows; shots at 60 and 80 s
  dump   the race with HP2_TEX_DUMP=1 into -Pack (adds to <Pack>\dump)
.PARAMETER Pack       texture pack folder (holds replace\ and dump\), e.g. .cache\native\pack4
.PARAMETER SideBars   0 Black, 1 Matched edges (default: the settings file's)
.PARAMETER Until      game seconds (defaults: logo 24, menu 13, race/dump 100)
.PARAMETER Env        extra environment variables, e.g. @{ HP2_RES = '2' }
.PARAMETER Full       also print native-test.ps1's own output
.PARAMETER Run        summarise an existing run folder (name under .cache\native\test, or a path) without running the game
.EXAMPLE
  pwsh tools/scenario.ps1 race -Pack .cache\native\pack4
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory, Position = 0)][ValidateSet('logo', 'menu', 'race', 'dump')][string]$Scenario,
  [string]$Pack = '',
  [string]$SideBars = '',
  [double]$Until = 0,
  [hashtable]$Env = @{},
  [switch]$Full,
  [string]$Run = ''
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$env2 = @{} + $Env
if ($SideBars -ne '') { $env2['HP2_SIDEBARS'] = $SideBars }
if ($Pack) {
  $packPath = if ([IO.Path]::IsPathRooted($Pack)) { $Pack } else { Join-Path $repo $Pack }
  New-Item -ItemType Directory -Force -Path $packPath | Out-Null
  $env2['HP2_TEX_DIR'] = (Resolve-Path $packPath).Path
  $env2['HP2_TEX_TRACE'] = '1'
}
$quick = ((0..9 | ForEach-Object { $t = 2 + 4 * $_; "cross@$t-$($t + 0.3)" }) + (0..12 | ForEach-Object { $t = 46 + 2 * $_; "cross@$t-$($t + 1.5)" })) -join ','
$a = @{ Env = $env2 }
switch ($Scenario) {
  'logo' { $a.Until = 30; $a.ShotAt = '18,20,22,24,26,28' }  # (the movie keeps its own pace: when it shows varies)
  'menu' { $a.Until = 13; $a.FastBoot = $true; $a.Press = 'down@5-5.2,down@6.5-6.7,up@8-8.2,cross@9.5-9.7,circle@11.5-11.7'; $a.ShotAt = '4,5,6,7,8,9,10,11,12' }
  'race' { $a.Until = 100; $a.FastBoot = $true; $a.Press = $quick; $a.ShotAt = '60,80' }
  'dump' {
    if (-not $Pack) { throw 'dump needs -Pack <folder>' }
    $a.Until = 100; $a.FastBoot = $true; $a.Press = $quick; $env2['HP2_TEX_DUMP'] = '1'; $env2.Remove('HP2_TEX_TRACE')
  }
}
if ($Until -gt 0) { $a.Until = $Until }
if ($Run) {
  $runDir = Get-Item $(if ([IO.Path]::IsPathRooted($Run)) { $Run } else { Join-Path $repo ".cache\native\test\$Run" })
  $out = @()
} else {
  $before = Get-ChildItem (Join-Path $repo '.cache\native\test') -Directory -ErrorAction SilentlyContinue | ForEach-Object Name
  $out = & (Join-Path $PSScriptRoot 'native-test.ps1') @a 2>&1
  if ($Full) { $out | ForEach-Object { "$_" } }
  $runDir = Get-ChildItem (Join-Path $repo '.cache\native\test') -Directory | Where-Object { $before -notcontains $_.Name } | Sort-Object Name | Select-Object -Last 1
  if (-not $runDir) { $out | Select-Object -Last 15 | ForEach-Object { "$_" }; throw 'no run folder (see native-test output above)' }
}
"run: $($runDir.FullName)"
$out | Where-Object { "$_" -match '^speed:' } | ForEach-Object { "$_" }
$log = Join-Path $runDir.FullName 'native.log'
$lines = if (Test-Path $log) { Get-Content $log } else { @() }

function Get-Mean($bmp, [int[]]$xs) {
  $s = 0; $n = 0
  for ($y = [int]($bmp.Height * 0.02); $y -lt $bmp.Height * 0.98; $y += [Math]::Max(1, [int]($bmp.Height / 64))) {
    foreach ($x in $xs) { $c = $bmp.GetPixel($x, $y); $s += $c.R + $c.G + $c.B; $n += 3 }
  }
  [Math]::Round($s / [Math]::Max($n, 1), 1)
}
Add-Type -AssemblyName System.Drawing
$shots = Get-ChildItem $runDir.FullName -Filter 'shot_*.png' | Sort-Object { [double]($_.BaseName -replace 'shot_', '') }
switch ($Scenario) {
  'logo' {
    foreach ($f in $shots) {
      $b = [Drawing.Bitmap]::FromFile($f.FullName)
      $lo = $b.Width; $hi = -1  # the blue "EA GAMES" letters (the ring animates and fades; the letters stay put)
      for ($y = [int]($b.Height * 0.25); $y -lt $b.Height * 0.58; $y += 3) {
        for ($x = [int]($b.Width * 0.2); $x -lt $b.Width * 0.8; $x += 1) { $c = $b.GetPixel($x, $y); if ($c.B -gt 120 -and $c.R -lt 110) { $lo = [Math]::Min($lo, $x); $hi = [Math]::Max($hi, $x) } }
      }
      $edge = $b.GetPixel(2, [int]($b.Height / 2))
      $centre = if ($hi -ge 0) { '{0:N3}' -f (($lo + $hi + 1) / 2 / $b.Width) } else { 'not found' }
      "{0}: letters' centre {1} of the width, window edge rgb {2},{3},{4}" -f $f.BaseName, $centre, $edge.R, $edge.G, $edge.B
      $b.Dispose()
    }
  }
  'menu' {
    $row = foreach ($f in $shots) {
      $b = [Drawing.Bitmap]::FromFile($f.FullName); $w = $b.Width
      $l = Get-Mean $b @([int]($w * 0.02), [int]($w * 0.06), [int]($w * 0.10)); $r = Get-Mean $b @([int]($w * 0.90), [int]($w * 0.94), [int]($w * 0.98))
      $b.Dispose(); "$($f.BaseName -replace 'shot_','')s $l/$r"
    }
    "side bars (left/right mean brightness): " + ($row -join '  ')
  }
  default {
    $perf = $lines | Where-Object { $_ -match '^perf: vblank' } | Select-Object -Last 3
    foreach ($p in $perf) { if ($p -match 'vblank (\d+), ([\d.]+) refreshes/s.*GS set-up ([\d.]+) ms') { "vblank $($Matches[1]): $($Matches[2])/s, GS set-up $($Matches[3]) ms" } }
    $gpu = $lines | Where-Object { $_ -match '^perf:   gpu' } | Select-Object -Last 1
    if ($gpu -match '(\d+ replacements \([^)]*\))') { "gpu: $($Matches[1])" }
    if ($gpu -match 'pack uploads: ([^;]*)') { "pack uploads (last window): $($Matches[1])" }
    if ($gpu -match 'HP2_TEX_TRACE: (\d+) near-copy') { "near-copy switches (whole run): $($Matches[1])" }
    $tp = $lines | Where-Object { $_ -match 'texture pack: \d+ hashed' } | Select-Object -Last 1
    if ($tp -match '([\d.]+) ms per refresh, at most ([\d.]+)') { "pack hashing: $($Matches[1]) ms per refresh (at most $($Matches[2]))" }
    $dumped = ($lines | ForEach-Object { if ($_ -match 'texture pack: \d+ hashed.*?(\d+) dumped') { [int]$Matches[1] } } | Measure-Object -Sum).Sum
    if ($Scenario -eq 'dump') { "dumped this run: $dumped; files in dump: $((Get-ChildItem (Join-Path $env2['HP2_TEX_DIR'] 'dump') -Filter *.png -ErrorAction SilentlyContinue).Count)" }
  }
}
if ($shots) { "shots: " + (($shots | ForEach-Object Name) -join ', ') }
$err = $lines | Where-Object { $_ -match 'error|exception|crash' } | Select-Object -First 3
if ($err) { 'log errors:'; $err }
