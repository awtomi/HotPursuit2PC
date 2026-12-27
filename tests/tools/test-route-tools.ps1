# Self-test of the route test's checks on small sample data it makes itself; no game, no build:
#   pwsh tests/tools/test-route-tools.ps1
# Its sample files go to .cache\scratch\route-tools-test (git-ignored) and are overwritten by the next run.
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
. (Join-Path $repo 'tools\route\vram.ps1')
. (Join-Path $repo 'tools\route\strips.ps1')
$dir = Join-Path $repo '.cache\scratch\route-tools-test'
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$script:failed = 0; $script:count = 0
function Check([string]$what, [bool]$ok) { $script:count++; if (-not $ok) { $script:failed++; "FAIL: $what" } }

# ---- video memory: a sawtooth climbing 20 MB a second from 900 and dropping back ----
function Saw([int]$n, [int]$offset = 0, [double]$leakPerSample = 0) { [double[]]@(0..($n - 1) | ForEach-Object { 900 + 20 * (($_ + $offset) % 17) + $leakPerSample * $_ }) }
$tol = @{ vramMB = 100.0 }
$base = Get-VramStats (Saw 46 0)
$late = Get-VramStats (Saw 46 9)
$late.peak = $base.peak + 133  # the reported false alarm: the drop came later, the median did not move
$r = Test-Vram $late $base $tol
Check 'sawtooth: a later drop is no alarm' (-not $r.median -and -not $r.peak)
Check 'peak limit is the higher one' ($r.peakLimit -eq 300 -and $r.medianLimit -eq 100)
$r = Test-Vram (Get-VramStats ([double[]](Saw 46 | ForEach-Object { $_ + 150 }))) $base $tol
Check '+150 MB everywhere: median alarm' $r.median
$late.peak = $base.peak + 301
Check 'peak +301: alarm' (Test-Vram $late $base $tol).peak
$s1 = Get-VramStats ([double[]](1..8 | ForEach-Object { 1000 })); $s2 = Get-VramStats ([double[]](1..8 | ForEach-Object { 1150 }))
Check 'short step: no median' ($null -eq $s1.median)
$r = Test-Vram $s2 $s1 $tol
Check 'short step: the old peak limit stands' ($r.peak -and $r.peakLimit -eq 100)
Check 'median limit never above the old one' ((Test-Vram $base $base @{ vramMB = 120.0; vramMedianMB = 500.0 }).medianLimit -eq 120)
Check 'no tolerance: nothing judged' (-not (Test-Vram $s2 $s1 $null).peak)
Check 'steady sawtooth: no growth' ((Get-VramStats (Saw 300)).growth -le $VramGrowthLimit)
Check 'leak of 0.6 MB a sample under the sawtooth is seen' ((Get-VramStats (Saw 300 0 0.6)).growth -gt $VramGrowthLimit)
Check 'a step too short for a trend says so' ($null -eq (Get-VramStats (Saw 60 0 5)).growth)

# the logs: a step's window, and the arrest's last 8 s
@('autopilot: begin race vblank 600', 'autopilot: end race vblank 3600') | Set-Content (Join-Path $dir '1-race-native.log')
$(foreach ($i in 1..80) { "  $i.00s frames 60"; "         video memory $(if ($i -ge 10 -and $i -le 61) { 1000 } else { 5000 }) of 15000 MB budget" }) |
  Set-Content (Join-Path $dir '1-race-nfshp2-autotest-stutter.log')
$v = Get-StepVram $dir 'race'
Check 'only the step''s samples' ($v.peak -eq 1000 -and $v.median -eq 1000 -and $v.n -eq 51)
Check 'step absent: null' ($null -eq (Get-StepVram $dir 'menu'))

# ---- Select Track strips: a 960x540 picture, thumbnail 25 wide at x, the fault is 120 px to the left ----
Add-Type -AssemblyName System.Drawing
function Picture([string]$name, [int]$x, [int]$elsewhere = 0) {
  $b = [Drawing.Bitmap]::new(960, 540)
  $g = [Drawing.Graphics]::FromImage($b)
  $g.Clear([Drawing.Color]::Black)
  foreach ($i in 0..6) { $g.FillRectangle([Drawing.Brushes]::SlateBlue, 437 + 43 * $i, 456, 40, 25) }
  $g.FillRectangle([Drawing.Brushes]::White, $x, 456, 40, 25)
  if ($elsewhere) { $g.FillRectangle([Drawing.Brushes]::Red, 600, 40, 300, 200) }
  $b.Save((Join-Path $dir $name), [Drawing.Imaging.ImageFormat]::Png)
  $g.Dispose(); $b.Dispose()
}
foreach ($n in 'track_a', 'track_b', 'track_c', 'track_set') { Picture "1-race-shot_$n.png" 394 }
Picture '1-race-shot_track_a.png' 394 1  # (the screen changing outside the strip is not the strip's business)
Check 'strips: same strip is ok' ((Get-StripResults $dir @('1-race')).Status -eq 'ok')
Picture '1-race-shot_track_b.png' 274
$r = Get-StripResults $dir @('1-race')
Check 'strips: thumbnail 64 columns left is a fault' ($r.Status -eq 'fault' -and $r.Detail -match 'track_b')
Check 'strips: no captures is missing, not ok' ((Get-StripResults $dir @('2-police')).Status -eq 'missing')

# ---- the scripts read back ----
foreach ($name in '1-race', '2-police') {
  $text = Get-Content (Join-Path $repo "tools\route\$name.txt") -Raw
  Check "${name}: the four captures" (@(($StripEarly + $StripSettled) | Where-Object { $text -notmatch "(?m)^shot $_\r?$" }).Count -eq 0)
  $block = [regex]::Match($text, '(?s)press cross until screen "Select Track"(.*?)press cross until screen "Pre Race Stats"').Groups[1].Value
  # a wait ends at the first refresh (1001/60000 s) at or after its time: together they must take what 'wait until time 2' did
  $ticks = 0; foreach ($m in [regex]::Matches($block, '(?m)^wait until time ([\d.]+)')) { $ticks += [math]::Ceiling([double]::Parse($m.Groups[1].Value, [cultureinfo]::InvariantCulture) * 60000 / 1001) }
  Check "${name}: Select Track still takes $([math]::Ceiling(2 * 60000 / 1001)) refreshes (now $ticks)" ($ticks -eq [math]::Ceiling(2 * 60000 / 1001))
}

"route tools: $($script:count - $script:failed)/$($script:count) checks passed"
exit $(if ($script:failed) { 1 } else { 0 })
