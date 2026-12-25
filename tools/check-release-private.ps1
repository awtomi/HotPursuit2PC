<#
.SYNOPSIS
  Release guard: fails when a file that would ship holds something of the PC or person that built it.
.DESCRIPTION
  Looked for: the repository's folder, the main checkout's folder (when packaging from a worktree), the user profile folder,
  the user name as a path part, the computer name, the git e-mail address, any free-mail or GitHub no-reply address, and a
  folder in front of nfshp2.pdb. Every name is read from the environment and git when the guard runs; none is written here.
  Each file is read as single bytes, as UTF-8 and as UTF-16 (both alignments). The GitHub account name of a no-reply git
  address is only reported, not refused. Text inside a compressed file (the body of setup.exe) cannot be seen: check the
  files that go into it.
  Used by tools/package-release.ps1. -SelfTest works in memory with made-up names.
.EXAMPLE
  pwsh tools/check-release-private.ps1 -ScanPath .cache\dist\HotPursuit2PC-v0.6.0-win64
  pwsh tools/check-release-private.ps1 -SelfTest
#>
[CmdletBinding()]
param(
  [string[]]$ScanPath,
  [switch]$SelfTest
)
$ErrorActionPreference = 'Stop'

# The strings to look for. Block = $false: reported only.
function New-PrivateNeedles {
  param([string[]]$Folders, [string[]]$UserNames, [string]$ComputerName, [string]$Email)
  foreach ($f in $Folders | Where-Object { $_ } | Select-Object -Unique) {
    $b = $f.TrimEnd('\', '/').Replace('/', '\')
    foreach ($v in @($b, $b.Replace('\', '/'), $b.Replace('\', '\\')) | Select-Object -Unique) {
      [pscustomobject]@{ Text = $v; What = 'a folder of this PC'; Block = $true }
    }
  }
  foreach ($n in $UserNames | Where-Object { $_ -and $_.Length -ge 2 } | Select-Object -Unique) {
    foreach ($v in "\$n\", "/$n/", "Users\$n", "Users/$n", "Users\\$n") { [pscustomobject]@{ Text = $v; What = 'the user name in a path'; Block = $true } }
  }
  if ($ComputerName -and $ComputerName.Length -ge 6) { [pscustomobject]@{ Text = $ComputerName; What = 'the computer name'; Block = $true } }
  if ($Email) {
    [pscustomobject]@{ Text = $Email; What = 'the git e-mail address'; Block = $true }
    if ($Email -match '^(?:\d+\+)?([^@+]+)@users\.noreply\.github\.com$') {
      [pscustomobject]@{ Text = "github.com/$($Matches[1])/"; What = 'the git account in a web address'; Block = $false }
    }
  }
}

function Get-LocalNeedles {
  param([Parameter(Mandatory)][string]$Repo)
  $common = & git -C $Repo rev-parse --path-format=absolute --git-common-dir
  if ($LASTEXITCODE -ne 0 -or -not $common) { throw 'Release guard: git did not say where the main checkout is.' }
  New-PrivateNeedles -Folders $Repo, (Split-Path -Parent $common), $env:USERPROFILE `
    -UserNames $env:USERNAME, (& git -C $Repo config user.name) -ComputerName $env:COMPUTERNAME -Email (& git -C $Repo config user.email)
}

# Bytes in, the findings out.
function Find-PrivateText {
  param([Parameter(Mandatory)][AllowEmptyCollection()][byte[]]$Bytes, [object[]]$Needles)
  $views = @(
    [Text.Encoding]::Latin1.GetString($Bytes),
    [Text.Encoding]::UTF8.GetString($Bytes),
    [Text.Encoding]::Unicode.GetString($Bytes),
    $(if ($Bytes.Length -gt 1) { [Text.Encoding]::Unicode.GetString($Bytes, 1, $Bytes.Length - 1) } else { '' })
  )
  $mail = '(?i)[a-z0-9._%+-]{1,64}@(?:(?:gmail|hotmail|outlook|yahoo|live|icloud|protonmail|proton)\.[a-z]{2,3}|users\.noreply\.github\.com)'
  $found = [ordered]@{}
  foreach ($v in $views) {
    foreach ($n in $Needles) {
      if ($v.IndexOf($n.Text, [StringComparison]::OrdinalIgnoreCase) -ge 0) { $found["$($n.What)|$($n.Block)"] = [pscustomobject]@{ What = $n.What; Block = $n.Block } }
    }
    if ($v -match $mail) { $found['mail'] = [pscustomobject]@{ What = 'a personal e-mail address'; Block = $true } }
    if ($v -match '(?i)[\\/]nfshp2\.pdb') { $found['pdb'] = [pscustomobject]@{ What = 'a folder in front of nfshp2.pdb'; Block = $true } }
  }
  $found.Values
}

# Files and folders (recursive). Throws when anything must not ship.
function Test-PrivateFiles {
  param([Parameter(Mandatory)][string[]]$Items, [Parameter(Mandatory)][object[]]$Needles)
  $bad = 0
  foreach ($file in $Items | ForEach-Object { Get-ChildItem -LiteralPath $_ -Recurse -File }) {
    foreach ($hit in Find-PrivateText -Bytes ([IO.File]::ReadAllBytes($file.FullName)) -Needles $Needles) {
      if ($hit.Block) { Write-Host "Release guard: $($file.Name) holds $($hit.What)." -ForegroundColor Red; $bad++ }
      else { Write-Warning "$($file.Name) holds $($hit.What)." }
    }
  }
  if ($bad) { throw "Release guard: $bad finding(s) of private text; nothing may be published from these files." }
}

function Invoke-PrivateGuardSelfTest {
  $needles = @(New-PrivateNeedles -Folders 'X:\made up\repo', 'C:\Users\Zoë Example' -UserNames 'quill' -ComputerName 'MADEUP-PC' -Email '1+nobody-here@users.noreply.github.com')
  $u8 = [Text.Encoding]::UTF8; $u16 = [Text.Encoding]::Unicode
  $cases = @(
    @('clean text passes', $u8.GetBytes('see https://github.com/someone/quillfeather and nfshp2.pdb'), $false),
    @('a path as single bytes', $u8.GetBytes('x X:\made up\repo\a.cpp'), $true),
    @('a path with forward slashes', $u8.GetBytes('x:/MADE UP/repo/a'), $true),
    @('a path in UTF-16', $u16.GetBytes('X:\made up\repo'), $true),
    @('a path in UTF-16 at an odd offset', [byte[]](@(1) + $u16.GetBytes('X:\made up\repo')), $true),
    @('an accented path in UTF-8', $u8.GetBytes('C:\Users\Zoë Example\x'), $true),
    @('the user name as a path part', $u8.GetBytes('D:\other\quill\file'), $true),
    @('the computer name', $u8.GetBytes('host madeup-pc'), $true),
    @('a free-mail address', $u8.GetBytes('write to made.up@gmail.com'), $true),
    @('a folder before the .pdb', $u8.GetBytes('E:\b\nfshp2.pdb'), $true),
    @('the account in a web address is only reported', $u8.GetBytes('https://github.com/nobody-here/x'), $false)
  )
  $fail = 0
  foreach ($c in $cases) {
    $blocked = [bool]@(Find-PrivateText -Bytes $c[1] -Needles $needles | Where-Object Block).Count
    if ($blocked -ne $c[2]) { Write-Host "SELFTEST FAIL: $($c[0])" -ForegroundColor Red; $fail++ } else { Write-Host "ok: $($c[0])" }
  }
  if ($fail) { throw "check-release-private self-test: $fail failure(s)." }
  Write-Host 'check-release-private self-test passed.'
}

if ($MyInvocation.InvocationName -ne '.') {
  if ($SelfTest) { Invoke-PrivateGuardSelfTest }
  elseif ($ScanPath) { Test-PrivateFiles -Items $ScanPath -Needles (Get-LocalNeedles -Repo (Split-Path -Parent $PSScriptRoot)); Write-Host 'Release guard: no private text found.' }
  else { throw 'Give -ScanPath <file or folder> or -SelfTest.' }
}
