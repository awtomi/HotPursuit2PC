# Video memory of a route step, from the run's stored logs (tools/route-test.ps1; self-test tests/tools/test-route-tools.ps1).
# The stutter log's figure is a sawtooth (climbs, then drops 300 to 400 MB when the driver releases memory), so the highest
# sample depends on when the drop comes. Judged: the median of the steady part, the peak with a higher limit, and steady growth.

$VramWarmup = 5         # samples (about seconds) left out at the start of a long step
$VramMinSteady = 20     # fewer samples than this in a step: no median (the peak keeps its old limit)
$VramMinTrend = 120     # fewer steady samples than this: no growth check (in the route: only 'finish' is that long)
$VramMedianFloor = 100  # MB
$VramPeakFloor = 300    # MB: the sawtooth's own depth; only for steps whose median is judged too
$VramGrowthLimit = 100  # MB from the first third of a step to the last, rising through the middle one
$VramScripts = @{ menu = '1-race'; dust = '1-race'; race = '1-race'; pause = '1-race'; finish = '1-race'; save = '1-race'
  chase = '2-police'; arrest = '2-police'; load = '3-load' }

function Get-VramMedian([double[]]$values) {
  $s = [double[]]$values.Clone(); [Array]::Sort($s)
  $s[[math]::Max(0, [math]::Ceiling(0.5 * $s.Count) - 1)]
}

# $values: one step's samples in time order. median and growth are $null when the step is too short for them.
function Get-VramStats([double[]]$values) {
  if (-not $values -or -not $values.Count) { return $null }
  $r = @{ n = $values.Count; peak = ($values | Measure-Object -Maximum).Maximum; median = $null; growth = $null }
  if ($values.Count -ge $VramMinSteady) {
    $steady = [double[]]$values[$VramWarmup..($values.Count - 1)]
    $r.median = Get-VramMedian $steady
    if ($steady.Count -ge $VramMinTrend) {
      $k = [math]::Floor($steady.Count / 3)
      $a = Get-VramMedian $steady[0..($k - 1)]
      $b = Get-VramMedian $steady[$k..(2 * $k - 1)]
      $c = Get-VramMedian $steady[($steady.Count - $k)..($steady.Count - 1)]
      $r.growth = if ($a -lt $b -and $b -lt $c) { $c - $a } else { 0 }
    }
  }
  $r
}

# The step's statistics from a run folder, or $null (no logs, step not in them). The window is the one route-test.ps1 uses.
function Get-StepVram([string]$dir, [string]$step) {
  $tag = $VramScripts[$step]
  $log = Join-Path $dir "$tag-native.log"; $stutter = Join-Path $dir "$tag-nfshp2-autotest-stutter.log"
  if (-not (Test-Path -LiteralPath $log) -or -not (Test-Path -LiteralPath $stutter)) { return $null }
  $from = $null; $to = $null
  foreach ($line in [IO.File]::ReadLines((Resolve-Path -LiteralPath $log).Path)) {
    if ($line -match "^autopilot: (begin|end) $step vblank (\d+)") { if ($Matches[1] -eq 'begin') { $from = [double]$Matches[2] } else { $to = [double]$Matches[2] } }
  }
  if ($null -eq $from -or $null -eq $to) { return $null }
  if ($step -eq 'arrest' -and $to - 480 -gt $from) { $from = $to - 480 }
  $t0 = $from * 1001 / 60000; $t1 = $to * 1001 / 60000 + 1
  $second = 0.0
  $values = [Collections.Generic.List[double]]::new()
  foreach ($line in [IO.File]::ReadLines((Resolve-Path -LiteralPath $stutter).Path)) {
    if ($line -match '^\s*([\d.]+)s frames ') { $second = [double]$Matches[1] }
    elseif ($line -match 'video memory (\d+) of ' -and $second -ge $t0 -and $second -le $t1) { $values.Add([double]$Matches[1]) }
  }
  Get-VramStats $values.ToArray()
}

# Worse than the baseline by more than the limit? $tol: the step's tolerances (or $null: nothing is judged).
function Test-Vram($now, $base, $tol) {
  $r = @{ median = $false; peak = $false; medianLimit = $null; peakLimit = $null }
  if (-not $now -or -not $base -or -not $tol -or $null -eq $tol['vramMB']) { return $r }
  $r.peakLimit = $tol['vramMB']
  if ($null -ne $now.median -and $null -ne $base.median) {
    # never looser than the limit the step had before
    $limit = if ($null -ne $tol['vramMedianMB']) { $tol['vramMedianMB'] } else { $VramMedianFloor }
    $r.medianLimit = [math]::Min([double]$limit, [double]$tol['vramMB'])
    $r.peakLimit = [math]::Max([double]$VramPeakFloor, [double]$tol['vramMB'])
    $r.median = ($now.median - $base.median) -gt $r.medianLimit
  }
  $r.peak = ($now.peak - $base.peak) -gt $r.peakLimit
  $r
}
