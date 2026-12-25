<#
.SYNOPSIS
  Shared by the scripts that run the game (dot-source it): which monitor a test opens on, and its new, empty data folder.
.DESCRIPTION
  Get-TestDisplay never returns a TV. A screen counts as a monitor only when it is connected by DisplayPort (or is a built-in
  panel, or DVI) and its name has no "TV"; HDMI screens are refused, since a TV cannot be told apart from a monitor there.
  The primary screen must be a monitor too (it is where the game falls back to). When that does not hold, it throws with the
  list of screens, and nothing is launched.
  New-TestData makes <repo>\.cache\test-data\<date time> for HP2_DATA_DIR: saves, settings and logs of a run or of a series
  of runs, so no run reads or writes anybody's save. Old folders are kept.
#>

function Get-TestScreens {
  if (-not ('Hp2TestScreens' -as [type])) {
    Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices; using System.Text;
public static class Hp2TestScreens {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] public struct MONITORINFOEX {
    public int cb; public RECT rc; public RECT work; public uint flags; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dev; }
  public delegate bool Proc(IntPtr h, IntPtr dc, IntPtr r, IntPtr p);
  [DllImport("user32.dll")] static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, Proc p, IntPtr d);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool GetMonitorInfoW(IntPtr h, ref MONITORINFOEX mi);
  [DllImport("user32.dll")] static extern int GetDisplayConfigBufferSizes(uint f, out uint p, out uint m);
  [DllImport("user32.dll")] static extern int QueryDisplayConfig(uint f, ref uint p, byte[] paths, ref uint m, byte[] modes, IntPtr topology);
  [DllImport("user32.dll")] static extern int DisplayConfigGetDeviceInfo(byte[] packet);
  [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  public class Screen { public string Device, Name = "", Id = "", Rect; public bool Primary; public int Width, Height; public long Output = -1; }
  // request header: type, size, adapter LUID (8 bytes), id; `at` = the LUID's place in the 72-byte path, then the id
  static byte[] Ask(int type, int size, byte[] paths, int at) {
    var q = new byte[size];
    BitConverter.GetBytes(type).CopyTo(q, 0); BitConverter.GetBytes(size).CopyTo(q, 4);
    Array.Copy(paths, at, q, 8, 8); Array.Copy(paths, at + 8, q, 16, 4);
    return DisplayConfigGetDeviceInfo(q) == 0 ? q : null;
  }
  static string Text(byte[] q, int at, int chars) { return Encoding.Unicode.GetString(q, at, chars * 2).Split('\0')[0]; }
  // in the game's order (EnumDisplayMonitors), in physical pixels
  public static List<Screen> List() {
    var old = SetThreadDpiAwarenessContext(new IntPtr(-4));
    var list = new List<Screen>();
    EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, (h, dc, r, p) => {
      var mi = new MONITORINFOEX(); mi.cb = Marshal.SizeOf(typeof(MONITORINFOEX));
      if (GetMonitorInfoW(h, ref mi))
        list.Add(new Screen { Device = mi.dev, Primary = (mi.flags & 1) != 0, Width = mi.rc.R - mi.rc.L, Height = mi.rc.B - mi.rc.T,
                              Rect = mi.rc.L + "," + mi.rc.T + "," + mi.rc.R + "," + mi.rc.B });
      return true; }, IntPtr.Zero);
    uint np, nm;
    if (GetDisplayConfigBufferSizes(2, out np, out nm) == 0) {
      var paths = new byte[np * 72]; var modes = new byte[nm * 64];
      if (QueryDisplayConfig(2, ref np, paths, ref nm, modes, IntPtr.Zero) == 0)
        for (int k = 0; k < np; k++) {
          var source = Ask(1, 84, paths, k * 72); var target = Ask(2, 420, paths, k * 72 + 20);
          if (source == null || target == null) continue;
          foreach (var s in list)
            if (string.Equals(s.Device, Text(source, 20, 32), StringComparison.OrdinalIgnoreCase)) {
              // a second target on one source (a duplicated desktop) makes the screen unusable
              s.Output = s.Output == -1 ? BitConverter.ToUInt32(target, 24) : -2;
              s.Name = (s.Name + " " + Text(target, 36, 64)).Trim(); s.Id = Text(target, 164, 128);
            }
        }
    }
    SetThreadDpiAwarenessContext(old);
    return list;
  }
}
'@
  }
  $i = 0
  foreach ($s in [Hp2TestScreens]::List()) {
    # output technology: 4 DVI, 10 DisplayPort, 11 embedded DisplayPort, 0x80000000 internal panel; 5 HDMI
    $monitor = ($s.Output -in 4, 10, 11, 2147483648) -and $s.Name -and $s.Name -notmatch '\bTV\b' -and $s.Id
    [pscustomobject]@{ Index = $i++; Name = $s.Name; Device = $s.Device; Rect = $s.Rect; Width = $s.Width; Height = $s.Height
      Primary = $s.Primary; Output = $s.Output; Monitor = [bool]$monitor; Id = $s.Id }
  }
}

function Format-TestScreens($screens) {
  $screens | ForEach-Object { "  $($_.Index): '$($_.Name)' $($_.Width)x$($_.Height) at $($_.Rect) output $($_.Output)$(if ($_.Primary) { ' primary' })$(if (-not $_.Monitor) { ' - not usable (TV or unknown)' })" }
}

