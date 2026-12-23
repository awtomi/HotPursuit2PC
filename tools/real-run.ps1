<#
.SYNOPSIS
  One short REAL-TIME run of the release nfshp2.exe (no turbo), closed by itself after at most 120 s. Collects the game's
  log, the stutter log and the frame times in <repo>\logs\real-run-<date time>\ and prints a summary.
.DESCRIPTION
  Same discipline as tools/native-test.ps1 (non-interactive): the window does not take focus, no real keyboard/controller
  input, no sound (the audio runs, at volume 0); it opens on a monitor, never on a TV (tools/test-env.ps1). Saves, settings
  and logs are in a new, empty data folder under <repo>\.cache\test-data.
  The exe is copied to <repo>\.cache\native\nfshp2-realrun.exe (a running game is never disturbed; its logs are named after
  it) and run there, next to hp2code.dll. Only the process this script started is
  stopped, by PID, at -Seconds (capped at 120).
.PARAMETER Exe          the release nfshp2.exe to run (default: <repo>\.cache\build\release\native\nfshp2.exe)
.PARAMETER Seconds      real-time limit, 1..120 (default 120)
.PARAMETER NoFastBoot   do not skip the intro/title with scripted Start pulses (HP2_FAST_BOOT)
.PARAMETER Display      monitor for the window: 'auto' (default; $env:HP2_TEST_DISPLAY if set), an index or part of its name
.PARAMETER DataDir      data folder of an earlier run of the same series (under .cache\test-data; default: a new, empty one)
.PARAMETER Press        HP2_PRESS script (game seconds from the main menu, or from the start with -NoFastBoot)
.PARAMETER Race         press the scripted Quick Race: into a race without intro, movies or cameras
.EXAMPLE
  pwsh tools/real-run.ps1
#>
[CmdletBinding()]
param(
  [string]$Exe = '',
  [ValidateRange(1, 120)][int]$Seconds = 120,
  [switch]$NoFastBoot,
  [string]$Display = $(if ($env:HP2_TEST_DISPLAY) { $env:HP2_TEST_DISPLAY } else { 'auto' }),
  [string]$DataDir = '',
  [string]$Press = '',
  [switch]$Race
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$native = Join-Path $repo '.cache\native'
$rom = Join-Path $repo 'ROM\Need for Speed - Hot Pursuit 2 (USA)'
if (-not $Exe) { $Exe = Join-Path $repo '.cache\build\release\native\nfshp2.exe' }
if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "Not found: $Exe (pwsh tools/build.ps1 -Preset release -NoTest)" }
if ((Split-Path -Leaf $Exe) -ne 'nfshp2.exe') { throw "Expected nfshp2.exe, got $(Split-Path -Leaf $Exe)" }
if (-not (Test-Path (Join-Path $native 'hp2code.dll'))) { throw "hp2code.dll missing in $native (tools/native-run.ps1 makes it)" }
. (Join-Path $PSScriptRoot 'test-env.ps1')
$screen = Get-TestDisplay $Display
$data = New-TestData $repo $DataDir
if ($Race) { $Press = (@($Hp2QuickRacePress, $Press) | Where-Object { $_ }) -join ',' }
$stem = 'nfshp2-realrun'
$copy = Join-Path $native "$stem.exe"
Copy-Item -LiteralPath $Exe -Destination $copy -Force
$run = Join-Path $repo ('logs\real-run-' + (Get-Date -Format 'yyyy-MM-dd_HHmmss'))
New-Item -ItemType Directory -Force -Path $run | Out-Null
$csv = Join-Path $run 'frametimes.csv'

