<#
.SYNOPSIS
  Convert the 4xNomos8kSC .pth (PyTorch) into the ncnn pair the launcher uses (4xNomos8kSC-x4.param / .bin).

.DESCRIPTION
  Steps: verify the .pth SHA-256 against the known reference, load it with spandrel and torch.jit.trace it with a fixed
  1x3x64x64 input (tools/convert_pth_to_ncnn.py), run pnnx (fp16 weights, like the pinned pair), rename the result to
  4xNomos8kSC-x4.param/.bin in OutDir and print sizes + SHA-256 next to the pinned values.

  NOTHING is installed or downloaded. You need, already installed by you:
    * Python 3 with torch and spandrel   (pytorch.org ; pypi.org/project/spandrel)
    * the pnnx executable                (github.com/pnnx/pnnx releases, or the one built with Tencent/ncnn)
  Writes only inside OutDir (pnnx intermediates go to OutDir\.pnnx-work; delete that folder yourself when done).
  The .pth is only read, never modified.

.PARAMETER Pth     the model file (4xNomos8kSC.pth)
.PARAMETER OutDir  destination folder (created when missing)
.PARAMETER Python  python executable (default: python from PATH)
.PARAMETER Pnnx    pnnx executable (default: pnnx from PATH)

.NOTES
  Exit codes:
    0  ok, outputs identical to the pinned pair
    10 ok, outputs differ from the pinned pair (normal across pnnx/torch versions; launcher accepts them)
    11 conversion done but the .pth is NOT the known reference file (warning; the launcher refuses such files)
    1  bad arguments            2  .pth not found / unreadable
    3  python not found         4  torch or spandrel missing
    5  pnnx not found           6  load/trace failed
    7  pnnx failed or produced no usable files
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string]$Pth,
  [Parameter(Mandatory)] [string]$OutDir,
  [string]$Python = '',
  [string]$Pnnx = ''
)
$ErrorActionPreference = 'Stop'

$RefPthSha = '07a7ccd6443d012d528999cd77e40c7d265aaf1f656c499b37936e49603a0b1d'
$RefPthSize = 67010245
$Pinned = @{
  '4xNomos8kSC-x4.param' = @{ Size = 102765;   Sha = '3203034dfbcb3f1b26b7766598f2c78b809bea4e27c150f93dff66d841c29974' }
  '4xNomos8kSC-x4.bin'   = @{ Size = 33424520; Sha = 'a6a3eab6a7854104caca349596171d06ad49585c49a19cf0e5f10d73e98ea5f9' }
}

function Fail([int]$code, [string]$msg) { [Console]::Error.WriteLine("ERROR: $msg"); exit $code }
function Resolve-Exe([string]$given, [string]$name) {
  if ($given) { if (Test-Path -LiteralPath $given -PathType Leaf) { return (Resolve-Path -LiteralPath $given).Path } else { return $null } }
  $c = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
  if ($c) { return $c.Source } else { return $null }
}

if (-not (Test-Path -LiteralPath $Pth -PathType Leaf)) { Fail 2 "the .pth was not found: $Pth" }
$Pth = (Resolve-Path -LiteralPath $Pth).Path

$py = Resolve-Exe $Python 'python'
if (-not $py) {
  Fail 3 "python was not found. Install Python 3 yourself (python.org), then torch (pytorch.org) and spandrel (pip install spandrel), or pass -Python <path>."
}
$pn = Resolve-Exe $Pnnx 'pnnx'
if (-not $pn) {
  Fail 5 "pnnx was not found. Get the pnnx executable yourself (github.com/pnnx/pnnx releases or the ncnn project), then pass -Pnnx <path> or put it on PATH."
}
$script = Join-Path $PSScriptRoot 'convert_pth_to_ncnn.py'
& $py -I $script --check
if ($LASTEXITCODE -ne 0) { Fail 4 "this python cannot import torch and spandrel ($py). Install them yourself (pytorch.org, pypi.org/project/spandrel)." }

# 1. Reference check of the source (a different file is only a warning here; the launcher is stricter).
$pthSha = (Get-FileHash -LiteralPath $Pth -Algorithm SHA256).Hash.ToLowerInvariant()
$pthKnown = ($pthSha -eq $RefPthSha)
if (-not $pthKnown) {
  Write-Warning "the .pth SHA-256 ($pthSha) is not the known reference ($RefPthSha); continuing."
}

# 2. Work folder inside OutDir only.
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path -LiteralPath $OutDir).Path
$work = Join-Path $OutDir '.pnnx-work'
New-Item -ItemType Directory -Force -Path $work | Out-Null
$ts = Join-Path $work 'model.pt'

& $py -I $script --pth $Pth --out $ts
$rc = $LASTEXITCODE
if ($rc -ne 0) { Fail ($(if ($rc -in 2, 4, 6) { $rc } else { 6 })) "spandrel load / torch.jit.trace failed (python exit $rc)." }

# 3. pnnx (cwd = work folder: it writes its intermediates next to its working directory).
Push-Location $work
try { & $pn $ts 'inputshape=[1,3,64,64]' 'fp16=1' 'device=cpu' | Out-Host; $prc = $LASTEXITCODE } finally { Pop-Location }
$srcParam = Join-Path $work 'model.ncnn.param'
$srcBin = Join-Path $work 'model.ncnn.bin'
if ($prc -ne 0 -or -not (Test-Path -LiteralPath $srcParam) -or -not (Test-Path -LiteralPath $srcBin)) {
  Fail 7 "pnnx failed (exit $prc) or did not produce model.ncnn.param/.bin in $work."
}
if ((Get-Item -LiteralPath $srcBin).Length -lt 1MB) { Fail 7 "the produced .bin is implausibly small." }
if ((Get-Content -LiteralPath $srcParam -TotalCount 1) -ne '7767517') { Fail 7 "the produced .param does not start with 7767517." }

# 4. Rename into place and compare with the pinned values.
$names = @{ 'model.ncnn.param' = '4xNomos8kSC-x4.param'; 'model.ncnn.bin' = '4xNomos8kSC-x4.bin' }
$identical = $true
foreach ($k in $names.Keys) {
  $dst = Join-Path $OutDir $names[$k]
  Copy-Item -LiteralPath (Join-Path $work $k) -Destination $dst -Force
  $f = Get-Item -LiteralPath $dst
  $sha = (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash.ToLowerInvariant()
  $p = $Pinned[$names[$k]]
  $same = ($sha -eq $p.Sha -and $f.Length -eq $p.Size)
  if (-not $same) { $identical = $false }
  '{0}  {1} bytes (pinned {2})  sha256 {3}  {4}' -f $names[$k], $f.Length, $p.Size, $sha, $(if ($same) { 'IDENTICAL to pinned' } else { 'differs from pinned' })
}
"Intermediates are in $work (safe to delete)."
if (-not $pthKnown) { exit 11 }
if ($identical) { exit 0 } else { exit 10 }
