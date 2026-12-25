<#
.SYNOPSIS
  Compares the game-frame captures of two runs of the same replay (old, new), pairing frames by game time. No game is run.
.DESCRIPTION
  Per frame: identical or not, share of differing pixels, largest channel difference (0..255; alpha is ignored), the largest
  connected difference, bounding boxes of the differing areas, and each named region. A picture (old | new | difference) is written for differing frames only.
  Exit code: 0 all identical; 2 differs, all within the limits; 3 differs; 4 could not compare (no frames, an unpaired frame,
  different sizes, a one-colour frame, an unreadable file, no -Expect or fewer pairs than it, a bad argument). 1 means the script itself failed to start.
  Details: docs/route-test.md.
.PARAMETER Old, New     the two capture folders (at_<game second>.bmp)
.PARAMETER Pattern      files to take (default at_*.bmp; shot_*.bmp for window pictures; 24/32-bit BMP or PNG)
.PARAMETER MaxDiff      limit for pixels no region judges: largest channel difference allowed
.PARAMETER MaxPercent   limit for the same pixels: share of differing pixels allowed, in percent (only together with -MaxDiff)
.PARAMETER MaxBlob      limit for the same pixels: largest connected (8 neighbours) group of pixels differing by more than 8,
                        in frame pixels. With any tolerance it is 16 unless given: a column cut out of a digit is more.
.PARAMETER Regions      JSON file: { "size":[1920,1080], "regions":[ {"name":"hud","box":[x0,y0,x1,y1],"maxDiff":3,"maxPercent":1,
                        "maxBlob":16,"minLuma":160} ] }. Boxes are in "size" coordinates (scaled to the frame; without "size": frame pixels),
                        x1/y1 excluded. minLuma judges the pixels brighter than that in the old OR the new frame (text on a moving
                        ground); the region's other pixels fall to the limits outside regions.
                        maxPercent needs maxDiff. With no limit at all, the area must be identical.
.PARAMETER Expect       required: fewest pairs that count as a comparison (guards two runs that both died early)
.PARAMETER AllowBlank   compare one-colour frames too (black screens); without it they are not comparable
.PARAMETER Out          folder for report.txt and pictures (default .cache\scratch\compare-captures\<date time>)
.PARAMETER PanelWidth   width of one panel of the picture (frames are reduced by a whole factor to fit; 0 = full size)
.EXAMPLE
  pwsh tools/compare-captures.ps1 -Old .cache\...\old -New .cache\...\new -Regions hud.json -Expect 26
.EXAMPLE
  pwsh tools/compare-captures.ps1 -Old old -New new -MaxDiff 3 -MaxPercent 0.5 -Expect 26
#>
param(
  [string]$Old = '',
  [string]$New = '',
  [string]$Pattern = 'at_*.bmp',
  [string]$MaxDiff = '',
  [string]$MaxPercent = '',
  [string]$MaxBlob = '',
  [string]$Regions = '',
  [int]$Expect = 0,
  [string]$Out = '',
  [int]$PanelWidth = 1920,
  [switch]$NoPictures,
  [switch]$AllowBlank
)
$ErrorActionPreference = 'Stop'
[cultureinfo]::CurrentCulture = [cultureinfo]::InvariantCulture
$unknown = $args

Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.IO; using System.Threading.Tasks;
public sealed class Hp2Img {
  public byte[] Data; public int Off, W, H, Stride, Step; public bool BottomUp;
  public int Row(int y) { return Off + (BottomUp ? H - 1 - y : y) * Stride; }
  public static Hp2Img Bmp(string path) {
    var b = File.ReadAllBytes(path);
    if (b.Length < 54 || b[0] != 'B' || b[1] != 'M') throw new InvalidDataException("not a BMP: " + path);
    int bpp = BitConverter.ToUInt16(b, 28), comp = BitConverter.ToInt32(b, 30), h = BitConverter.ToInt32(b, 22);
    var i = new Hp2Img { Data = b, Off = BitConverter.ToInt32(b, 10), W = BitConverter.ToInt32(b, 18), H = Math.Abs(h), BottomUp = h > 0, Step = bpp / 8 };
    if ((bpp != 24 && bpp != 32) || (comp != 0 && comp != 3) || i.W <= 0 || i.H <= 0) throw new InvalidDataException("unsupported BMP: " + path);
    i.Stride = (i.W * bpp + 31) / 32 * 4;
    if (i.Off + (long)i.Stride * i.H > b.Length) throw new InvalidDataException("truncated BMP: " + path);
    return i;
  }
}
public sealed class Hp2Box { public int X0 = int.MaxValue, Y0 = int.MaxValue, X1 = -1, Y1 = -1; public long Count; public int Max;
  public void Add(Hp2Box o) { if (o.X0 < X0) X0 = o.X0; if (o.Y0 < Y0) Y0 = o.Y0; if (o.X1 > X1) X1 = o.X1; if (o.Y1 > Y1) Y1 = o.Y1; Count += o.Count; if (o.Max > Max) Max = o.Max; } }
