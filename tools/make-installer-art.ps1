<#
.SYNOPSIS
  Generates the installer wizard images (installer\art\*.bmp, 24-bit) in the launcher's look: steel blue/grey,
  amber accent, angled translucent panels, Bahnschrift headings. Original art only: shapes, stripes and the text
  "HP2 PC"; no game logo, screenshot or trademark.
.DESCRIPTION
  Also writes hp2.ico (fallback app icon, committed). Output: wizard-banner.bmp (164x314), wizard-banner-2x.bmp (328x628), wizard-small.bmp (55x55), wizard-small-2x.bmp (110x110).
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

# --- hp2.ico: repo-safe fallback application icon (setup icon) --------------------------------------------------------------
# Original art: steel shield badge, amber chevrons (the launcher's own mark, see MakeIcon in launcher\src\main.cpp) and a checkered
# strip. No game logo, no publisher mark, no text. Sizes 16,20,24,32,40,48,64 as 32-bit DIB entries, 256 as a PNG entry.
function Draw-Icon([int]$n) {
  $bmp = New-Object System.Drawing.Bitmap $n, $n, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'HighQuality'
  $k = [single]($n / 32.0); $g.ScaleTransform($k, $k)
  $shield = New-Object System.Drawing.Drawing2D.GraphicsPath
  $shield.AddLine(4, 3, 28, 3); $shield.AddLine(28, 3, 28, 16)
  $shield.AddBezier(28, 16, 28, 23, 22, 27.5, 16, 30); $shield.AddBezier(16, 30, 10, 27.5, 4, 23, 4, 16)
  $shield.CloseFigure()
  $bg = New-Object System.Drawing.Drawing2D.LinearGradientBrush (New-Object System.Drawing.PointF 4, 3), (New-Object System.Drawing.PointF 28, 30), (C 255 '6A7884'), (C 255 '131B23')
  $g.FillPath($bg, $shield)
  if ($n -ge 32) {  # checkered strip, clipped to the shield
    $g.SetClip($shield)
    $dark = New-Object System.Drawing.SolidBrush (C 255 '05080B'); $light = New-Object System.Drawing.SolidBrush (C 255 'E6EAEE')
    for ($r = 0; $r -lt 2; $r++) { for ($c = 0; $c -lt 6; $c++) {
      $br = if ((($r + $c) % 2) -eq 0) { $light } else { $dark }
      $g.FillRectangle($br, (4 + 4 * $c), (21 + 2 * $r), 4, 2) } }
    $g.ResetClip()
  }
  # amber chevrons (same geometry as Chevrons(): w = .42h, t = .22h, two of them, fading)
  $h = 12.0; $w = $h * 0.42; $t = $h * 0.22
  for ($i = 0; $i -lt 2; $i++) {
    $ox = 8.5 + $i * ($w + $t * 0.35); $y = 5.5
    $br = New-Object System.Drawing.SolidBrush (C ([int](255 - 90 * $i)) 'E47C08')
    Poly $g $br @($ox, $y, ($ox + $w), ($y + $h / 2), $ox, ($y + $h), ($ox + $t), ($y + $h), ($ox + $w + $t), ($y + $h / 2), ($ox + $t), $y)
  }
  $pen = New-Object System.Drawing.Pen (C 255 'FF9A2A'), ([single]1.2); $pen.LineJoin = 'Round'
  $g.DrawPath($pen, $shield)
  $g.Dispose()
  return $bmp
}

function Icon-Entry([System.Drawing.Bitmap]$bmp, [bool]$png) {
  $n = $bmp.Width
  if ($png) { $ms = New-Object System.IO.MemoryStream; $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png); return , $ms.ToArray() }
  $ms = New-Object System.IO.MemoryStream; $bw = New-Object System.IO.BinaryWriter $ms
  $bw.Write([uint32]40); $bw.Write([int32]$n); $bw.Write([int32](2 * $n)); $bw.Write([uint16]1); $bw.Write([uint16]32)
  $bw.Write([uint32]0); $bw.Write([uint32]($n * $n * 4)); $bw.Write([int32]0); $bw.Write([int32]0); $bw.Write([uint32]0); $bw.Write([uint32]0)
  for ($y = $n - 1; $y -ge 0; $y--) { for ($x = 0; $x -lt $n; $x++) {
    $p = $bmp.GetPixel($x, $y); $bw.Write([byte]$p.B); $bw.Write([byte]$p.G); $bw.Write([byte]$p.R); $bw.Write([byte]$p.A) } }
  $mask = New-Object byte[] ((([int][Math]::Ceiling($n / 32.0)) * 4) * $n)  # 1-bpp AND mask, all 0 (alpha rules)
  $bw.Write($mask); $bw.Flush(); return , $ms.ToArray()
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$blobs = foreach ($n in $sizes) { $b = Draw-Icon $n; $e = Icon-Entry $b ($n -eq 256); $b.Dispose(); , $e }
$ico = New-Object System.IO.MemoryStream; $w = New-Object System.IO.BinaryWriter $ico
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count)
$off = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
  $n = $sizes[$i]; $d = if ($n -ge 256) { 0 } else { $n }
  $w.Write([byte]$d); $w.Write([byte]$d); $w.Write([byte]0); $w.Write([byte]0); $w.Write([uint16]1); $w.Write([uint16]32)
  $w.Write([uint32]$blobs[$i].Length); $w.Write([uint32]$off); $off += $blobs[$i].Length
}
foreach ($b in $blobs) { $w.Write($b) }
$w.Flush()
$icoPath = Join-Path $OutDir 'hp2.ico'
[System.IO.File]::WriteAllBytes($icoPath, $ico.ToArray())
Write-Host ("{0}  {1} bytes ({2} sizes)" -f $icoPath, (Get-Item -LiteralPath $icoPath).Length, $sizes.Count)
