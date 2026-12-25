<#
.SYNOPSIS
  The report table for live timed runs of two builds (old, new), from their run folders. No game is run.
.DESCRIPTION
  A run folder holds native.log, frametimes.csv and nfshp2-autotest-stutter.log, or a route run's <script>-<file> copies
  (tools/route-test.ps1). The window runs from 'autopilot: begin <From>' to 'autopilot: end <To>'. A frame over 33 ms in the
  30 refreshes after 'begin race' is the autopilot's own: listed apart, left out of every number.
  Exit code: 0 every pass mark met; 2 no verdict (no -Pass given); 3 a mark failed; 4 could not compare. 1 means the script
  itself failed to start. Details: docs/route-test.md.
.PARAMETER Old, New   run folders of each build (an array, or one comma-separated string)
.PARAMETER From, To   autopilot step names of the window (default race .. finish)
.PARAMETER Script     which start of a route run (default 1-race)
.PARAMETER SlowMs     frames over this are listed with their time after 'begin race'
.PARAMETER Pass       marks, comma-separated: <column><=<limit>. Columns over20 over33 over50 p99 max gpu. The limit is a number,
                      'old' (the old runs' median), 'old+n' or 'old-n'. A mark holds for every new run; 'median:<column>...'
                      judges the new runs' median instead.
.EXAMPLE
  pwsh tools/compare-runs.ps1 -Old runs\O1,runs\O2 -New runs\N1,runs\N2 -Pass "over33<=0,median:p99<=17,median:gpu<=old+0.5"
#>
param(
  [string[]]$Old = @(),
  [string[]]$New = @(),
  [string]$From = 'race',
  [string]$To = 'finish',
  [string]$Script = '1-race',
  [double]$SlowMs = 33,
  [string[]]$Pass = @()
)
$ErrorActionPreference = 'Stop'
[cultureinfo]::CurrentCulture = [cultureinfo]::InvariantCulture
$unknown = $args
$columns = 'over20', 'over33', 'over50', 'p99', 'max', 'gpu'

function Stop-Unusable([string]$why) { "RESULT: could not compare: $why"; exit 4 }

function Read-Run([string]$dir) {
  if (-not (Test-Path -LiteralPath $dir -PathType Container)) { throw "no run folder '$dir'" }
  $dir = (Resolve-Path -LiteralPath $dir).Path
  $prefix = if (Test-Path -LiteralPath (Join-Path $dir 'frametimes.csv')) { '' } else { "$Script-" }
  $path = @{}
  foreach ($f in 'native.log', 'frametimes.csv', 'nfshp2-autotest-stutter.log') {
    $path[$f] = Join-Path $dir "$prefix$f"
    if (-not (Test-Path -LiteralPath $path[$f])) { throw "no $prefix$f in $dir" }
  }
  $name = Split-Path -Leaf $dir

  $begin = $null; $end = $null; $raceBegin = $null
  foreach ($line in [IO.File]::ReadLines($path['native.log'])) {
    if ($line -match '^autopilot: (begin|end) (\S+) vblank (\d+)') {
      $what, $step, $v = $Matches[1], $Matches[2], [long]$Matches[3]
      if ($what -eq 'begin' -and $step -eq $From) { $begin = $v }
      if ($what -eq 'begin' -and $step -eq 'race') { $raceBegin = $v }
      if ($what -eq 'end' -and $step -eq $To) { $end = $v }
    } elseif ($line -match '^autopilot: FAIL') { throw "${name}: $line" }
  }
  if ($null -eq $begin -or $null -eq $end -or $end -le $begin) { throw "${name}: no window 'begin $From' .. 'end $To' in the log" }
  $zero = if ($null -ne $raceBegin) { $raceBegin } else { $begin }

  $header = $null
  $ms = [Collections.Generic.List[double]]::new(); $slow = @(); $own = @(); $last = 0
  foreach ($line in [IO.File]::ReadLines($path['frametimes.csv'])) {
    $c = $line.Split(',')
    if ($null -eq $header) {
      $header = @{}; for ($i = 0; $i -lt $c.Length; ++$i) { $header[$c[$i]] = $i }
      foreach ($need in 'vblank', 'frame_ms', 'present_ms') { if (-not $header.ContainsKey($need)) { throw "${name}: frametimes.csv has no column $need" } }
      continue
    }
    if ($c.Length -lt $header.Count) { continue }  # a last line cut off
    $v = [long]$c[$header.vblank]; $last = $v
    if ($v -le $begin -or $v -gt $end) { continue }
    $t = [double]$c[$header.frame_ms]
    if ($null -ne $raceBegin -and $v -gt $raceBegin -and $v -le $raceBegin + 30 -and $t -gt 33) { $own += $t; continue }
    $ms.Add($t)
    if ($t -gt $SlowMs) { $slow += [pscustomobject]@{ At = ($v - $zero) * 1001 / 60000; Ms = $t; Present = [double]$c[$header.present_ms] } }
  }
  if (-not $ms.Count) { throw "${name}: no frame times in the window" }
  if ($last -lt $end) { throw "${name}: frametimes.csv ends at refresh $last, the window at $end" }

  $gpu = [Collections.Generic.List[double]]::new()
  foreach ($line in [IO.File]::ReadLines($path['nfshp2-autotest-stutter.log'])) {
    if ($line -match '^\s*([\d.]+)s frames .*?GPU frame ([\d.]+)') {
      $v = [double]$Matches[1] * 60000 / 1001
      if ($v -gt $begin -and $v -le $end) { $gpu.Add([double]$Matches[2]) }
    }
  }
  $sorted = $ms.ToArray(); [Array]::Sort($sorted)
  [pscustomobject]@{
    name = $name; frames = $sorted.Count
    over20 = @($sorted | Where-Object { $_ -gt 20 }).Count
    over33 = @($sorted | Where-Object { $_ -gt 33 }).Count
    over50 = @($sorted | Where-Object { $_ -gt 50 }).Count
    p99 = $sorted[[math]::Max(0, [int][math]::Floor($sorted.Count * 0.99) - 1)]
    max = $sorted[-1]
    gpu = if ($gpu.Count) { ($gpu | Measure-Object -Average).Average } else { $null }
    own = $own; slow = $slow
  }
}

function Get-Median($values) {
  $s = @($values | Sort-Object)
  if (-not $s.Count) { return $null }
  ($s[[int][math]::Floor(($s.Count - 1) / 2)] + $s[[int][math]::Floor($s.Count / 2)]) / 2
}
function Format-Value($column, $v) {
  if ($null -eq $v) { return '-' }
  if ($column -like 'over*') { '{0:0.#}' -f $v } elseif ($column -eq 'max') { '{0:0.0}' -f $v } else { '{0:0.00}' -f $v }
}
function Format-Range($column, $runs) {
  $v = @($runs | ForEach-Object { $_.$column } | Where-Object { $null -ne $_ })
  if (-not $v.Count) { return '-' }
  $x = $v | Measure-Object -Minimum -Maximum
  "$(Format-Value $column (Get-Median $v)) ($(Format-Value $column $x.Minimum)-$(Format-Value $column $x.Maximum))"
}

try {
  if ($unknown.Count) { Stop-Unusable "unknown argument(s): $unknown (give the folders of one build comma-separated)" }
  $oldDirs = @($Old | ForEach-Object { $_ -split ',' } | ForEach-Object Trim | Where-Object { $_ })
  $newDirs = @($New | ForEach-Object { $_ -split ',' } | ForEach-Object Trim | Where-Object { $_ })
  if (-not $oldDirs.Count -or -not $newDirs.Count) { Stop-Unusable 'give run folders for both -Old and -New' }
  $marks = @(foreach ($m in $Pass | ForEach-Object { $_ -split ',' } | ForEach-Object { $_ -replace '\s', '' } | Where-Object { $_ }) {
      if ($m -notmatch "^(median:)?($($columns -join '|'))<=(?:(old)([+-]\d+(\.\d+)?)?|(\d+(\.\d+)?))$") { throw "bad pass mark '$m'" }
      [pscustomobject]@{ Text = $m; Median = [bool]$Matches[1]; Column = $Matches[2]; FromOld = [bool]$Matches[3]
        Add = if ($Matches[4]) { [double]$Matches[4] } else { 0 }; Number = if ($Matches[6]) { [double]$Matches[6] } else { $null } }
    })
  $olds = @($oldDirs | ForEach-Object { Read-Run $_ })
  $news = @($newDirs | ForEach-Object { Read-Run $_ })

  "window: begin $From .. end $To; p99, max and counts in ms of frame time; GPU ms = mean of the per-second 'GPU frame'"
  '| run | frames | >20 | >33 | >50 | p99 ms | max ms | GPU ms | autopilot frame |'
  '|---|---|---|---|---|---|---|---|---|'
  foreach ($r in $olds + $news) {
    $cells = foreach ($c in $columns) { Format-Value $c $r.$c }
    $own = if ($r.own.Count) { ($r.own | ForEach-Object { '{0:0.0}' -f $_ }) -join ' ' } else { '-' }
    "| $($r.name) | $($r.frames) | $($cells -join ' | ') | $own |"
  }
  ''
  '| median (range) | n | >20 | >33 | >50 | p99 ms | max ms | GPU ms |'
  '|---|---|---|---|---|---|---|---|'
  foreach ($g in @(@('old', $olds), @('new', $news))) {
    $cells = foreach ($c in $columns) { Format-Range $c $g[1] }
    "| $($g[0]) | $($g[1].Count) | $($cells -join ' | ') |"
  }
  ''
  "frames over $SlowMs ms (seconds after begin race: ms, of which Present)"
  foreach ($r in $olds + $news) {
    $list = @($r.slow | Select-Object -First 30 | ForEach-Object { '{0:0.0} s: {1:0.0} ({2:0.0})' -f $_.At, $_.Ms, $_.Present }) -join '; '
    if ($r.slow.Count -gt 30) { $list += "; and $($r.slow.Count - 30) more" }
    "$($r.name): $(if ($r.slow.Count) { $list } else { 'none' })"
  }
  # runs of one script are about as long as each other
  $typical = Get-Median ($olds + $news).frames
  foreach ($r in $olds + $news) { if ([math]::Abs($r.frames - $typical) -gt 0.1 * $typical) { "note: $($r.name) has $($r.frames) frames, the median run $typical" } }
  ''
  if (-not $marks.Count) { 'RESULT: no verdict (no -Pass marks given)'; exit 2 }
  $failed = 0
  foreach ($m in $marks) {
    $limit = $m.Number
    if ($m.FromOld) {
      if (@($olds | Where-Object { $null -eq $_.($m.Column) }).Count) { Stop-Unusable "an old run has no $($m.Column) value" }
      $limit = (Get-Median $olds.($m.Column)) + $m.Add
    }
    if (@($news | Where-Object { $null -eq $_.($m.Column) }).Count) { Stop-Unusable "a new run has no $($m.Column) value" }
    if ($m.Median) {
      $v = Get-Median $news.($m.Column)
      $bad = @(if ($v -gt $limit) { "median $(Format-Value $m.Column $v)" })
    } else {
      $bad = @($news | Where-Object { $_.($m.Column) -gt $limit } | ForEach-Object { "$($_.name) $(Format-Value $m.Column $_.($m.Column))" })
    }
    if ($bad.Count) { ++$failed; "FAIL $($m.Text) (limit $(Format-Value $m.Column $limit)): $($bad -join ', ')" }
    else { "pass $($m.Text) (limit $(Format-Value $m.Column $limit))" }
  }
  if ($failed) { "RESULT: $failed mark(s) failed"; exit 3 }
  'RESULT: pass'; exit 0
} catch { Stop-Unusable "$($_.Exception.Message) (line $($_.InvocationInfo.ScriptLineNumber))" }