public sealed class Hp2Stat { public long Pixels, Count, Unjudged; public int Max, Blob; }
public static class Hp2Cmp {
  const int Cell = 32;
  // largest channel difference of every pixel
  public static byte[] Diff(Hp2Img a, Hp2Img b) {
    var d = new byte[a.W * a.H];
    Parallel.For(0, a.H, y => { int i = a.Row(y), j = b.Row(y);
      for (int x = 0; x < a.W; ++x, i += a.Step, j += b.Step) {
        int m = Math.Abs(a.Data[i] - b.Data[j]), g = Math.Abs(a.Data[i + 1] - b.Data[j + 1]), r = Math.Abs(a.Data[i + 2] - b.Data[j + 2]);
        if (g > m) m = g; if (r > m) m = r; d[y * a.W + x] = (byte)m; } });
    return d;
  }
  // differing areas: touching 32 px cells are one area; largest first
  public static List<Hp2Box> Areas(byte[] d, int w, int h) {
    int cw = (w + Cell - 1) / Cell, ch = (h + Cell - 1) / Cell; var cells = new Hp2Box[cw * ch];
    Parallel.For(0, ch, cy => { for (int y = cy * Cell; y < Math.Min(h, (cy + 1) * Cell); ++y) for (int x = 0; x < w; ++x) { int m = d[y * w + x]; if (m == 0) continue;
      var c = cells[cy * cw + x / Cell] ?? (cells[cy * cw + x / Cell] = new Hp2Box());
      if (x < c.X0) c.X0 = x; if (x > c.X1) c.X1 = x; if (y < c.Y0) c.Y0 = y; if (y > c.Y1) c.Y1 = y; if (m > c.Max) c.Max = m; ++c.Count; } });
    var areas = new List<Hp2Box>(); var todo = new Stack<int>();
    for (int s = 0; s < cells.Length; ++s) { if (cells[s] == null) continue;
      var box = new Hp2Box(); box.Add(cells[s]); cells[s] = null; todo.Push(s);
      while (todo.Count > 0) { int c = todo.Pop(), x = c % cw, y = c / cw;
        for (int ny = Math.Max(0, y - 1); ny <= Math.Min(ch - 1, y + 1); ++ny) for (int nx = Math.Max(0, x - 1); nx <= Math.Min(cw - 1, x + 1); ++nx) {
          int n = ny * cw + nx; if (cells[n] == null) continue; box.Add(cells[n]); cells[n] = null; todo.Push(n); } }
      areas.Add(box); }
    areas.Sort((p, q) => q.Count.CompareTo(p.Count));
    return areas;
  }
  public static bool OneColour(Hp2Img a) {
    int f = a.Row(0);
    for (int y = 0; y < a.H; ++y) { int i = a.Row(y); for (int x = 0; x < a.W; ++x, i += a.Step) if (a.Data[i] != a.Data[f] || a.Data[i + 1] != a.Data[f + 1] || a.Data[i + 2] != a.Data[f + 2]) return false; }
    return true;
  }
  static bool Bright(Hp2Img a, int i, int minLuma) { return 114 * a.Data[i] + 587 * a.Data[i + 1] + 299 * a.Data[i + 2] > 1000 * minLuma; }
  // largest 8-connected group of pixels that differ visibly (more than 8) among those selected
  static int Blob(byte[] d, int w, bool[] pick, bool wanted) {
    int h = d.Length / w, best = 0; var seen = new bool[d.Length]; var todo = new Stack<int>();
    for (int s = 0; s < d.Length; ++s) { if (d[s] <= 8 || seen[s] || (pick != null && pick[s] != wanted)) continue;
      int n = 0; seen[s] = true; todo.Push(s);
      while (todo.Count > 0) { int c = todo.Pop(), x = c % w, y = c / w; ++n;
        for (int ny = Math.Max(0, y - 1); ny <= Math.Min(h - 1, y + 1); ++ny) for (int nx = Math.Max(0, x - 1); nx <= Math.Min(w - 1, x + 1); ++nx) {
          int k = ny * w + nx; if (seen[k] || d[k] <= 8 || (pick != null && pick[k] != wanted)) continue; seen[k] = true; todo.Push(k); } }
      if (n > best) best = n; }
    return best;
  }
  // one region; minLuma < 0 = every pixel, else those bright in old or new. judged marks the pixels this region judged.
  public static Hp2Stat Region(byte[] d, Hp2Img old, Hp2Img now, int x0, int y0, int x1, int y1, int minLuma, bool[] judged) {
    var s = new Hp2Stat(); var mine = new bool[d.Length];
    for (int y = y0; y < y1; ++y) { int i = old.Row(y) + x0 * old.Step, j = now.Row(y) + x0 * now.Step;
      for (int x = x0; x < x1; ++x, i += old.Step, j += now.Step) { int k = y * old.W + x, m = d[k];
        if (minLuma >= 0 && !Bright(old, i, minLuma) && !Bright(now, j, minLuma)) { if (m != 0) ++s.Unjudged; continue; }
        mine[k] = judged[k] = true; ++s.Pixels; if (m != 0) { ++s.Count; if (m > s.Max) s.Max = m; } } }
    s.Blob = Blob(d, old.W, mine, true);
    return s;
  }
  // the pixels no region judged (all of them when judged is null)
  public static Hp2Stat Outside(byte[] d, int w, bool[] judged) {
    var s = new Hp2Stat();
    for (int i = 0; i < d.Length; ++i) { if (judged != null && judged[i]) continue; ++s.Pixels; int m = d[i]; if (m != 0) { ++s.Count; if (m > s.Max) s.Max = m; } }
    s.Blob = Blob(d, w, judged, false);
    return s;
  }
  // BGRA picture: old | new | difference (dim old; yellow = differs by 1..8, red = by more), reduced by the whole factor f
  public static byte[] Picture(Hp2Img a, Hp2Img b, byte[] d, int f, out int width, out int height) {
    const int Gap = 4; int pw = (a.W + f - 1) / f, ph = (a.H + f - 1) / f, W = 3 * pw + 2 * Gap; width = W; height = ph;
    var o = new byte[W * ph * 4];
    Parallel.For(0, ph, y => {
      for (int x = 0; x < W; ++x) { int p = 4 * (y * W + x); o[p] = 255; o[p + 1] = 0; o[p + 2] = 255; o[p + 3] = 255; }
      for (int x = 0; x < pw; ++x) { int a0 = 0, a1 = 0, a2 = 0, b0 = 0, b1 = 0, b2 = 0, n = 0, m = 0;
        for (int yy = y * f; yy < Math.Min(a.H, (y + 1) * f); ++yy) for (int xx = x * f; xx < Math.Min(a.W, (x + 1) * f); ++xx, ++n) {
          int i = a.Row(yy) + xx * a.Step, j = b.Row(yy) + xx * b.Step;
          a0 += a.Data[i]; a1 += a.Data[i + 1]; a2 += a.Data[i + 2]; b0 += b.Data[j]; b1 += b.Data[j + 1]; b2 += b.Data[j + 2];
          if (d[yy * a.W + xx] > m) m = d[yy * a.W + xx]; }
        int p = 4 * (y * W + x), q = p + 4 * (pw + Gap), r = q + 4 * (pw + Gap);
        o[p] = (byte)(a0 / n); o[p + 1] = (byte)(a1 / n); o[p + 2] = (byte)(a2 / n);
        o[q] = (byte)(b0 / n); o[q + 1] = (byte)(b1 / n); o[q + 2] = (byte)(b2 / n);
        byte dim = (byte)((a0 + a1 + a2) / (9 * n));
        o[r] = m == 0 ? dim : (byte)0; o[r + 1] = m == 0 ? dim : m > 8 ? (byte)0 : (byte)255; o[r + 2] = m == 0 ? dim : (byte)255; o[r + 3] = 255; } });
    return o;
  }
}
'@
Add-Type -AssemblyName System.Drawing