# $Display: 'auto' (a non-primary monitor with the most pixels, else the primary one), an index, or part of a monitor's name.
function Get-TestDisplay([string]$Display = 'auto') {
  $screens = @(Get-TestScreens)
  $primary = $screens | Where-Object Primary | Select-Object -First 1
  $found = @(if ($Display -eq 'auto') {
      $screens | Where-Object Monitor | Sort-Object @{ Expression = 'Primary' }, @{ Expression = { $_.Width * $_.Height }; Descending = $true } | Select-Object -First 1
    } elseif ($Display -match '^\d+$') { $screens | Where-Object { $_.Index -eq [int]$Display -and $_.Monitor } }
    else { $screens | Where-Object { $_.Monitor -and $_.Name -like "*$Display*" } })
  if ($found.Count -ne 1 -or -not $primary -or -not $primary.Monitor) {
    throw ("no test run: display '$Display' does not name one monitor, or the primary screen is not a monitor. Screens:`n" + ((Format-TestScreens $screens) -join "`n"))
  }
  $found[0]
}

# Says whether the run's log shows the window on the chosen monitor.
function Test-RunDisplay($screen, [string]$log) {
  $line = Select-String -Path $log -Pattern '^display: ' -ErrorAction SilentlyContinue | Where-Object { $_.Line -match '^display: (monitor \d|the HP2_DISPLAY)' } | Select-Object -First 1
  if ($line -and $line.Line -match [regex]::Escape(" $($screen.Rect) ")) { "display check: OK, $($line.Line)" }
  else { "DISPLAY CHECK FAILED: wanted '$($screen.Name)' at $($screen.Rect); log: $(if ($line) { $line.Line } else { 'no display line' })" }
}

# A new, empty data folder under <repo>\.cache\test-data; -DataDir names the one of an earlier run of the same series.
function New-TestData([string]$repo, [string]$DataDir = '') {
  $root = Join-Path $repo '.cache\test-data'
  if ($DataDir) {
    $full = [IO.Path]::GetFullPath($DataDir, $repo)
    if (-not $full.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) { throw "-DataDir must be a folder under $root" }
  } else {
    $stamp = Get-Date -Format 'yyyy-MM-dd_HHmmss'
    $full = Join-Path $root $stamp
    for ($n = 2; Test-Path -LiteralPath $full; ++$n) { $full = Join-Path $root "$stamp-$n" }
  }
  New-Item -ItemType Directory -Force -Path $full | Out-Null
  $full
}

# A run that may save (-Autosave) only ever gets a data folder under <repo>\.cache\test-data: a real folder there, not a link that
# leads elsewhere. Throws otherwise.
function Assert-IsolatedData([string]$repo, [string]$data) {
  $root = [IO.Path]::GetFullPath((Join-Path $repo '.cache\test-data'))
  $full = [IO.Path]::GetFullPath($data, $repo)
  if (-not $full.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) { throw "no test run: saving is allowed only in a data folder under $root, not '$full'" }
  for ($dir = Get-Item -LiteralPath $full -Force; $dir.FullName.Length -ge $root.Length; $dir = $dir.Parent) {
    if ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "no test run: '$($dir.FullName)' is a link; saving is allowed only in a real folder under $root" }
  }
  foreach ($item in Get-ChildItem -LiteralPath $full -Recurse -Force) {
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "no test run: '$($item.FullName)' is a link; a run that saves must not reach outside its data folder" }
  }
}

# Game seconds from the main menu (-FastBoot): Quick Race with a random track and car, then throttle; the crosses also skip the
# loading screens and the race's opening cameras.
$Hp2QuickRacePress = ((0..9 | ForEach-Object { $t = 2 + 4 * $_; "cross@$t-$($t + 0.3)" }) + (0..12 | ForEach-Object { $t = 46 + 2 * $_; "cross@$t-$($t + 1.5)" })) -join ','

# The name the test-only build would give this source tree now (the same commands as tools/build-id.cmake): a replay is only
# worth something when the exe names it.
function Get-TreeBuild([string]$repo) {
  $head = & git -C $repo rev-parse --short=7 HEAD
  if ($LASTEXITCODE -ne 0) { return 'unknown' }
  if (& git --no-optional-locks -C $repo status --porcelain --untracked-files=no) { "$head-dirty" } else { "$head" }
}

# '' when the code package is newer than every file under recomp\ (native-test's own rule for packaging again); else why a
# run with it says nothing about these sources.
function Get-StaleCode([string]$repo, [string]$dll) {
  if (-not (Test-Path -LiteralPath $dll)) { return "no code package at $dll (run tools/native-test.ps1 without -NoBuild)" }
  $newest = Get-ChildItem -LiteralPath (Join-Path $repo 'recomp') -Recurse -File | Sort-Object LastWriteTime -Descending | Select-Object -First 1
  if ($newest -and $newest.LastWriteTime -gt (Get-Item -LiteralPath $dll).LastWriteTime) {
    return "$(Split-Path -Leaf $dll) is older than $($newest.FullName): package it again (tools/native-test.ps1 without -NoBuild)"
  }
  ''
}
