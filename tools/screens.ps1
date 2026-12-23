<#
.SYNOPSIS
  Visual regression harness: scripted runs of the native game that photograph named screens (menus, race, pause...),
  a golden set per aspect/resolution, and a per-pixel comparison with a diff heatmap and one PASS/FAIL line per screen.
.DESCRIPTION
  The game is never run from its install folder: the executable (default: the installed copy) is copied into
  <repo>\.cache\native\screens\bin\ with a fixed hp2native.ini and a fresh copy of the memory-card fixture
  (.cache\native\screens\fixture\saves, taken once from the install's saves\), and run with --rom/--code pointing at the
  install (disc\ and hp2code.dll). Settings menus are untouched, the install folder is only read.
  Screens are grouped in routes (one game run each, one HP2_PRESS script, several HP2_SHOT_AT pictures):
    title   no fast boot, turbo until the title: title (PRESS START)
    menus   fast boot: main, worldracing, quickrace (Quick Race list), carselect, options
    race    fast boot: grid (Starting Grid), countdown, hud (race), pause, pauseoptions, quitconfirm
  Not reachable by script: garage, results (see the notes printed by 'list').
.PARAMETER Mode
  capture  run the routes, pictures to <Out>\<aspect>\<screen>.png (+ contact.png per aspect)
  bless    copy a capture run (-Run, default the latest) to .cache\golden\<aspect>\<res>\<screen>.png  (only this mode
           writes the golden set)
  compare  capture (or use -Run) and compare with the golden set: PASS/FAIL per screen, heatmaps in <run>\diff\
  list     print the screen table
  explore  free run for finding timings: -Press, -ShotAt, -Until, -FastBoot (pictures in <Out>\explore\)
.PARAMETER Screens    names or 'all' (default)
.PARAMETER Aspect     16:9, 4:3 or both (default)
.PARAMETER Res        internal resolution 0..5 = 1x..8x (default 2 = 3x)
.PARAMETER Against    compare: aspect of the golden set to compare with (default: the same; e.g. 4:3 to force a mismatch)
.PARAMETER Tolerance  compare: a pixel differs when a channel differs by more than this (0..255, default 40)
.PARAMETER MaxPercent compare: FAIL when more than this % of the (unmasked) pixels differ (default per screen, else 2)
.EXAMPLE
  pwsh tools/screens.ps1 capture -Screens all -Aspect both
  pwsh tools/screens.ps1 bless
  pwsh tools/screens.ps1 compare -Aspect 16:9 -Screens main,pause
  pwsh tools/screens.ps1 compare -Run <run folder> -Aspect 16:9 -Against 4:3
#>
[CmdletBinding()]
param(
  [Parameter(Position = 0)][ValidateSet('capture', 'bless', 'compare', 'list', 'explore')][string]$Mode = 'capture',
  [string]$Exe = 'D:\Claude Files\WIP\downloaded build\nfshp2.exe',
  [string[]]$Screens = @('all'),
  [ValidateSet('16:9', '4:3', 'both')][string]$Aspect = 'both',
  [int]$Res = 2,
  [string]$Out = '',
  [string]$Run = '',
  [string]$Golden = '',
  [string]$Against = '',
  [int]$Tolerance = 40,
  [double]$MaxPercent = -1,
  [switch]$Textures,                 # use the install's texture pack (default: none, HP2_TEX_REPLACE=0)
  [string]$Display = $(if ($env:HP2_TEST_DISPLAY) { $env:HP2_TEST_DISPLAY } else { 'auto' }),
  # explore
  [string]$Press = '', [string]$ShotAt = '', [double]$Until = 30, [switch]$FastBoot, [hashtable]$Env = @{}
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$base = Join-Path $repo '.cache\native\screens'
if (-not $Golden) { $Golden = Join-Path $repo '.cache\golden' }

# ---- the screen table -------------------------------------------------------------------------------------------------
# Times are game seconds; with FastBoot they count from the main menu's arrival (menus then run in real time).
# Mask: rectangles (fractions of the picture: x0,y0,x1,y1) left out of the comparison (moving backgrounds and the like).
# Max: % of differing pixels allowed for that screen.
$routes = [ordered]@{
  title = @{ FastBoot = $false; Until = 0; Press = ''; Turbo = 'max'; TurboUntil = '' }  # Until filled from the shots
  menus = @{ FastBoot = $true; Until = 0; Press = 'cross@2-2.2,cross@5-5.2,cross@9-9.2'; Turbo = 'max'; TurboUntil = 'menu' }
  race  = @{ FastBoot = $true; Until = 0; Press = ''; Turbo = 'max'; TurboUntil = 'menu' }
}
$table = @(
  [pscustomobject]@{ Name = 'title';        Route = 'title'; At = '170';  Max = 2; Mask = @() }
  [pscustomobject]@{ Name = 'main';         Route = 'menus'; At = '1.5';  Max = 2; Mask = @() }
  [pscustomobject]@{ Name = 'worldracing';  Route = 'menus'; At = '4';    Max = 2; Mask = @() }
)
$notes = @()

function Get-Table { if ($Screens -contains 'all') { $table } else { $table | Where-Object { $Screens -contains $_.Name } } }
function Aspect-Dir([string]$a) { $a -replace ':', 'x' }   # 16:9 -> 16x9 (folder names)
function Aspect-Env([string]$a) { if ($a -eq '4:3') { '1' } else { '0' } }

# ---- pixel helpers (C#: LockBits, fast) ---------------------------------------------------------------------------------
Add-Type -AssemblyName System.Drawing
if (-not ('Hp2Screens' -as [type])) {
  $null = [Drawing.Bitmap]::new(1, 1)  # loads System.Drawing.Common and its GDI+ helpers
  $refs = [AppDomain]::CurrentDomain.GetAssemblies() | Where-Object { -not $_.IsDynamic -and $_.Location -and $_.GetName().Name -match '^(System.Drawing|System.Private.Windows|System.Runtime$|System.Runtime.InteropServices$|System.Primitives|System.ComponentModel.Primitives$|netstandard$)' } | ForEach-Object Location
  Add-Type -ReferencedAssemblies $refs -TypeDefinition @'
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
public static class Hp2Screens {
  static int[] Pixels(Bitmap b) {
    var d = b.LockBits(new Rectangle(0, 0, b.Width, b.Height), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
    var p = new int[b.Width * b.Height];
    for (int y = 0; y < b.Height; ++y) Marshal.Copy(d.Scan0 + y * d.Stride, p, y * b.Width, b.Width);
    b.UnlockBits(d); return p;
  }
  // returns {differing, compared, maxChannelDiff, meanAbsDiff*1000}; heat: golden dimmed to grey, differing pixels red..yellow
  public static double[] Diff(string goldenPath, string shotPath, int tol, double[] mask, string heatPath) {
    using (var g = new Bitmap(goldenPath)) using (var s = new Bitmap(shotPath)) {
      if (g.Width != s.Width || g.Height != s.Height) return new double[] { -1, g.Width, g.Height, s.Width * 100000.0 + s.Height };
      int w = g.Width, h = g.Height; var a = Pixels(g); var c = Pixels(s); var o = new int[w * h];
      long diff = 0, n = 0, sum = 0; int max = 0;
      for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        int i = y * w + x; bool masked = false;
        for (int m = 0; m + 3 < mask.Length; m += 4)
          if (x >= mask[m] * w && y >= mask[m + 1] * h && x < mask[m + 2] * w && y < mask[m + 3] * h) { masked = true; break; }
        int pa = a[i], pc = c[i];
        int dr = Math.Abs(((pa >> 16) & 255) - ((pc >> 16) & 255)), dg = Math.Abs(((pa >> 8) & 255) - ((pc >> 8) & 255)), db = Math.Abs((pa & 255) - (pc & 255));
        int d = Math.Max(dr, Math.Max(dg, db));
        int grey = (((pa >> 16) & 255) + ((pa >> 8) & 255) + (pa & 255)) / 3 / 3;
        if (masked) { o[i] = unchecked((int)0xFF000000) | (grey << 16) | (grey << 8) | (grey + 60 > 255 ? 255 : grey + 60); continue; }
        ++n; sum += d; if (d > max) max = d;
        if (d > tol) { ++diff; int yv = Math.Min(255, d * 2); o[i] = unchecked((int)0xFF000000) | (255 << 16) | (yv << 8); }
        else o[i] = unchecked((int)0xFF000000) | (grey << 16) | (grey << 8) | grey;
      }
      if (heatPath != null) {
        using (var hb = new Bitmap(w, h, PixelFormat.Format32bppArgb)) {
          var d = hb.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
          for (int y = 0; y < h; ++y) Marshal.Copy(o, y * w, d.Scan0 + y * d.Stride, w);
          hb.UnlockBits(d); hb.Save(heatPath, ImageFormat.Png);
        }
      }
      return new double[] { diff, n, max, n > 0 ? sum * 1000.0 / n : 0 };
    }
  }
  public static void Contact(string[] paths, string[] labels, string outPath, int cols, int tw) {
    int th = tw * 9 / 16 + 22, rows = (paths.Length + cols - 1) / cols;
    using (var sheet = new Bitmap(cols * tw, Math.Max(1, rows) * th)) using (var gr = Graphics.FromImage(sheet)) using (var f = new Font("Segoe UI", 10)) {
      gr.Clear(Color.FromArgb(24, 28, 36)); gr.InterpolationMode = System.Drawing.Drawing2D.InterpolationMode.HighQualityBicubic;
      for (int i = 0; i < paths.Length; ++i) {
        int x = (i % cols) * tw, y = (i / cols) * th;
        using (var b = new Bitmap(paths[i])) {
          int ih = th - 22, iw = Math.Min(tw - 4, b.Width * ih / b.Height); ih = iw * b.Height / b.Width;
          gr.DrawImage(b, x + (tw - iw) / 2, y + 2, iw, ih);
        }
        gr.DrawString(labels[i], f, Brushes.Orange, x + 4, y + th - 20);
      }
      sheet.Save(outPath, ImageFormat.Png);
    }
  }
}
'@
}

# ---- running the game ---------------------------------------------------------------------------------------------------
function Assert-Free {
  # the person at the PC comes first: no run while the installed game or its launcher is open
  for ($i = 0; $i -lt 60; ++$i) {
    $busy = Get-Process -Name HotPursuit2Launcher, nfshp2, HotPursuit2Native -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path -notlike "$base*" }
    if (-not $busy) { return }
    if ($i -eq 0) { Write-Host "waiting: the game or the launcher is open ($(($busy | ForEach-Object { $_.Path }) -join ', '))" }
    Start-Sleep -Seconds 10
  }
  throw 'the game or the launcher is still open after 10 minutes: run skipped'
}

function Prepare-Bin {
  if (-not (Test-Path $Exe)) { throw "no executable: $Exe" }
  $exeDir = Split-Path -Parent (Resolve-Path $Exe).Path
  $bin = Join-Path $base 'bin'
  New-Item -ItemType Directory -Force -Path $bin | Out-Null
  $dst = Join-Path $bin 'nfshp2.exe'
  if (-not (Test-Path $dst) -or (Get-FileHash $dst).Hash -ne (Get-FileHash $Exe).Hash) { Copy-Item $Exe $dst -Force }
  # fixed settings (the install's own hp2native.ini changes when the person plays)
  @('[graphics]', 'renderer=1', "resolution=$Res", 'framerate=1', 'fullscreen=0', 'vsync=0', 'filter=0', 'aspect_ratio=0',
    'side_bars=1', 'hud_edges=1', 'letterbox_wide=0', 'anisotropic=0', 'sharpen=0', 'scanlines=0', 'antialiasing=0',
    'controller_layout=0', 'language=0') | Set-Content -Path (Join-Path $bin 'hp2native.ini') -Encoding ascii
  # memory card: a fixture taken once from the install, copied fresh for every run (a run may write to it)
  $fixture = Join-Path $base 'fixture\saves'
  if (-not (Test-Path $fixture)) {
    New-Item -ItemType Directory -Force -Path $fixture | Out-Null
    if (Test-Path (Join-Path $exeDir 'saves')) { Copy-Item (Join-Path $exeDir 'saves\*') $fixture -Recurse -Force }
  }
  Remove-Item (Join-Path $bin 'saves') -Recurse -Force -ErrorAction SilentlyContinue
  Copy-Item $fixture (Join-Path $bin 'saves') -Recurse -Force
  $rom = Join-Path $exeDir 'disc'
  $li = Join-Path $exeDir 'launcher.ini'
  if (Test-Path $li) { $f = (Get-Content $li | Where-Object { $_ -match '^folder=' } | Select-Object -First 1); if ($f) { $rom = $f.Substring(7) } }
  @{ Bin = $dst; Rom = $rom; Code = (Join-Path $exeDir 'hp2code.dll'); ExeDir = $exeDir }
}

# one game run: returns the folder holding shot_<t>.png (full size) and native.log
function Invoke-Game([hashtable]$r, [string]$shots, [string]$aspect, [string]$dir, [hashtable]$extra = @{}) {
  Assert-Free
  $p = Prepare-Bin
  New-Item -ItemType Directory -Force -Path (Join-Path $dir '.cache\native') | Out-Null
  $until = $r.Until
  if ($until -le 0) { $until = (($shots -split ',' | ForEach-Object { [double]$_ }) | Measure-Object -Maximum).Maximum + 1 }
  $vars = [ordered]@{
    HP2_PRESS = $r.Press; HP2_SHOT_AT = $shots; HP2_DUMP_AT = ''; HP2_FAST_BOOT = $(if ($r.FastBoot) { '1' } else { '' })
    HP2_TURBO = $r.Turbo; HP2_TURBO_UNTIL = $r.TurboUntil; HP2_ASPECT = (Aspect-Env $aspect); HP2_RES = [string]$Res
    HP2_DISPLAY = $Display; HP2_NO_ACTIVATE = '1'; HP2_NO_INPUT = '1'; HP2_MUTE = '1'; HP2_AUDIO_SILENT = '1'
    HP2_AUTOSAVE = '0'
    HP2_TEX_REPLACE = $(if ($Textures) { '' } else { '0' }); HP2_TEX_DIR = $(if ($Textures) { Join-Path $p.ExeDir 'textures' } else { '' })
  }
  foreach ($k in $extra.Keys) { $vars[$k] = [string]$extra[$k] }
  $saved = @{}
  foreach ($k in $vars.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k); if ($vars[$k]) { Set-Item "env:$k" $vars[$k] } else { Remove-Item "env:$k" -ErrorAction SilentlyContinue } }
  $watch = [Diagnostics.Stopwatch]::StartNew()
  try {
    Push-Location $dir   # HP2_SHOT_AT writes .cache\native\shot_<t>.bmp under the working folder
    & $p.Bin --rom $p.Rom --code $p.Code --until $until --seconds ([math]::Max(90, $until * 2 + 90)) 2>&1 | Out-Null
    $code = $LASTEXITCODE
  } finally {
    Pop-Location
    foreach ($k in $saved.Keys) { if ($saved[$k]) { Set-Item "env:$k" $saved[$k] } else { Remove-Item "env:$k" -ErrorAction SilentlyContinue } }
  }
  $watch.Stop()
  $exeLog = Join-Path (Split-Path $p.Bin) ([IO.Path]::GetFileNameWithoutExtension($p.Bin) + '.log')   # the game names its log after its exe (native.log before Wave 3)
  if (-not (Test-Path $exeLog)) { $exeLog = Join-Path (Split-Path $p.Bin) 'native.log' }
  Copy-Item $exeLog (Join-Path $dir 'native.log') -Force
  foreach ($f in Get-ChildItem (Join-Path $dir '.cache\native') -Filter 'shot_*.bmp') {
    $b = [Drawing.Bitmap]::new($f.FullName)
    $b.Save((Join-Path $dir ($f.BaseName + '.png')), [Drawing.Imaging.ImageFormat]::Png); $b.Dispose()
    Remove-Item $f.FullName
  }
  $fb = Select-String -Path (Join-Path $dir 'native.log') -Pattern '^fast boot: main menu reached at game second ([\d.]+)' | Select-Object -First 1
  [pscustomobject]@{ Exit = $code; Seconds = [math]::Round($watch.Elapsed.TotalSeconds, 1); Menu = $(if ($fb) { $fb.Matches[0].Groups[1].Value } else { '' }) }
}

