<#
.SYNOPSIS
  Release guard: fails when anything made from the player's disc (the launcher's local "branding" artwork) or a stray icon
  would ship. Used by tools/package-release.ps1; also runnable on its own.
.DESCRIPTION
  The launcher keeps artwork read from the player's OWN disc under <data root>\branding\ (title-logo.png, hero.png, manifest.txt).
  None of it may be in a release. A staged package, an installer source folder or any list of relative file names is refused when it has
    - a directory named "branding" (any depth, any case);
    - a file named title-logo.png or hero.png (any depth);
    - a dumped or upscaled game texture (<16 hex>-<w>x<h>.png/.dds/.bmp), a "textures" folder, or a texture pack archive: by its name,
      or a .zip that holds such a texture;
    - an *.ico file other than installer/art/hp2.ico (the committed, hand-made app icon).
  Get-BrandingViolations is pure (relative names in, offending names out); Test-BrandingTree reads a folder and throws on a violation.
  -SelfTest builds throwaway trees under .cache\scratch\branding\<pid>\ (never the system temp) and checks both outcomes.
.EXAMPLE
  pwsh tools/check-release-branding.ps1 -Path .cache\dist\HotPursuit2PC-v0.5.0-win64
  pwsh tools/check-release-branding.ps1 -Path installer -Root .      # names are checked relative to -Root (installer/art/hp2.ico is allowed)
  pwsh tools/check-release-branding.ps1 -SelfTest
#>
[CmdletBinding()]
param(
  [string[]]$Path,
  [string]$Root,
  [switch]$SelfTest
)
$ErrorActionPreference = 'Stop'

# A texture the game dumped or a pack made from one: <16 hex hash>-<width>x<height>[...].png
function Test-TextureName { param([string]$Leaf) return $Leaf -match '^[0-9a-f]{16}-\d+x\d+.*\.(png|dds|bmp)$' }