function Stop-Unusable([string]$why) { "RESULT: could not compare: $why"; exit 4 }

function Read-Frame([string]$path) {
  if ($path -notmatch '\.png$') { return [Hp2Img]::Bmp($path) }
  $bmp = [Drawing.Bitmap]::new($path)
  try {
    $lock = $bmp.LockBits([Drawing.Rectangle]::new(0, 0, $bmp.Width, $bmp.Height), 'ReadOnly', 'Format32bppArgb')
    $bytes = [byte[]]::new($lock.Stride * $bmp.Height)
    [Runtime.InteropServices.Marshal]::Copy($lock.Scan0, $bytes, 0, $bytes.Length)
    $bmp.UnlockBits($lock)
    $i = [Hp2Img]::new(); $i.Data = $bytes; $i.W = $bmp.Width; $i.H = $bmp.Height; $i.Stride = $lock.Stride; $i.Step = 4
    $i
  } finally { $bmp.Dispose() }
}

# frames by game time: at_141.0159.bmp and at_141.01590.bmp are the same moment
function Get-Frames([string]$dir) {
  $map = @{}
  foreach ($f in Get-ChildItem -LiteralPath $dir -File -Filter $Pattern) {
    $key = $f.BaseName; $time = [double]::MaxValue
    if ($f.BaseName -match '^(.*?)_(\d+(\.\d+)?)$') { $time = [double]$Matches[2]; $key = '{0}_{1:0.0000}' -f $Matches[1], $time }
    if ($map.ContainsKey($key)) { throw "two files for one moment in ${dir}: $($f.Name), $($map[$key].File.Name)" }
    $map[$key] = [pscustomobject]@{ File = $f; Time = $time }
  }
  $map
}