function Invoke-Capture([string]$runDir) {
  $sel = @(Get-Table)
  if (-not $sel) { throw "no such screens: $($Screens -join ', ') (see 'list')" }
  $aspects = if ($Aspect -eq 'both') { @('16:9', '4:3') } else { @($Aspect) }
  $total = [Diagnostics.Stopwatch]::StartNew()
  foreach ($a in $aspects) {
    $ad = Join-Path $runDir (Aspect-Dir $a)
    New-Item -ItemType Directory -Force -Path $ad | Out-Null
    foreach ($rn in $routes.Keys) {
      $items = @($sel | Where-Object Route -eq $rn)
      if (-not $items) { continue }
      $rd = Join-Path $ad "route-$rn"
      $res = Invoke-Game $routes[$rn] (($items | ForEach-Object At) -join ',') $a $rd
      "$a route $rn : exit $($res.Exit), $($res.Seconds) s real$(if ($res.Menu) { ", main menu at game $($res.Menu) s" })"
      foreach ($s in $items) {
        $src = Join-Path $rd "shot_$($s.At).png"
        if (Test-Path $src) { Copy-Item $src (Join-Path $ad "$($s.Name).png") -Force } else { "  missing: $($s.Name) (shot_$($s.At))" }
      }
    }
    $pngs = @($sel | ForEach-Object { Join-Path $ad "$($_.Name).png" } | Where-Object { Test-Path $_ })
    if ($pngs) { [Hp2Screens]::Contact([string[]]$pngs, [string[]]($pngs | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_) }), (Join-Path $ad 'contact.png'), 4, 480) }
  }
  @{ Res = $Res; Exe = $Exe; ExeHash = (Get-FileHash $Exe).Hash; Textures = [bool]$Textures; When = (Get-Date -Format s) } | ConvertTo-Json | Set-Content (Join-Path $runDir 'run.json')
  "capture: $runDir ($([math]::Round($total.Elapsed.TotalSeconds)) s)"
}

