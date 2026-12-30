<#
.SYNOPSIS
  Release guard: the version asked for, the sources and the built launcher must be the same build. Used by
  tools/package-release.ps1 before the build and on the built launcher.
.DESCRIPTION
  launcher\nightly.txt makes a nightly: the launcher then shows v<version>-nightly.<N> and compares itself as older than the
  release. A final version packaged while that file is there would call itself a nightly, and offer itself as an update for ever.
    - a release (0.6.2) needs: project(VERSION) 0.6.2 and no launcher\nightly.txt;
    - a nightly (0.6.2-nightly.3) needs: project(VERSION) 0.6.2 and launcher\nightly.txt holding 3;
    - the launcher's own version text must agree (a -NoBuild package can hold an earlier build).
  Nothing is changed or moved: it throws and says what to do. -SelfTest checks the rules on made-up input.
.EXAMPLE
  pwsh tools/check-release-version.ps1 -SelfTest
#>
[CmdletBinding()]
param([switch]$SelfTest)

# Pure: what is wrong with packaging $Version from sources with this project version and nightly.txt text ($null: no file). '' when fine.
function Get-ReleaseVersionProblem([string]$Version, [string]$ProjectVersion, $Nightly) {
  if ($Version -notmatch '^(\d+\.\d+\.\d+)(?:-nightly\.(\d+))?$') { return "'$Version' is neither a release (0.6.2) nor a nightly (0.6.2-nightly.3)." }
  $base = $Matches[1]; $n = $Matches[2]
  if ($base -ne $ProjectVersion) { return "Version $Version was asked for, but project(VERSION) in CMakeLists.txt is $ProjectVersion." }
  if (-not $n) {
    if ($null -ne $Nightly) { return "launcher\nightly.txt is there: the launcher of release $Version would call itself $Version-nightly.$("$Nightly".Trim()). Package a release from a commit without that file." }
    return ''
  }
  if ($null -eq $Nightly) { return "launcher\nightly.txt is missing: the launcher of $Version would call itself the release $base." }
  if ("$Nightly".Trim() -ne $n) { return "launcher\nightly.txt says $("$Nightly".Trim()), but $Version was asked for." }
  return ''
}

# Pure: the same for the bytes of the built launcher (its version is a UTF-16 text).
function Get-LauncherVersionProblem([string]$Version, [byte[]]$Exe) {
  $text = [Text.Encoding]::Unicode.GetString($Exe)
  $nightlies = @([regex]::Matches($text, '\d+\.\d+\.\d+-nightly\.\d+') | ForEach-Object Value | Sort-Object -Unique)
  if ($Version -match '-nightly\.') {
    if ($nightlies.Count -ne 1 -or $nightlies[0] -ne $Version) { return "The built launcher is not $Version (it says: $(if ($nightlies) { $nightlies -join ', ' } else { 'a release' })). Build it again." }
  } elseif ($nightlies) { return "The built launcher calls itself $($nightlies -join ', '), not the release $Version. Build it again without launcher\nightly.txt." }
  elseif (-not $text.Contains("`0$Version`0")) { return "The built launcher is not version $Version. Build it again." }
  return ''
}

function Test-ReleaseVersion([string]$Version, [string]$Repo) {
  if ((Get-Content -Raw -LiteralPath (Join-Path $Repo 'CMakeLists.txt')) -notmatch '(?m)^\s*VERSION (\d+\.\d+\.\d+)') { throw 'Release guard: no project version in CMakeLists.txt.' }
  $project = $Matches[1]
  $file = Join-Path $Repo 'launcher\nightly.txt'
  $nightly = if (Test-Path -LiteralPath $file) { "$(Get-Content -LiteralPath $file -TotalCount 1)" } else { $null }
  $problem = Get-ReleaseVersionProblem $Version $project $nightly
  if ($problem) { throw "Release guard: $problem" }
}

function Test-LauncherVersion([string]$Version, [string]$Launcher) {
  $problem = Get-LauncherVersionProblem $Version ([IO.File]::ReadAllBytes($Launcher))
  if ($problem) { throw "Release guard: $problem" }
}

function Invoke-ReleaseVersionSelfTest {
  $exe = { param($v) , [Text.Encoding]::Unicode.GetBytes("MZ`0some text`0$v`0more") }
  $cases = @(
    @('a release without nightly.txt', $false, (Get-ReleaseVersionProblem '0.6.2' '0.6.2' $null)),
    @('a release while nightly.txt exists', $true, (Get-ReleaseVersionProblem '0.6.2' '0.6.2' '3')),
    @('a release while nightly.txt is empty', $true, (Get-ReleaseVersionProblem '0.6.2' '0.6.2' '')),
    @('another project version', $true, (Get-ReleaseVersionProblem '0.6.2' '0.6.1' $null)),
    @('a nightly with its number', $false, (Get-ReleaseVersionProblem '0.6.2-nightly.3' '0.6.2' "3 ")),
    @('a nightly with another number', $true, (Get-ReleaseVersionProblem '0.6.2-nightly.4' '0.6.2' '3')),
    @('a nightly without nightly.txt', $true, (Get-ReleaseVersionProblem '0.6.2-nightly.3' '0.6.2' $null)),
    @('not a version', $true, (Get-ReleaseVersionProblem 'v0.6.2' '0.6.2' $null)),
    @('the launcher of the release', $false, (Get-LauncherVersionProblem '0.6.2' (& $exe '0.6.2'))),
    @('a nightly launcher in a release', $true, (Get-LauncherVersionProblem '0.6.2' (& $exe '0.6.2-nightly.3'))),
    @('an earlier launcher in a release', $true, (Get-LauncherVersionProblem '0.6.2' (& $exe '0.6.1'))),
    @('the launcher of the nightly', $false, (Get-LauncherVersionProblem '0.6.2-nightly.3' (& $exe '0.6.2-nightly.3'))),
    @('an earlier nightly launcher', $true, (Get-LauncherVersionProblem '0.6.2-nightly.3' (& $exe '0.6.2-nightly.2'))),
    @('a release launcher in a nightly', $true, (Get-LauncherVersionProblem '0.6.2-nightly.3' (& $exe '0.6.2')))
  )
  $fail = 0
  foreach ($c in $cases) {
    if ([bool]$c[2] -ne $c[1]) { Write-Host "SELFTEST FAIL: $($c[0]) (refused=$([bool]$c[2]), expected $($c[1])) $($c[2])" -ForegroundColor Red; ++$fail } else { Write-Host "ok: $($c[0])" }
  }
  if ($fail) { throw "check-release-version self-test: $fail failure(s)." }
  Write-Host 'check-release-version self-test passed.'
}

if ($MyInvocation.InvocationName -ne '.') {
  if ($SelfTest) { Invoke-ReleaseVersionSelfTest } else { throw 'Give -SelfTest; tools/package-release.ps1 runs the checks.' }
}