$vars = @{
  HP2_FRAMETIMES = $csv; HP2_NO_MESSAGEBOX = '1'; HP2_RES = '5'
  HP2_AUTOSAVE = '0'  # test runs do not turn autosave on
  HP2_DATA_DIR = $data; HP2_STARTUP_CARD = '0'
  HP2_DISPLAY = $screen.Id; HP2_NO_ACTIVATE = '1'; HP2_NO_INPUT = '1'; HP2_AUDIO_SILENT = '1'
}
if ($Press) { $vars.HP2_PRESS = $Press }
if (-not $NoFastBoot) { $vars.HP2_FAST_BOOT = '1' }
$saved = @{}
foreach ($k in $vars.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k); Set-Item "env:$k" $vars[$k] }
$exit = $null; $killed = $false
# Menu screenshots (best effort, never fatal): the game window of THIS process (by PID), at ~25 s and ~55 s, into the run folder.
Add-Type -AssemblyName System.Drawing
if (-not ('Hp2RealRunShot' -as [type])) {
  Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class Hp2RealRunShot {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [DllImport("user32.dll")] public static extern IntPtr GetWindowDC(IntPtr h);
  [DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
  [DllImport("gdi32.dll")] public static extern IntPtr CreateCompatibleDC(IntPtr dc);
  [DllImport("gdi32.dll")] public static extern IntPtr CreateCompatibleBitmap(IntPtr dc, int w, int h);
  [DllImport("gdi32.dll")] public static extern IntPtr SelectObject(IntPtr dc, IntPtr o);
  [DllImport("gdi32.dll")] public static extern bool DeleteObject(IntPtr o);
  [DllImport("gdi32.dll")] public static extern bool DeleteDC(IntPtr dc);
  // returns an HBITMAP (caller deletes it) with the window content (PW_RENDERFULLCONTENT = 2), or IntPtr.Zero
  public static IntPtr Grab(IntPtr h) {
    RECT r; if (h == IntPtr.Zero || !GetWindowRect(h, out r)) return IntPtr.Zero;
    int w = r.R - r.L, ht = r.B - r.T; if (w <= 0 || ht <= 0) return IntPtr.Zero;
    IntPtr wdc = GetWindowDC(h), mdc = CreateCompatibleDC(wdc), bmp = CreateCompatibleBitmap(wdc, w, ht);
    IntPtr old = SelectObject(mdc, bmp); bool ok = PrintWindow(h, mdc, 2); SelectObject(mdc, old);
    DeleteDC(mdc); ReleaseDC(h, wdc);
    if (!ok) { DeleteObject(bmp); return IntPtr.Zero; }
    return bmp;
  }
}
'@
}
function Save-GameShot($proc, [string]$path) {
  try {
    $proc.Refresh()
    $hbm = [Hp2RealRunShot]::Grab($proc.MainWindowHandle)
    if ($hbm -eq [IntPtr]::Zero) { return $false }
    try { $img = [Drawing.Image]::FromHbitmap($hbm); try { $img.Save($path, [Drawing.Imaging.ImageFormat]::Png) } finally { $img.Dispose() } }
    finally { [void][Hp2RealRunShot]::DeleteObject($hbm) }
    return $true
  } catch { return $false }
}
$shotAt = @(25, 55) | Where-Object { $_ -lt $Seconds }
$shotDone = 0
$watch = [Diagnostics.Stopwatch]::StartNew()
try {
  $p = Start-Process -FilePath $copy -ArgumentList @('--rom', "`"$rom`"", '--seconds', [string]$Seconds) -WorkingDirectory $repo -PassThru
  try {
    while (-not $p.HasExited -and $watch.Elapsed.TotalSeconds -lt ($Seconds + 5)) {
      if ($shotDone -lt @($shotAt).Count -and $watch.Elapsed.TotalSeconds -ge @($shotAt)[$shotDone]) {
        $name = 'menu-{0:D2}s.png' -f @($shotAt)[$shotDone]
        if (-not (Save-GameShot $p (Join-Path $run $name))) { "screenshot $name skipped (no window or capture failed)" }
        $shotDone++
      }
      [void]$p.WaitForExit(500)
    }
    if (-not $p.HasExited) { $killed = $true; Stop-Process -Id $p.Id -Force; $p.WaitForExit(10000) | Out-Null }
    $exit = $p.ExitCode
  } finally {
    if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }  # only the PID this script started
  }
} finally {
  foreach ($k in $saved.Keys) { if ($saved[$k]) { Set-Item "env:$k" $saved[$k] } else { Remove-Item "env:$k" -ErrorAction SilentlyContinue } }
}
$watch.Stop()

foreach ($f in "$stem.log", "$stem-stutter.log") {
  $src = Join-Path $data $f
  if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination $run -Force }
}
$log = Join-Path $run "$stem.log"
"run: $run"
"data: $data"
if (Test-Path -LiteralPath $log) { Test-RunDisplay $screen $log }
"exit code: $exit  (real $([math]::Round($watch.Elapsed.TotalSeconds, 1)) s$(if ($killed) { ', killed by this script at the limit' }))"
if (Test-Path -LiteralPath $log) {
  "log lines: $((Get-Content -LiteralPath $log | Measure-Object).Count)"
  $errs = Select-String -Path $log -Pattern 'error|fail|exception|crash|fatal|unhandled|abort' -CaseSensitive:$false
  "error-like lines: $(($errs | Measure-Object).Count)"
  $errs | Select-Object -First 15 | ForEach-Object { '  ' + $_.Line.Substring(0, [math]::Min(200, $_.Line.Length)) }
  $menu = Select-String -Path $log -Pattern '^(menu|fast boot)' | Select-Object -First 3
  $menu | ForEach-Object { 'milestone: ' + $_.Line.Substring(0, [math]::Min(160, $_.Line.Length)) }
} else { 'no log was written' }
if (Test-Path -LiteralPath $csv) {
  $rows = Import-Csv -LiteralPath $csv
  $ms = @($rows | ForEach-Object { [double]$_.frame_ms } | Where-Object { $_ -gt 0 })
  if ($ms.Count -gt 0) {
    $sum = ($ms | Measure-Object -Sum).Sum
    $max = ($ms | Measure-Object -Maximum).Maximum
    $s = $ms | Sort-Object
    $p99 = $s[[math]::Min($s.Count - 1, [int][math]::Ceiling(0.99 * $s.Count) - 1)]
    'frames: {0}  fps avg {1:N1}  min {2:N1} (worst frame {3:N1} ms)  p99 frame {4:N1} ms  over 33 ms: {5}' -f $ms.Count, (1000.0 * $ms.Count / $sum), (1000.0 / $max), $max, $p99, @($ms | Where-Object { $_ -gt 33 }).Count
  } else { 'frametimes.csv has no frame rows' }
} else { 'no frametimes.csv' }
$left = @(Get-Process -Name $stem -ErrorAction SilentlyContinue)
"processes left: $($left.Count)"
