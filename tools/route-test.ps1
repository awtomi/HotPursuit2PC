<#
.SYNOPSIS
  One fixed route through the native game, driven by the test-only autopilot (ADR 0049), with one result file per step and a
  comparison with the last accepted run. Details: docs/route-test.md.
.DESCRIPTION
  Three starts on one new, isolated data folder: race (menu, dust, race on track 11, pause and resume, finish, save), police
  (chase, arrest) and load (the save is read back). 8x, 60 FPS, real time, automatic resolution off, HD textures on, a 1080p
  computer monitor (test-env.ps1), never the TV. About 14 to 19 minutes. TEMP and TMP of the started processes are in .cache.
  Results: .cache\route\<date time>_<commit>\ (git-ignored): <step>.json, summary.json, the logs, frame times and pictures.
  Exit code: 0 every step passed and nothing is worse than the accepted run beyond the tolerance; 1 otherwise. A replay that
  did not pass ends with its own code instead: 20 mismatch, 21 refused (also: hp2code.dll older than recomp\, or the exe not
  built from this tree), 22 ended early, 23 nothing compared; a recording that was not written ends with 24.
.PARAMETER NoBuild    use the autotest exe already in .cache\native
.PARAMETER Accept     make this run (or -Run) the one later runs are compared with; only a run with every step passed
.PARAMETER Run        do not run the game: compare an earlier run folder (name under .cache\route, or a path)
.PARAMETER Reparse    do not run: work out the results of an earlier run again from its logs (after this file changed)
.PARAMETER Against    compare with this run folder instead of the accepted one
.PARAMETER Calibrate  do not run: from the named runs of one build, print each number's range and write tools\route-tolerances.json
.PARAMETER Textures   the HD texture pack folder
.PARAMETER Record     the live run also records each start's input and RAM hashes into this folder (ADR 0050); no .hp2rec in it yet
.PARAMETER Replay     drive from the recordings in this folder instead of the autopilot; every state check must be equal
.PARAMETER Require    with -Replay: all (default) = state and RAM hash equal (a recording without one is refused); state = state alone
.EXAMPLE
  pwsh tools/route-test.ps1
  pwsh tools/route-test.ps1 -Run "2026-12-24 030000_5ba4487" -Accept
