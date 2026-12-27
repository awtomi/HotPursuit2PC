# The Select Track thumbnail strip just after entering the screen against the settled one of the SAME start: the accepted run
# has the fault too (.cache\compare-nfshp2\87-thumbnails-cause.md: a stale corner group moves a thumbnail 64 columns for about
# 0.5 s), so a comparison with it cannot see it. Used by tools/route-test.ps1; self-test tests/tools/test-route-tools.ps1.
Add-Type -AssemblyName System.Drawing

$StripBox = 400, 905, 1640, 965   # the strip and the arrow, in a 1920x1080 picture
$StripChannel = 24                # largest channel difference that does not count
$StripPercent = 3.0               # share of the box that may differ
$StripEarly = 'track_a', 'track_b', 'track_c'
$StripSettled = 'track_set'

function Get-StripPixels([string]$path) {
  $b = [Drawing.Bitmap]::new((Resolve-Path -LiteralPath $path).Path)
  try {
    $x0 = [int][math]::Floor($StripBox[0] * $b.Width / 1920); $y0 = [int][math]::Floor($StripBox[1] * $b.Height / 1080)
    $x1 = [int][math]::Ceiling($StripBox[2] * $b.Width / 1920); $y1 = [int][math]::Ceiling($StripBox[3] * $b.Height / 1080)
    $lock = $b.LockBits([Drawing.Rectangle]::new($x0, $y0, $x1 - $x0, $y1 - $y0), 'ReadOnly', 'Format32bppArgb')
    $bytes = [byte[]]::new($lock.Stride * ($y1 - $y0))
    [Runtime.InteropServices.Marshal]::Copy($lock.Scan0, $bytes, 0, $bytes.Length)
    $b.UnlockBits($lock)
    [pscustomobject]@{ Size = "$($b.Width)x$($b.Height)"; Bytes = $bytes }
  } finally { $b.Dispose() }
}

# percent of the strip's pixels that differ
function Get-StripDifference([string]$settled, [string]$early) {
  $a = Get-StripPixels $settled; $b = Get-StripPixels $early
  if ($a.Size -ne $b.Size) { throw "pictures of different sizes: $($a.Size) and $($b.Size)" }
  $p = $a.Bytes; $q = $b.Bytes; $n = 0
  for ($i = 0; $i -lt $p.Length; $i += 4) {
    if ([math]::Abs($p[$i] - $q[$i]) -gt $StripChannel -or [math]::Abs($p[$i + 1] - $q[$i + 1]) -gt $StripChannel -or
      [math]::Abs($p[$i + 2] - $q[$i + 2]) -gt $StripChannel) { $n++ }
  }
  100.0 * $n * 4 / $p.Length
}

# One result per start that enters Select Track: ok, fault or missing, with what to say.
function Get-StripResults([string]$dir, [string[]]$tags = @('1-race', '2-police')) {
  foreach ($tag in $tags) {
    $files = @{}
    foreach ($n in $StripEarly + $StripSettled) { $files[$n] = Join-Path $dir "$tag-shot_$n.png" }
    $missing = @($StripEarly + $StripSettled | Where-Object { -not (Test-Path -LiteralPath $files[$_]) })
    if ($missing.Count) { [pscustomobject]@{ Tag = $tag; Status = 'missing'; Detail = "no capture $($missing -join ', ')" }; continue }
    $worst = 0.0; $name = ''
    foreach ($n in $StripEarly) {
      $d = Get-StripDifference $files[$StripSettled] $files[$n]
      if ($d -gt $worst) { $worst = $d; $name = $n }
    }
    $status = if ($worst -gt $StripPercent) { 'fault' } else { 'ok' }
    $detail = if ($name) { '{0} differs from {1} in {2:0.0} % of the strip' -f $name, $StripSettled, $worst } else { 'identical' }
    [pscustomobject]@{ Tag = $tag; Status = $status; Detail = $detail }
  }
}