# Relative names (forward or back slashes) -> the ones that must not ship.
function Get-BrandingViolations {
  param([string[]]$RelativePaths, [string[]]$AllowedIco = @('installer/art/hp2.ico'))
  $allowed = $AllowedIco | ForEach-Object { $_.Replace('\', '/').ToLowerInvariant() }
  foreach ($raw in $RelativePaths) {
    if (-not $raw) { continue }
    $rel = $raw.Replace('\', '/').Trim('/')
    $parts = $rel.Split('/')
    $leaf = $parts[-1].ToLowerInvariant()
    $dirs = if ($parts.Count -gt 1) { $parts[0..($parts.Count - 2)] } else { @() }
    if ($parts | Where-Object { $_.ToLowerInvariant() -eq 'branding' }) { $rel; continue }   # a folder named branding (or a file of that name)
    if ($leaf -eq 'title-logo.png' -or $leaf -eq 'hero.png') { $rel; continue }
    if (Test-TextureName $leaf) { $rel; continue }
    if ($parts | Where-Object { $_ -ieq 'textures' }) { $rel; continue }
    if ($leaf -match 'textures?.*\.(zip|7z|rar)$') { $rel; continue }
    if ($leaf.EndsWith('.ico') -and ($allowed -notcontains $rel.ToLowerInvariant())) { $rel; continue }
  }
}

# Scans a folder (files and folders, recursively); names are made relative to -Root (default: the folder itself).
function Test-BrandingTree {
  param([Parameter(Mandatory)][string]$Folder, [string]$Root)
  if (-not $Root) { $Root = $Folder }
  $rootFull = [System.IO.Path]::GetFullPath($Root).TrimEnd('\') + '\'
  $names = Get-ChildItem -LiteralPath $Folder -Recurse -Force | ForEach-Object {
    $full = [System.IO.Path]::GetFullPath($_.FullName)
    if ($full.StartsWith($rootFull, [System.StringComparison]::OrdinalIgnoreCase)) { $full.Substring($rootFull.Length) } else { $_.Name }
  }
  $bad = @(Get-BrandingViolations -RelativePaths $names)
  # a renamed texture pack: look inside every zip
  Add-Type -AssemblyName System.IO.Compression.FileSystem
  foreach ($z in Get-ChildItem -LiteralPath $Folder -Recurse -Force -File -Filter *.zip) {
    $a = [System.IO.Compression.ZipFile]::OpenRead($z.FullName)
    try { if ($a.Entries | Where-Object { Test-TextureName $_.Name } | Select-Object -First 1) { $bad += "$($z.Name) (holds game textures)" } }
    finally { $a.Dispose() }
  }
  if ($bad.Count) {
    $bad | ForEach-Object { Write-Host "Not allowed in a release (disc-derived artwork or stray icon): $_" -ForegroundColor Red }
    throw "Release guard: $($bad.Count) item(s) of the launcher's local branding artwork or unexpected icons are in '$Folder'. Nothing made from the player's disc may ship."
  }
}

function Invoke-BrandingGuardSelfTest {
  $repo = Split-Path -Parent $PSScriptRoot
  $base = Join-Path $repo ".cache\scratch\branding\guard-$PID"
  New-Item -ItemType Directory -Force -Path $base | Out-Null
  $state = @{ fail = 0 }
  $expect = {
    param([string]$what, [bool]$shouldThrow, [scriptblock]$act)
    $threw = $false
    try { & $act } catch { $threw = $true }
    if ($threw -ne $shouldThrow) { Write-Host "SELFTEST FAIL: $what (threw=$threw, expected $shouldThrow)" -ForegroundColor Red; $state.fail++ }
    else { Write-Host "ok: $what" }
  }
  $mk = { param($dir, [string[]]$files) foreach ($f in $files) { $p = Join-Path $dir $f; New-Item -ItemType Directory -Force -Path (Split-Path $p) | Out-Null; Set-Content -LiteralPath $p -Value 'x' } }
  & $mk "$base\clean" @('HotPursuit2Launcher.exe', 'README.txt', 'docs\logo.png')
  & $mk "$base\dir" @('HotPursuit2Launcher.exe', 'Branding\manifest.txt')
  & $mk "$base\logo" @('a\b\TITLE-LOGO.PNG')
  & $mk "$base\hero" @('hero.png')
  & $mk "$base\ico" @('app.ico')
  & $mk "$base\inst" @('installer\art\hp2.ico', 'installer\hp2.iss')
  & $mk "$base\inst2" @('installer\art\hp2.ico', 'installer\art\other.ico')
  & $mk "$base\tex" @('a\0123456789ABCDEF-64x32.png')
  & $mk "$base\texdir" @('textures\replace\readme.txt')
  & $mk "$base\texzip" @('HP2 best textures.zip')
  & $mk "$base\zipped-src" @('0123456789ABCDEF-64x32.png')
  New-Item -ItemType Directory -Force -Path "$base\zipped" | Out-Null
  Compress-Archive -Force -Path "$base\zipped-src\*" -DestinationPath "$base\zipped\extra.zip"
  & $expect 'a dumped texture is refused' $true { Test-BrandingTree -Folder "$base\tex" }
  & $expect 'a textures folder is refused' $true { Test-BrandingTree -Folder "$base\texdir" }
  & $expect 'a texture pack archive is refused by name' $true { Test-BrandingTree -Folder "$base\texzip" }
  & $expect 'a zip holding textures is refused' $true { Test-BrandingTree -Folder "$base\zipped" }
  & $expect 'a clean package passes' $false { Test-BrandingTree -Folder "$base\clean" }
  & $expect 'a branding folder is refused' $true { Test-BrandingTree -Folder "$base\dir" }
  & $expect 'title-logo.png is refused at any depth and case' $true { Test-BrandingTree -Folder "$base\logo" }
  & $expect 'hero.png is refused' $true { Test-BrandingTree -Folder "$base\hero" }
  & $expect 'a stray .ico is refused' $true { Test-BrandingTree -Folder "$base\ico" }
  & $expect 'installer/art/hp2.ico alone is allowed (relative to the repo root)' $false { Test-BrandingTree -Folder "$base\inst\installer" -Root "$base\inst" }
  & $expect 'another .ico next to it is refused' $true { Test-BrandingTree -Folder "$base\inst2\installer" -Root "$base\inst2" }
  $viol = @(Get-BrandingViolations -RelativePaths @('a/branding/x.png', 'installer\art\hp2.ico', 'b/c.ICO', 'ok/hero.png.txt', 'title-logo.png'))
  if ($viol.Count -ne 3) { Write-Host "SELFTEST FAIL: file-list check returned $($viol.Count) violation(s), expected 3: $($viol -join ', ')" -ForegroundColor Red; $state.fail++ } else { Write-Host 'ok: a plain file list' }
  # (the scratch folder is left in .cache\scratch, which is ignored; nothing is deleted)
  if ($state.fail) { throw "check-release-branding self-test: $($state.fail) failure(s)." }
  Write-Host 'check-release-branding self-test passed.'
}

if ($MyInvocation.InvocationName -ne '.') {
  if ($SelfTest) { Invoke-BrandingGuardSelfTest }
  elseif ($Path) { foreach ($p in $Path) { Test-BrandingTree -Folder $p -Root $Root }; Write-Host 'Release guard: no branding artwork or stray icons.' }
  else { throw 'Give -Path <folder> (and optionally -Root) or -SelfTest.' }
}