# limits are plain numbers with a decimal point: '0,5' would be read as 5
function Get-Number($v, [string]$what) {
  if ($null -eq $v -or "$v" -eq '') { return $null }
  if ("$v" -notmatch '^\d+(\.\d+)?$') { throw "$what '$v' is not a number (use a decimal point)" }
  [double]"$v"
}
# with no limit, identical; a percent alone would let any strong difference through, so it needs a channel limit
function Get-Limit($diff, $percent, $blob, [string]$where) {
  $d = Get-Number $diff "maxDiff $where"; $p = Get-Number $percent "maxPercent $where"; $b = Get-Number $blob "maxBlob $where"
  if ($null -ne $p -and $null -eq $d) { throw "maxPercent $where needs maxDiff too" }
  $none = $null -eq $d -and $null -eq $b
  [pscustomobject]@{
    Diff = if ($null -ne $d) { $d } elseif ($none) { 0 } else { 255 }
    Percent = if ($null -ne $p) { $p } elseif ($none) { 0 } else { 100 }
    Blob = if ($null -ne $b) { $b } else { 16 }
  }
}
function Test-Limit($stat, $limit) { $stat.Max -le $limit.Diff -and (Get-Percent $stat) -le $limit.Percent -and $stat.Blob -le $limit.Blob }
function Get-Percent($stat) { if ($stat.Pixels) { 100.0 * $stat.Count / $stat.Pixels } else { 0 } }
function Format-Stat($stat) { '{0:0.####}% ({1} px), max {2}, largest connected {3} px' -f (Get-Percent $stat), $stat.Count, $stat.Max, $stat.Blob }
# what the run that made a capture folder says about its build and replay
function Get-ReplayLines([string]$dir) {
  $log = Join-Path $dir 'native.log'
  if (Test-Path -LiteralPath $log) { @(Get-Content -LiteralPath $log | Where-Object { $_ -match '^replay: (recorded by build|OK:|MISMATCH|FAIL)' }) }
}

