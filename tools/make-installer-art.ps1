<#
.SYNOPSIS
  Generates the installer wizard images (installer\art\*.bmp, 24-bit) in the launcher's look: steel blue/grey,
  amber accent, angled translucent panels, Bahnschrift headings. Original art only: shapes, stripes and the text
  "HP2 PC"; no game logo, screenshot or trademark.
.DESCRIPTION
  Output: wizard-banner.bmp (164x314), wizard-banner-2x.bmp (328x628), wizard-small.bmp (55x55), wizard-small-2x.bmp (110x110).
  The 2x banner is about 600 KB and is not committed (.gitignore); tools\package-release.ps1 -Installer runs this script first.
.EXAMPLE
  pwsh tools/make-installer-art.ps1
#>
[CmdletBinding()]
param([string]$OutDir = (Join-Path (Split-Path -Parent $PSScriptRoot) 'installer\art'))
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

function C([int]$a, [string]$hex) {
  $v = [Convert]::ToInt32($hex, 16)
  [System.Drawing.Color]::FromArgb($a, ($v -shr 16) -band 255, ($v -shr 8) -band 255, $v -band 255)
}
$ink = '0D0F12'; $steel = '2E3943'; $steelHi = '6F8CA3'; $amber = 'FF9A1F'; $amberHi = 'FFD66E'

function FontFamilyOrFallback {
  foreach ($n in 'Bahnschrift', 'Segoe UI', 'Arial') {
    try { $f = New-Object System.Drawing.FontFamily $n; return $f } catch { }
  }
}
$family = FontFamilyOrFallback

function Poly($g, $brush, [double[]]$pts) {
  $p = for ($i = 0; $i -lt $pts.Length; $i += 2) { New-Object System.Drawing.PointF ([single]$pts[$i]), ([single]$pts[$i + 1]) }
  $g.FillPolygon($brush, [System.Drawing.PointF[]]$p)
}

function Save($bmp, $name) {
  $path = Join-Path $OutDir $name
  $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Bmp)
  $bmp.Dispose()
  Write-Host ("{0}  {1} bytes" -f $path, (Get-Item -LiteralPath $path).Length)
}

function NewCanvas([int]$w, [int]$h) {
  $bmp = New-Object System.Drawing.Bitmap $w, $h, ([System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
  $bmp.SetResolution(96, 96)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.SmoothingMode = 'AntiAlias'; $g.TextRenderingHint = 'AntiAliasGridFit'
  return @($bmp, $g)
}

function Banner([int]$s, [string]$name) {
  $w = 164 * $s; $h = 314 * $s
  $bmp, $g = NewCanvas $w $h
  $bg = New-Object System.Drawing.Drawing2D.LinearGradientBrush (New-Object System.Drawing.Rectangle 0, 0, $w, $h), (C 255 '1B232B'), (C 255 $ink), 90
  $g.FillRectangle($bg, 0, 0, $w, $h)
  # angled translucent steel panels
  $b1 = New-Object System.Drawing.SolidBrush (C 90 $steel)
  $b2 = New-Object System.Drawing.SolidBrush (C 70 $steelHi)
  Poly $g $b1 @((-10 * $s), (40 * $s), (130 * $s), (0), (170 * $s), (0), (30 * $s), (120 * $s))
  Poly $g $b2 @((60 * $s), (110 * $s), (175 * $s), (60 * $s), (175 * $s), (150 * $s), (60 * $s), (200 * $s))
  Poly $g $b1 @((-10 * $s), (170 * $s), (110 * $s), (140 * $s), (110 * $s), (230 * $s), (-10 * $s), (260 * $s))
  # amber racing stripes at the bottom
  $a1 = New-Object System.Drawing.SolidBrush (C 255 $amber)
  $a2 = New-Object System.Drawing.SolidBrush (C 200 $amberHi)
  Poly $g $a1 @((0), (290 * $s), (110 * $s), (250 * $s), (130 * $s), (250 * $s), (0), (300 * $s))
  Poly $g $a2 @((0), (300 * $s), (130 * $s), (250 * $s), (140 * $s), (250 * $s), (0), (306 * $s))
  Poly $g $a1 @((0), (308 * $s), (150 * $s), (250 * $s), (164 * $s), (250 * $s), (164 * $s), (262 * $s), (0), (314 * $s))
  # title
  $fHead = New-Object System.Drawing.Font $family, ([single](44 * $s)), ([System.Drawing.FontStyle]::Bold), ([System.Drawing.GraphicsUnit]::Pixel)
  $fSub = New-Object System.Drawing.Font $family, ([single](14 * $s)), ([System.Drawing.FontStyle]::Bold), ([System.Drawing.GraphicsUnit]::Pixel)
  $white = New-Object System.Drawing.SolidBrush (C 255 'F2F5F7')
  $g.DrawString('HP2', $fHead, $white, (10 * $s), (20 * $s))
  $g.DrawString('PC', $fHead, $a1, (10 * $s), (62 * $s))
  $g.DrawString('SETUP', $fSub, (New-Object System.Drawing.SolidBrush (C 255 $steelHi)), (14 * $s), (118 * $s))
  $g.Dispose()
  Save $bmp $name
}

function Small([int]$s, [string]$name) {
  $w = 55 * $s
  $bmp, $g = NewCanvas $w $w
  $g.Clear((C 255 $ink))
  Poly $g (New-Object System.Drawing.SolidBrush (C 255 $steel)) @((0), (0), ($w), (0), ($w), (14 * $s), (0), (30 * $s))
  Poly $g (New-Object System.Drawing.SolidBrush (C 255 $amber)) @((0), (40 * $s), ($w), (22 * $s), ($w), (30 * $s), (0), (48 * $s))
  $f = New-Object System.Drawing.Font $family, ([single](17 * $s)), ([System.Drawing.FontStyle]::Bold), ([System.Drawing.GraphicsUnit]::Pixel)
  $g.DrawString('HP2', $f, (New-Object System.Drawing.SolidBrush (C 255 'F2F5F7')), (6 * $s), (2 * $s))
  $g.Dispose()
  Save $bmp $name
}

Banner 1 'wizard-banner.bmp'
Banner 2 'wizard-banner-2x.bmp'
Small 1 'wizard-small.bmp'
Small 2 'wizard-small-2x.bmp'