#>
[CmdletBinding()]
param(
  [switch]$NoBuild,
  [switch]$Accept,
  [string]$Run = '',
  [string]$Reparse = '',
  [string]$Against = '',
  [string[]]$Calibrate = @(),
  [string]$Record = '',
  [string]$Replay = '',
  [ValidateSet('all', 'state')][string]$Require = 'all',
  [string]$Textures = '.cache\finalcheck\textures',
  [string]$Display = $(if ($env:HP2_TEST_DISPLAY) { $env:HP2_TEST_DISPLAY } else { 'VG259QM5A' })
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$routeRoot = Join-Path $repo '.cache\route'
$tolFile = Join-Path $PSScriptRoot 'route-tolerances.json'
$acceptedFile = Join-Path $routeRoot 'accepted.txt'
$steps = @('menu', 'dust', 'race', 'pause', 'finish', 'save', 'chase', 'arrest', 'load')
$metrics = @('median', 'p99', 'max', 'over20', 'over33', 'vramMB')
# smallest difference that counts, whatever the measured range
$floors = @{ median = 0.3; p99 = 1.5; max = 20.0; over20 = 5; over33 = 3; vramMB = 100 }
New-Item -ItemType Directory -Force -Path $routeRoot | Out-Null
. (Join-Path $PSScriptRoot 'route\vram.ps1')
. (Join-Path $PSScriptRoot 'route\strips.ps1')
$knownFile = Join-Path $PSScriptRoot 'route\known-faults.json'

function Resolve-RunDir([string]$name) {
  $p = if (Test-Path -LiteralPath $name) { $name } else { Join-Path $routeRoot $name }
  if (-not (Test-Path -LiteralPath (Join-Path $p 'summary.json'))) { throw "no route run at '$name'" }
  (Resolve-Path -LiteralPath $p).Path
}
function Read-Summary([string]$dir) { Get-Content (Join-Path $dir 'summary.json') -Raw | ConvertFrom-Json -AsHashtable }

function Get-Ranges($summaries) {
  foreach ($s in $steps) {
    foreach ($m in $metrics) {
      $v = @($summaries | ForEach-Object { $_.steps[$s][$m] } | Where-Object { $null -ne $_ })
      if (-not $v.Count) { continue }
      $x = $v | Measure-Object -Minimum -Maximum
      [pscustomobject]@{ Step = $s; Metric = $m; Runs = $v.Count; Min = $x.Minimum; Max = $x.Maximum; Range = [math]::Round($x.Maximum - $x.Minimum, 2) }
    }
  }
}

if ($Calibrate.Count) {
  $names = @($Calibrate | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
  if ($names.Count -lt 5) { throw 'calibration needs at least 5 runs' }
  $dirs = @($names | ForEach-Object { Resolve-RunDir $_ })
  $sums = @($dirs | ForEach-Object { Read-Summary $_ })
  if (@($sums | ForEach-Object commit | Sort-Object -Unique).Count -ne 1) { throw 'calibration runs must be of one build' }
  if ($sums | Where-Object { -not $_.passed }) { throw 'calibration runs must have passed' }
  $tol = [ordered]@{}
  $ranges = Get-Ranges $sums
  foreach ($r in $ranges) {
    if (-not $tol.Contains($r.Step)) { $tol[$r.Step] = [ordered]@{} }
    # 1.5 x the measured range: a few runs understate the spread
    # the longest frame is shown but not judged: single stalls of 100 to 500 ms come and go between runs of one build
    if ($r.Metric -eq 'max') { continue }
    $tol[$r.Step][$r.Metric] = [math]::Round([math]::Max($floors[$r.Metric], 1.5 * $r.Range), 2)
  }
  foreach ($s in $steps) {
    $m = @($dirs | ForEach-Object { (Get-StepVram $_ $s).median } | Where-Object { $null -ne $_ })
    if ($m.Count -ne $dirs.Count -or -not $tol.Contains($s) -or -not $tol[$s].Contains('vramMB')) { continue }
    $x = $m | Measure-Object -Minimum -Maximum
    $tol[$s]['vramMedianMB'] = [math]::Min([math]::Max($VramMedianFloor, 1.5 * ($x.Maximum - $x.Minimum)), $tol[$s]['vramMB'])
  }
  [ordered]@{ fromBuild = $sums[0].commit; fromRuns = $names; tolerances = $tol } | ConvertTo-Json -Depth 5 | Set-Content $tolFile -Encoding utf8
  $ranges | Format-Table -AutoSize | Out-String -Width 120
  "tolerances: $tolFile"
  exit 0
}

# ---- comparison -----------------------------------------------------------
function Compare-Runs([string]$dir, [string]$baseDir) {
  $now = Read-Summary $dir
  $base = if ($baseDir) { Read-Summary $baseDir } else { $null }
  $tol = if (Test-Path $tolFile) { (Get-Content $tolFile -Raw | ConvertFrom-Json -AsHashtable).tolerances } else { $null }
  "this run:  $(Split-Path -Leaf $dir)  (commit $($now.commit))"
  "baseline:  $(if ($base) { "$(Split-Path -Leaf $baseDir)  (commit $($base.commit))" } else { 'none accepted yet (-Accept)' })"
  if (-not $tol) { 'no tolerances yet (-Calibrate): differences are shown, none is judged' }
  "value (difference to the baseline); '!' = worse by more than the tolerance; times in ms; max is not judged"
  "video MB: median of the steady part / peak; '-' = step too short for a median"
  '{0,-7} {1,-5} {2,13} {3,15} {4,17} {5,11} {6,11} {7,24}' -f 'step', 'ok', 'median', 'p99', 'max', '>20 ms', '>33 ms', 'video MB med/peak'
  $alarms = 0
  $growing = @()
  foreach ($s in $steps) {
    $a = $now.steps[$s]
    $cells = foreach ($m in $metrics) {
      $v = $a[$m]
      if ($m -eq 'vramMB') {
        $vn = Get-StepVram $dir $s
        $vb = if ($base) { Get-StepVram $baseDir $s } else { $null }
        if ($vn -and $null -ne $vn.growth -and $vn.growth -gt $VramGrowthLimit) { $growing += "video memory grows through step ${s}: +$([int]$vn.growth) MB from its first third to its last"; $alarms++ }
        if ($vn -and (-not $base -or $vb)) {
          $j = Test-Vram $vn $vb $(if ($tol) { $tol[$s] })
          $cell = foreach ($k in 'median', 'peak') {
            if ($null -eq $vn[$k]) { '-'; continue }
            $text = "$([int]$vn[$k])"
            if ($vb -and $null -ne $vb[$k]) { $text += ' ({0:+0;-0;0})' -f ($vn[$k] - $vb[$k]) }
            if ($j[$k]) { $text += '!'; $alarms++ }
            $text
          }
          $cell -join '/'; continue
        }
        # no logs for one side: the peak as stored, judged as before
      }
      if ($null -eq $v) { '-'; continue }
      $text = if ($m -in 'over20', 'over33', 'vramMB') { "$([int]$v)" } else { '{0:0.0}' -f $v }
      $b = if ($base) { $base.steps[$s][$m] } else { $null }
      if ($null -ne $b) {
        $d = $v - $b
        $text += if ($m -in 'over20', 'over33', 'vramMB') { ' ({0:+0;-0;0})' -f $d } else { ' ({0:+0.0;-0.0;0.0})' -f $d }
        if ($tol -and $tol[$s] -and $null -ne $tol[$s][$m] -and $d -gt $tol[$s][$m]) { $text += '!'; $alarms++ }
      }
      $text
    }
    '{0,-7} {1,-5} {2,13} {3,15} {4,17} {5,11} {6,11} {7,24}' -f (@($s, $(if ($a.result -eq 'pass') { 'pass' } else { 'FAIL' })) + $cells)
  }
  foreach ($n in $now.notes) { "note: $n" }
  $growing
  # Select Track strips: inside this run, so the baseline plays no part
  $known = if (Test-Path $knownFile) { Get-Content $knownFile -Raw | ConvertFrom-Json -AsHashtable } else { @{} }
  $knownSeen = 0
  foreach ($r in Get-StripResults $dir) {
    $id = 'select-track-strip'
    if ($r.Status -eq 'missing') {
      if ($now.stripShots) { "FAIL $id ($($r.Tag)): $($r.Detail)"; $alarms++ } else { "$id ($($r.Tag)): NOT CHECKED, $($r.Detail)" }
    } elseif ($r.Status -eq 'fault') {
      if ($known[$id]) { "KNOWN FAULT $id ($($r.Tag)), not a pass: $($r.Detail); $($known[$id])"; $knownSeen++ }
      else { "FAIL $id ($($r.Tag)): $($r.Detail)"; $alarms++ }
    } else {
      "$id ($($r.Tag)): ok, $($r.Detail)$(if ($known[$id]) { '; listed as a known fault but not seen here: once the fix is merged, remove it from tools\route\known-faults.json' })"
    }
  }
  foreach ($s in $steps) { if ($now.steps[$s].result -ne 'pass') { "FAIL $s`: $($now.steps[$s].reason)"; $alarms++ } }
  $also = if ($knownSeen) { "; $knownSeen KNOWN FAULT(S) still failing" } else { '' }
  if ($alarms) { "RESULT: $alarms alarm(s)$also" } else { "RESULT: no alarm$also" }
  $script:alarms = $alarms
}

function Set-Accepted([string]$dir) {
  if (-not (Read-Summary $dir).passed) { throw 'not accepted: a run with a failed step cannot be the baseline' }
  Set-Content $acceptedFile (Split-Path -Leaf $dir)
  "accepted as baseline: $(Split-Path -Leaf $dir)"
}
function Get-Baseline([string]$dir) {
  if ($Against) { return Resolve-RunDir $Against }
  if (-not (Test-Path $acceptedFile)) { return '' }
  $b = Join-Path $routeRoot (Get-Content $acceptedFile -TotalCount 1)
  if ((Test-Path (Join-Path $b 'summary.json')) -and $b -ne $dir) { $b } else { '' }
}

if ($Run) {
  $dir = Resolve-RunDir $Run
  Compare-Runs $dir (Get-Baseline $dir)
  if ($Accept) { Set-Accepted $dir }
  exit $(if ($script:alarms) { 1 } else { 0 })
}

# ---- the run ----------------------------------------------------------------
$tmp = Join-Path $repo '.cache\tmp'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$env:TEMP = $tmp
$env:TMP = $tmp
$textureDir = [IO.Path]::GetFullPath($Textures, $repo)
if (-not (Test-Path (Join-Path $textureDir 'replace'))) { throw "no HD texture pack at $textureDir (the route runs with HD textures on)" }
$exe = Join-Path $repo '.cache\native\nfshp2-autotest.exe'
if (-not $NoBuild -and -not $Reparse) {
  $build = & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'build.ps1') -Preset autotest -NoTest 2>&1
  if ($LASTEXITCODE -ne 0) { $build | Select-String -Pattern 'error|FAILED' | Select-Object -First 15; throw 'build failed' }
  Copy-Item (Join-Path $repo '.cache\build\autotest\native\nfshp2.exe') $exe -Force
}
if (-not (Test-Path $exe)) { throw "not built: $exe (run without -NoBuild)" }
$commit = (& git -C $repo rev-parse --short HEAD).Trim()
if (& git -C $repo status --porcelain --untracked-files=no) { $commit += '-dirty' }
$stamp = Get-Date -Format 'yyyy-MM-dd HHmmss'
if ($Reparse) {
  $dir = Resolve-RunDir $Reparse
  $earlier = Read-Summary $dir
  $commit = $earlier.commit; $stamp = $earlier.date; $dataName = Split-Path -Leaf $earlier.data; $data = $earlier.data
}
if ($Record -and $Replay) { throw '-Record and -Replay cannot be used together' }
if ($Record) {
  $Record = [IO.Path]::GetFullPath($Record, $repo)
  # a start that fails would leave an older recording in place, and a later replay would pass against it
  if (Get-ChildItem -LiteralPath $Record -Filter *.hp2rec -ErrorAction SilentlyContinue) {
    "replay: recording FAILED: $Record already holds recordings, name a new folder (exit 24)"; exit 24
  }
  New-Item -ItemType Directory -Force -Path $Record | Out-Null
}
if ($Replay) {
  $Replay = [IO.Path]::GetFullPath($Replay, $repo)
  . (Join-Path $PSScriptRoot 'test-env.ps1')  # (this script never packages: native-test is called with -NoBuild)
  $stale = Get-StaleCode $repo (Join-Path $repo '.cache\native\hp2code.dll')
  if ($stale) { "replay: FAILED (refused): $stale (exit 21)"; exit 21 }
  foreach ($n in '1-race', '2-police', '3-load') { if (-not (Test-Path (Join-Path $Replay "$n.hp2rec"))) { throw "no recording '$n.hp2rec' in $Replay" } }
}
if (-not $Reparse) {
  $dir = Join-Path $routeRoot "${stamp}_$commit"
  New-Item -ItemType Directory -Force -Path $dir | Out-Null
  $dataName = 'route_' + (Get-Date -Format 'yyyy-MM-dd_HHmmss')
  $data = Join-Path $repo ".cache\test-data\$dataName"
}

# must the Select Track captures be there? A live run of this script's own input takes them; a replay only has the
# captures its recording holds, and -Reparse keeps what the run said.
$stripShots = if ($Reparse) { [bool]$earlier.stripShots } else { -not $Replay }
$notes = [Collections.Generic.List[string]]::new()  # worth reading, not a failure
$script:replayExit = 0  # the first replay verdict that did not pass
$results = [ordered]@{}
foreach ($s in $steps) { $results[$s] = [ordered]@{ step = $s; result = 'fail'; reason = 'not reached'; frames = $null; seconds = $null
    median = $null; p99 = $null; max = $null; over20 = $null; over33 = $null; vramMB = $null; errors = @() } }

function Get-Percentile([double[]]$sorted, [double]$p) { $sorted[[math]::Max(0, [math]::Ceiling($p * $sorted.Count) - 1)] }

# One start of the game. $names: the steps its script has; returns the log's lines.
function Invoke-Session([string]$script, [string[]]$names, [double]$until) {
  Write-Host "start: $script"
  if ($Reparse) {
    $out = Get-Content (Join-Path $dir "$script.out.txt")
    $code = if (($out -join "`n") -match '(?m)^run: .*?  \(exit (-?\d+)') { [int]$Matches[1] } else { -1 }
    $tag = [IO.Path]::GetFileNameWithoutExtension($script)
  } else {
  $h = @{ HP2_AUTOPILOT = (Join-Path $PSScriptRoot "route\$script"); HP2_FPS = '60'; HP2_DYNRES = '0'; HP2_FRAMETIMES = '1'
    HP2_TEX_DIR = $textureDir; HP2_HD_METHOD = 'disc'; HP2_TEX_REPLACE = '1' }
  $recording = "$([IO.Path]::GetFileNameWithoutExtension($script)).hp2rec"
  if ($Record) { $h.HP2_RECORD = Join-Path $Record $recording; $h.HP2_RAMHASH = '1' }  # (without it a replay compares the state alone)
  if ($Replay) { $h.Remove('HP2_AUTOPILOT'); $h.HP2_REPLAY = Join-Path $Replay $recording }
  if ($Replay) { $h.HP2_REPLAY_REQUIRE = $Require }
  $started = Get-Date
  $out = & (Join-Path $PSScriptRoot 'native-test.ps1') -FastBoot -NoBuild -Preset autotest -Turbo 1 -Res 5 -Until $until -Env $h -Autosave `
    -Display $Display -DataDir ".cache\test-data\$dataName" 2>&1 | ForEach-Object { "$_" }
  $out | Set-Content (Join-Path $dir "$script.out.txt")
  $head = $out | Where-Object { $_ -match '^run: (.*?)  \(exit (-?\d+)' } | Select-Object -First 1
  if (-not $head) { throw "no run folder from native-test.ps1: $($out | Select-Object -Last 5)" }
  $null = $head -match '^run: (.*?)  \(exit (-?\d+)'
  $runDir = $Matches[1]; $code = [int]$Matches[2]
  $tag = [IO.Path]::GetFileNameWithoutExtension($script)
  foreach ($f in 'native.log', 'nfshp2-autotest-stutter.log', 'frametimes.csv', 'autopilot-input.csv') {
    if (Test-Path (Join-Path $runDir $f)) { Copy-Item (Join-Path $runDir $f) (Join-Path $dir "$tag-$f") }
  }
  Add-Type -AssemblyName System.Drawing
  foreach ($f in Get-ChildItem $data -Filter 'shot_*.bmp' -ErrorAction SilentlyContinue | Where-Object LastWriteTime -ge $started) {
    $b = [Drawing.Bitmap]::new($f.FullName)
    $s = [Drawing.Bitmap]::new($b, 960, [int]($b.Height * 960 / $b.Width))
    $s.Save((Join-Path $dir "$tag-$($f.BaseName).png"), [Drawing.Imaging.ImageFormat]::Png)
    $s.Dispose(); $b.Dispose()
  }

  }
  $log = @(Get-Content (Join-Path $dir "$tag-native.log"))
  $display = if ($out -match '^display check: OK') { '' } else { 'the window was not on the chosen monitor' }

  # frames: vblank, frame_ms
  $rows = [Collections.Generic.List[double[]]]::new()
  $csv = Join-Path $dir "$tag-frametimes.csv"
  if (Test-Path $csv) { foreach ($line in [IO.File]::ReadLines($csv)) { $c = $line.Split(','); if ($c.Length -gt 6 -and $c[0] -ne 'vblank') { $rows.Add([double[]]@([double]$c[0], [double]$c[5])) } } }
  # video memory: "<second>s frames ..." followed by "video memory N of M MB"
  $vram = [Collections.Generic.List[double[]]]::new()
  $stutter = Join-Path $dir "$tag-nfshp2-autotest-stutter.log"
  if (Test-Path $stutter) {
    $second = 0.0
    foreach ($line in [IO.File]::ReadLines($stutter)) {
      if ($line -match '^\s*([\d.]+)s frames ') { $second = [double]$Matches[1] }
      elseif ($line -match 'video memory (\d+) of ') { $vram.Add([double[]]@($second, [double]$Matches[1])) }
    }
  }

  $errorPattern = '(?i)\berror\b|\bcrash|no native code|exception|device was lost|autopilot: FAIL'
  $open = ''; $begin = @{}; $window = @{}; $loose = @(); $failed = @{}
  foreach ($line in $log) {
    if ($line -match '^autopilot: begin (\S+) vblank (\d+)') { $open = $Matches[1]; $begin[$open] = [double]$Matches[2]; $window[$open] = [Collections.Generic.List[string]]::new() }
    elseif ($line -match '^autopilot: end (\S+) vblank (\d+)(.*)') {
      $n = $Matches[1]; $open = ''; $from = $begin[$n]; $to = [double]$Matches[2]; $extra = $Matches[3].Trim()
      $r = $results[$n]
      if ($null -eq $r) { throw "the script has a step this file does not list: $n" }
      $whole = [math]::Round(($to - $from) * 1001 / 60000, 1)
      # the arrest is timed over its last 8 s: the police's camera (282 refreshes each time seen) and the 3 s the script
      # waits after it. How long they take to get there before that is chance, and with it every count of slow frames.
      if ($n -eq 'arrest' -and $to - 480 -gt $from) { $from = $to - 480; $r.waitedSeconds = [math]::Round($whole - 8, 1) }
      $ms = [double[]]@(foreach ($x in $rows) { if ($x[0] -gt $from -and $x[0] -le $to) { $x[1] } })
      [Array]::Sort($ms)
      $r.seconds = [math]::Round(($to - $from) * 1001 / 60000, 1)
      $r.driver = $extra
      if ($ms.Count) {
        $r.frames = $ms.Count
        $r.median = [math]::Round((Get-Percentile $ms 0.5), 2)
        $r.p99 = [math]::Round((Get-Percentile $ms 0.99), 2)
        $r.max = [math]::Round($ms[-1], 1)
        $r.over20 = @($ms | Where-Object { $_ -gt 20 }).Count
        $r.over33 = @($ms | Where-Object { $_ -gt 33 }).Count
      }
      $t0 = $from * 1001 / 60000; $t1 = $to * 1001 / 60000 + 1
      $v = @(foreach ($x in $vram) { if ($x[0] -ge $t0 -and $x[0] -le $t1) { $x[1] } })
      if ($v.Count) { $r.vramMB = ($v | Measure-Object -Maximum).Maximum }
      if ($ms.Count) { $r.result = 'pass'; $r.reason = '' } else { $r.reason = 'no frame times' }
    }
    elseif ($line -match '^autopilot: FAIL step (\S+?): (.*)') { $failed[$Matches[1]] = $Matches[2] }
    # the road line's build (route_job.h): the refresh and the time, shown with the run
    if ($line -match '^autopilot: route (build|check): ') { $notes.Add("${script}: $line") }
    # the PC's sound output going away is the machine's doing and the runtime reopens it: noted, not a failure
    if ($line -match '^Audio: output closed, the device was lost') { $notes.Add("${script}: $line") }
    elseif ($line -match $errorPattern) { if ($open) { $results[$open].errors += $line } else { $loose += $line } }
    if ($open) { $window[$open].Add($line) }
  }
  $done = [bool]($log -match '^autopilot: done ')
  $differs = if ($Replay -and -not ($log -match '^replay: OK:')) { "the replay did not pass: $($log -match '^replay: FAILED' | Select-Object -Last 1)" } else { '' }
  $said = @($out | Where-Object { $_ -match '^replay: ' })  # native-test's own lines: which builds, then the verdict
  $said | ForEach-Object { Write-Host "$($script): $_" }
  if ($code -ge 20 -and $code -le 24) {  # record / replay codes (native/src/autopilot/replay.h): passed on as this script's exit code
    if (-not $script:replayExit) { $script:replayExit = $code }
    $differs = "$($said | Select-Object -Last 1)"
  }
  foreach ($n in $names) {
    $r = $results[$n]
    if ($failed.ContainsKey($n)) { $r.result = 'fail'; $r.reason = $failed[$n] }
    elseif ($r.result -ne 'pass' -and $begin.ContainsKey($n) -and $r.reason -eq 'not reached') { $r.reason = 'the step did not end' }
    elseif ($r.result -ne 'pass' -and $failed.Count) { $r.reason = "not reached: $(($failed.Values | Select-Object -First 1))" }
    if ($r.errors.Count) { $r.result = 'fail'; $r.reason = "errors in the log: $($r.errors[0])" }
    # problems of the whole start count against every step of it
    foreach ($problem in @($(if ($code -ne 0) { "the game ended with exit code $code" }), $display, $differs, $(if (-not $done -and -not $failed.Count) { 'the script did not finish (see the log)' }), $(if ($loose.Count) { "error in the log outside the steps: $($loose[0])" })) | Where-Object { $_ }) {
      $r.result = 'fail'; $r.reason = $problem
    }
  }
  [pscustomobject]@{ Log = $log; Window = $window }
}

function Set-Fail([string]$step, [string]$reason) { if ($results[$step].result -eq 'pass') { $results[$step].result = 'fail'; $results[$step].reason = $reason } }
function Get-CardHash { $f = Join-Path $data 'saves\mc0\BASLUS-20362HP2\BASLUS-20362HP2'; if (Test-Path $f) { (Get-FileHash $f).Hash } else { '' } }

$one = Invoke-Session '1-race.txt' @('menu', 'dust', 'race', 'pause', 'finish', 'save') 1200
# what each step must show in the log beyond having run to its end
if (-not ($one.Window['pause'] -match '^screen: .*"Pause Menu"')) { Set-Fail 'pause' 'no pause menu' }
if (-not ($one.Log -match '^race: end, track 11, ended on screen "Race Results"')) { Set-Fail 'finish' 'the race did not end on the results' }
if (-not ($one.Window['save'] -match '^save: Write handle \d+, 70880 bytes -> 70880')) { Set-Fail 'save' 'no save was written' }
$saved = Get-CardHash
if (-not $saved) { Set-Fail 'save' 'no save file on the card' }

$two = Invoke-Session '2-police.txt' @('chase', 'arrest') 800
if (-not ($two.Log -match '^race: start, track 11, .*car files read \[[^\]]*(CROWNVIC|COP)')) { Set-Fail 'chase' 'no police car in the race' }
# the race also stops when it is over: an arrest shows no screen
if ($two.Window['arrest'] -match '^screen: ') { Set-Fail 'arrest' 'the race ended, it was not an arrest' }

$before = Get-CardHash
$three = Invoke-Session '3-load.txt' @('load') 300
if (-not $saved) { Set-Fail 'load' 'there was no save to load' }
elseif ((Get-CardHash) -ne $before) { Set-Fail 'load' 'starting and loading changed the card' }
else {
  $check = & (Join-Path $PSScriptRoot 'route\check-progress.ps1') -Card (Join-Path $data 'saves\mc0\BASLUS-20362HP2\BASLUS-20362HP2') -Loaded (Join-Path $data 'loaded.bin') -Fresh (Join-Path $data 'fresh.bin')
  $results['load'].progress = $check.Text
  if (-not $check.Ok) { Set-Fail 'load' $check.Text }
}

$passed = -not ($results.Values | Where-Object { $_.result -ne 'pass' })
foreach ($s in $steps) { $results[$s] | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $dir "$s.json") -Encoding utf8 }
[ordered]@{ commit = $commit; date = $stamp; passed = $passed; data = $data; stripShots = $stripShots; notes = @($notes); steps = $results } | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $dir 'summary.json') -Encoding utf8
Compare-Runs $dir (Get-Baseline $dir)
"results: $dir"
if ($script:replayExit) {
  "$(if ($script:replayExit -eq 24) { 'RECORDING FAILED' } else { 'REPLAY NOT PASSED' }) (exit $($script:replayExit): $(@{ 20 = 'mismatch'; 21 = 'refused'; 22 = 'ended early'; 23 = 'nothing compared'; 24 = 'not recorded' }[$script:replayExit]))"
  exit $script:replayExit
}
if ($Accept) { Set-Accepted $dir }
exit $(if ($script:alarms) { 1 } else { 0 })
