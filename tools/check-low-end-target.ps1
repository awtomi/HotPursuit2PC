<#
.SYNOPSIS
  Warn-only checks for the low-end target (see docs/LOW_END_TARGET_CHECKLIST.md). Never fails.
.DESCRIPTION
  Greps the sources for known blockers of the Celeron B820 target and prints warnings. Exit code is always 0.
  In GitHub Actions the warnings are emitted as ::warning annotations.
.EXAMPLE
  pwsh tools/check-low-end-target.ps1
  pwsh tools/check-low-end-target.ps1 -SelfTest
#>
[CmdletBinding()]
param([string]$Root, [switch]$SelfTest)
$ErrorActionPreference = 'Stop'
if (-not $Root) { $Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path }

function Test-Pattern([string]$Base, [string]$Rel, [string]$Pattern) {
  $p = Join-Path $Base $Rel
  return (Test-Path -LiteralPath $p) -and (Select-String -LiteralPath $p -Pattern $Pattern -Quiet)
}

function Get-LowEndWarnings([string]$Base) {
  $w = New-Object System.Collections.Generic.List[string]
  if (Test-Pattern $Base 'converter/code/code_builder.cpp' '"x86-64(-v[23])?"') {
    $w.Add('hp2code.dll CPU level is a fixed string; it must come from the host CPUID (hp2/cpu_level.h) (converter/code/code_builder.cpp)')
  }
  if (Test-Pattern $Base 'recomp/include/hp2/package.h' 'cpu\s*=\s*"x86-64') {
    $w.Add('package CPU field defaults to a fixed level (recomp/include/hp2/package.h)')
  }
  $cmakes = Get-ChildItem -LiteralPath $Base -Recurse -Filter CMakeLists.txt -File -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName.Substring($Base.Length) -notmatch '^[\\/](\.cache|_to_delete|ROM|build)[\\/]' }
  foreach ($c in $cmakes) {
    if (Select-String -LiteralPath $c.FullName -Pattern '/arch:AVX' -Quiet) {
      $w.Add("/arch:AVX* compile flag found in $($c.FullName.Substring($Base.Length).TrimStart('\','/'))")
    }
  }
  $d3d = Join-Path $Base 'native/src/d3d11_present.cpp'
  if ((Test-Path -LiteralPath $d3d) -and -not (Select-String -LiteralPath $d3d -Pattern 'levels\[\]\s*=\s*\{[^}]*D3D_FEATURE_LEVEL_10_' -Quiet)) {
    $w.Add('feature level list has no FL10.x entry; a FL10.1 GPU falls to the software renderer (native/src/d3d11_present.cpp)')
  }
  $src = Join-Path $Base 'native/src'
  if (Test-Path -LiteralPath $src) {
    $gate = Get-ChildItem -LiteralPath $src -Recurse -File -Include *.cpp,*.h -ErrorAction SilentlyContinue |
      Select-String -Pattern 'cpulevel::HostCanRun' -List
    if (-not $gate) { $w.Add('no CPU level gate (cpulevel::HostCanRun, hp2/cpu_level.h) in native/src') }
  }
  return ,$w
}

function Write-Warnings($Warnings) {
  foreach ($m in $Warnings) {
    if ($env:GITHUB_ACTIONS) { Write-Host "::warning title=Low-end target::$m" } else { Write-Host "WARN: $m" }
  }
  Write-Host "low-end target checks: $($Warnings.Count) warning(s) (warn-only, never fails)."
}

if ($SelfTest) {
  $fx = Join-Path $Root '.cache/scratch/lowend-selftest'
  foreach ($d in 'converter/code', 'recomp/include/hp2', 'native/src') { New-Item -ItemType Directory -Force (Join-Path $fx $d) | Out-Null }
  Set-Content (Join-Path $fx 'converter/code/code_builder.cpp') 'constexpr const char* kCpuLevel = "x86-64-v3";'
  Set-Content (Join-Path $fx 'recomp/include/hp2/package.h') 'std::string cpu = "x86-64-v3";'
  Set-Content (Join-Path $fx 'CMakeLists.txt') 'target_compile_options(x PRIVATE /arch:AVX2)'
  Set-Content (Join-Path $fx 'native/src/d3d11_present.cpp') 'const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};'
  Set-Content (Join-Path $fx 'native/src/main.cpp') 'int main() {}'
  $bad = (Get-LowEndWarnings $fx).Count
  Set-Content (Join-Path $fx 'converter/code/code_builder.cpp') 'const char* CpuLevel() { return cpulevel::LevelName(cpulevel::HostLevel()); }'
  Set-Content (Join-Path $fx 'recomp/include/hp2/package.h') 'std::string cpu = cpulevel::LevelName(cpulevel::HostLevel());'
  Set-Content (Join-Path $fx 'CMakeLists.txt') 'project(x)'
  Set-Content (Join-Path $fx 'native/src/d3d11_present.cpp') 'const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};'
  Set-Content (Join-Path $fx 'native/src/main.cpp') 'if (!cpulevel::HostCanRun(host, pkg)) return 7;'
  $good = (Get-LowEndWarnings $fx).Count
  if ($bad -eq 5 -and $good -eq 0) { Write-Host "SELFTEST OK (bad=$bad good=$good)"; exit 0 }
  Write-Host "SELFTEST FAILED (bad=$bad expected 5, good=$good expected 0)"; exit 1
}

Write-Warnings (Get-LowEndWarnings $Root)
exit 0