try {
  if ($unknown.Count) { Stop-Unusable "unknown argument(s): $unknown" }
  foreach ($d in $Old, $New) { if (-not $d -or -not (Test-Path -LiteralPath $d -PathType Container)) { Stop-Unusable "no capture folder '$d'" } }
  $Old = (Resolve-Path -LiteralPath $Old).Path.TrimEnd('\', '/'); $New = (Resolve-Path -LiteralPath $New).Path.TrimEnd('\', '/')
  if ($Old -eq $New) { Stop-Unusable 'old and new are the same folder' }
  if ($Expect -lt 1) { Stop-Unusable '-Expect <pairs the replay should give> is required' }
  $outside = Get-Limit $MaxDiff $MaxPercent $MaxBlob 'outside regions'
  $regionList = @(); $refSize = $null
  if ($Regions) {
    $json = Get-Content -LiteralPath $Regions -Raw | ConvertFrom-Json -AsHashtable
    $refSize = $json.size
    $regionList = @($json.regions)
    if (-not $regionList.Count) { Stop-Unusable "no regions in $Regions" }
    foreach ($r in $regionList) {
      $bad = @($r.Keys | Where-Object { $_ -notin 'name', 'box', 'maxDiff', 'maxPercent', 'maxBlob', 'minLuma' })
      if ($bad.Count -or -not $r.name -or @($r.box).Count -ne 4) { Stop-Unusable "bad region '$($r.name)' (keys: name, box[4], maxDiff, maxPercent, maxBlob, minLuma)" }
      $null = Get-Limit $r.maxDiff $r.maxPercent $r.maxBlob "of region $($r.name)"
      $null = Get-Number $r.minLuma "minLuma of region $($r.name)"
    }
  }
  $a = Get-Frames $Old; $b = Get-Frames $New
  if (-not $a.Count -or -not $b.Count) { Stop-Unusable "no '$Pattern' files (old $($a.Count), new $($b.Count))" }
  if (-not $Out) { $Out = Join-Path (Split-Path -Parent $PSScriptRoot) ".cache\scratch\compare-captures\$(Get-Date -Format 'yyyy-MM-dd_HHmmss_fff')" }
  $Out = (New-Item -ItemType Directory -Force -Path $Out).FullName

  $report = [Collections.Generic.List[string]]::new()
  function Write-Line([string]$s) { $report.Add($s); $s }
  Write-Line "old: $Old"
  Write-Line "new: $New"
  Write-Line "limits outside regions: max difference $($outside.Diff), differing pixels $($outside.Percent)%, connected $($outside.Blob) px"
  $builds = @()
  foreach ($side in @(@('old', $Old), @('new', $New))) {
    $said = @(Get-ReplayLines $side[1])
    foreach ($line in $said) { Write-Line "  $($side[0]) $line"; if ($line -match '; this build (\S+)') { $builds += $Matches[1] } }
    if ($said.Count -and -not ($said -match '^replay: OK:')) { Write-Line "WARNING: the $($side[0]) run's replay did not end with 'replay: OK:'" }
  }
  if ($builds.Count -eq 2 -and $builds[0] -eq $builds[1]) { Write-Line "WARNING: both folders come from build $($builds[0])" }

  $unpaired = 0; $unusable = 0; $pairs = 0; $identical = 0; $within = 0; $differs = 0
  $keys = @(@($a.Keys) + @($b.Keys) | Sort-Object -Unique | Sort-Object { $(if ($a[$_]) { $a[$_].Time } else { $b[$_].Time }) }, { $_ })
  foreach ($k in $keys) {
    if (-not $a[$k] -or -not $b[$k]) {
      ++$unpaired
      Write-Line "$k  UNPAIRED: only in $(if ($a[$k]) { 'old' } else { 'new' })"
      continue
    }
    $name = $a[$k].File.BaseName
    try {
      foreach ($file in $a[$k].File, $b[$k].File) {
        if ($file.Extension -eq '.png' -and (Test-Path -LiteralPath ([IO.Path]::ChangeExtension($file.FullName, '.bmp')))) { throw "$($file.Name) is a reduced copy: compare the .bmp beside it" }
      }
      $x = Read-Frame $a[$k].File.FullName; $y = Read-Frame $b[$k].File.FullName
      if ($x.W -ne $y.W -or $x.H -ne $y.H) { ++$unusable; Write-Line "$name  SIZES DIFFER: $($x.W)x$($x.H) and $($y.W)x$($y.H)"; continue }
      if (-not $AllowBlank -and ([Hp2Cmp]::OneColour($x) -or [Hp2Cmp]::OneColour($y))) { ++$unusable; Write-Line "$name  ONE COLOUR: nothing to compare (-AllowBlank if the screen is meant to be)"; continue }
      $diff = [Hp2Cmp]::Diff($x, $y)
      $covered = $null
      if ($regionList.Count) { $covered = [bool[]]::new($diff.Length) }  # (the judged pixels; assigned directly, an if-expression would copy it)
      $regionLines = @(); $ok = $true
      foreach ($r in $regionList) {
        $sx = if ($refSize) { $x.W / $refSize[0] } else { 1 }; $sy = if ($refSize) { $x.H / $refSize[1] } else { 1 }
        $x0 = [int][math]::Floor($r.box[0] * $sx); $y0 = [int][math]::Floor($r.box[1] * $sy)
        $x1 = [int][math]::Ceiling($r.box[2] * $sx); $y1 = [int][math]::Ceiling($r.box[3] * $sy)
        if ($x0 -lt 0 -or $y0 -lt 0 -or $x1 -gt $x.W -or $y1 -gt $x.H -or $x0 -ge $x1 -or $y0 -ge $y1) { throw "region '$($r.name)' is not inside the $($x.W)x$($x.H) frame" }
        $luma = if ($null -ne $r.minLuma) { [int]$r.minLuma } else { -1 }
        $s = [Hp2Cmp]::Region($diff, $x, $y, $x0, $y0, $x1, $y1, $luma, $covered)
        if (-not $s.Pixels) { throw "region '$($r.name)' has no pixel to judge (minLuma)" }
        $limit = Get-Limit $r.maxDiff $r.maxPercent $r.maxBlob "of region $($r.name)"
        $pass = Test-Limit $s $limit
        if (-not $pass) { $ok = $false }
        $state = if (-not $s.Count) { 'identical' } elseif ($pass) { 'within' } else { "OVER (max $($limit.Diff), $($limit.Percent)%, connected $($limit.Blob) px)" }
        $regionLines += "    region $($r.name): $state, $(Format-Stat $s)$(if ($s.Unjudged) { "; $($s.Unjudged) differing px not bright, judged outside" })"
      }
      $all = [Hp2Cmp]::Outside($diff, $x.W, $null)
      $rest = if ($regionList.Count) { [Hp2Cmp]::Outside($diff, $x.W, $covered) } else { $all }
      ++$pairs
      if (-not $all.Count) { ++$identical; Write-Line "$name  identical  $($x.W)x$($x.H)"; $regionLines | Where-Object { $_ -match 'OVER' } | ForEach-Object { Write-Line $_ }; continue }
      if (-not (Test-Limit $rest $outside)) { $ok = $false }
      if ($ok) { ++$within } else { ++$differs }
      Write-Line "$name  $(if ($ok) { 'within limits' } else { 'DIFFERS' })  $($x.W)x$($x.H)  $(Format-Stat $all)"
      if ($regionList.Count) { Write-Line "    outside regions: $(Format-Stat $rest)$(if (-not (Test-Limit $rest $outside)) { '  OVER' })" }
      $regionLines | ForEach-Object { Write-Line $_ }
      $areas = [Hp2Cmp]::Areas($diff, $x.W, $x.H)
      foreach ($c in $areas | Select-Object -First 6) { Write-Line ('    area x {0}..{1}, y {2}..{3}: {4} px, max {5}' -f $c.X0, $c.X1, $c.Y0, $c.Y1, $c.Count, $c.Max) }
      if ($areas.Count -gt 6) { Write-Line "    and $($areas.Count - 6) smaller area(s)" }
      if (-not $NoPictures) {
        $factor = if ($PanelWidth -gt 0) { [int][math]::Max(1, [math]::Ceiling($x.W / $PanelWidth)) } else { 1 }
        $pw = 0; $ph = 0
        $pixels = [Hp2Cmp]::Picture($x, $y, $diff, $factor, [ref]$pw, [ref]$ph)
        $pic = [Drawing.Bitmap]::new($pw, $ph, [Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $lock = $pic.LockBits([Drawing.Rectangle]::new(0, 0, $pw, $ph), 'WriteOnly', 'Format32bppArgb')
        [Runtime.InteropServices.Marshal]::Copy($pixels, 0, $lock.Scan0, $pixels.Length)
        $pic.UnlockBits($lock)
        $file = Join-Path $Out "$name-diff.png"
        $pic.Save($file, [Drawing.Imaging.ImageFormat]::Png); $pic.Dispose()
        Write-Line "    picture: $file"
      }
    } catch { ++$unusable; Write-Line "$name  UNREADABLE or unusable: $($_.Exception.Message)" }
  }

  Write-Line "pairs $pairs (identical $identical, within limits $within, differ $differs), unpaired $unpaired, not comparable $unusable"
  if ($unpaired -or $unusable) { $code = 4; $verdict = 'could not compare: unpaired or unusable frames' }
  elseif ($pairs -lt $Expect) { $code = 4; $verdict = "could not compare: $pairs pair(s), $Expect expected" }
  elseif ($differs) { $code = 3; $verdict = 'differs' }
  elseif ($within) { $code = 2; $verdict = 'differs within limits' }
  else { $code = 0; $verdict = 'identical' }
  Write-Line "RESULT: $verdict"
  $report | Set-Content -LiteralPath (Join-Path $Out 'report.txt') -Encoding utf8
  "report: $(Join-Path $Out 'report.txt')"
  exit $code
} catch { Stop-Unusable "$($_.Exception.Message) (line $($_.InvocationInfo.ScriptLineNumber))" }