function Resolve-Run {
  if ($Run) { if ([IO.Path]::IsPathRooted($Run)) { return $Run } else { return Join-Path $base $Run } }
  $last = Get-ChildItem $base -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{4}-\d\d-\d\d ' -and (Test-Path (Join-Path $_.FullName 'run.json')) } | Sort-Object Name | Select-Object -Last 1
  if (-not $last) { throw 'no capture run yet' }
  $last.FullName
}
function New-RunDir { $d = if ($Out) { $Out } else { Join-Path $base (Get-Date -Format 'yyyy-MM-dd HHmmss') }; New-Item -ItemType Directory -Force -Path $d | Out-Null; (Resolve-Path $d).Path }

switch ($Mode) {
  'list' {
    foreach ($s in $table) { '{0,-13} route {1,-6} shot at {2,6} s  max {3}%  mask {4}' -f $s.Name, $s.Route, $s.At, $s.Max, ($s.Mask -join ',') }
    foreach ($rn in $routes.Keys) { "route ${rn}: fast boot $($routes[$rn].FastBoot), press '$($routes[$rn].Press)'" }
    $notes
  }
  'explore' {
    $d = Join-Path (New-RunDir) 'explore'
    $r = @{ FastBoot = [bool]$FastBoot; Until = $Until; Press = $Press; Turbo = 'max'; TurboUntil = $(if ($FastBoot) { 'menu' } else { '' }) }
    $aspects = if ($Aspect -eq 'both') { @('16:9') } else { @($Aspect) }
    $res = Invoke-Game $r $ShotAt $aspects[0] $d $Env
    "explore: $d  exit $($res.Exit), $($res.Seconds) s real, menu at $($res.Menu)"
    $pngs = @(Get-ChildItem $d -Filter 'shot_*.png' | Sort-Object { [double]($_.BaseName -replace 'shot_', '') } | ForEach-Object FullName)
    if ($pngs) { [Hp2Screens]::Contact([string[]]$pngs, [string[]]($pngs | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_) }), (Join-Path $d 'contact.png'), 4, 480); "contact: $(Join-Path $d 'contact.png')" }
  }
  'capture' { Invoke-Capture (New-RunDir) }
  'bless' {
    $rd = Resolve-Run
    $meta = Get-Content (Join-Path $rd 'run.json') | ConvertFrom-Json
    $n = 0
    foreach ($ad in Get-ChildItem $rd -Directory | Where-Object Name -in '16x9', '4x3') {
      if ($Aspect -ne 'both' -and $ad.Name -ne (Aspect-Dir $Aspect)) { continue }
      $gd = Join-Path $Golden "$($ad.Name)\$($meta.Res)"
      New-Item -ItemType Directory -Force -Path $gd | Out-Null
      foreach ($s in Get-Table) {
        $src = Join-Path $ad.FullName "$($s.Name).png"
        if (Test-Path $src) { Copy-Item $src (Join-Path $gd "$($s.Name).png") -Force; ++$n }
      }
      if (Test-Path (Join-Path $ad.FullName 'contact.png')) { Copy-Item (Join-Path $ad.FullName 'contact.png') (Join-Path $gd 'contact.png') -Force }
      Copy-Item (Join-Path $rd 'run.json') (Join-Path $gd 'run.json') -Force
    }
    "bless: $n pictures from $rd -> $Golden"
  }
  'compare' {
    $rd = if ($Run) { Resolve-Run } else { $d = New-RunDir; Invoke-Capture $d; $d }
    $meta = Get-Content (Join-Path $rd 'run.json') | ConvertFrom-Json
    $diffDir = Join-Path $rd 'diff'
    New-Item -ItemType Directory -Force -Path $diffDir | Out-Null
    $aspects = if ($Aspect -eq 'both') { @('16:9', '4:3') } else { @($Aspect) }
    $fails = 0
    foreach ($a in $aspects) {
      $g = if ($Against) { $Against } else { $a }
      $gd = Join-Path $Golden "$(Aspect-Dir $g)\$($meta.Res)"
      foreach ($s in Get-Table) {
        $shot = Join-Path $rd "$(Aspect-Dir $a)\$($s.Name).png"; $gold = Join-Path $gd "$($s.Name).png"
        $label = '{0,-5} {1,-13}' -f $a, $s.Name
        if (-not (Test-Path $shot)) { "SKIP $label no picture in the run"; continue }
        if (-not (Test-Path $gold)) { "SKIP $label no golden picture ($gold)"; continue }
        $heat = Join-Path $diffDir "$(Aspect-Dir $a)-$($s.Name).png"
        $mask = [double[]]@($s.Mask | ForEach-Object { $_ })
        $r = [Hp2Screens]::Diff($gold, $shot, $Tolerance, $mask, $heat)
        if ($r[0] -lt 0) { "FAIL $label size differs (golden $($r[1])x$($r[2]))"; ++$fails; continue }
        $pct = 100.0 * $r[0] / [math]::Max(1, $r[1])
        $lim = if ($MaxPercent -ge 0) { $MaxPercent } else { $s.Max }
        $ok = $pct -le $lim
        if (-not $ok) { ++$fails }
        '{0} {1} {2,7:N3}% pixels differ (limit {3}%, tol {4}), max channel diff {5}, mean {6:N2}{7}' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $label, $pct, $lim, $Tolerance, $r[2], ($r[3] / 1000), $(if (-not $ok) { "  heatmap $heat" } else { '' })
      }
    }
    "compare: $rd vs $Golden ($fails failed)"
    if ($fails) { exit 1 }
  }
}
