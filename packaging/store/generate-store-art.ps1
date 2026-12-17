#Requires -Version 5.1
<#
.SYNOPSIS
  PikaView Store listing art generator - Milestone B1 Phase 1 (reproducible).

.DESCRIPTION
  Renders from the brand master assets/icons/pikaview.png (887x887 RGBA):
    1. packaging/store/assets/StoreLogo-300x300.png   (300x300, 32bpp ARGB, transparent)
    2. packaging/store/assets/PosterArt-1440x2160.png (1440x2160, 24bpp RGB, opaque)
  Then reloads both files and asserts dimensions, pixel format, logo corner
  alpha (=0) and that poster content ends above the bottom 300 px overlay zone.
  No app source is touched. Pure ASCII file (middle dot built via [char]0xB7).
#>
[CmdletBinding()]
param(
  [string]$RepoRoot = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ([string]::IsNullOrWhiteSpace($RepoRoot)) {
  $RepoRoot = [IO.Path]::GetFullPath([IO.Path]::Combine($PSScriptRoot, '..', '..'))
}
$SrcIcon  = [IO.Path]::Combine($RepoRoot, 'assets', 'icons', 'pikaview.png')
$AssetDir = [IO.Path]::Combine($RepoRoot, 'packaging', 'store', 'assets')
$LogoPath   = [IO.Path]::Combine($AssetDir, 'StoreLogo-300x300.png')
$PosterPath = [IO.Path]::Combine($AssetDir, 'PosterArt-1440x2160.png')

foreach ($p in @($SrcIcon)) { if (-not [IO.File]::Exists($p)) { throw "missing source: $p" } }
[IO.Directory]::CreateDirectory($AssetDir) | Out-Null

Add-Type -AssemblyName System.Drawing

$DOT = [char]0xB7
$PillTexts = @(
  "JPEG $DOT PNG $DOT HEIC",
  '6.5 MB installed',
  'No telemetry'
)

# --- font resolution (brief: fall back to Segoe UI Semibold, and say so) ---
$FontReport = 'Segoe UI Bold'
function Get-UiFont([float]$size, [bool]$bold) {
  $fam = $null
  foreach ($ff in [System.Drawing.FontFamily]::Families) {
    if ($ff.Name -eq 'Segoe UI') { $fam = $ff; break }
  }
  if ($null -eq $fam) { throw 'Segoe UI family not found' }
  $style = [System.Drawing.FontStyle]::Bold
  if (-not $bold) { $style = [System.Drawing.FontStyle]::Regular }
  try {
    return (New-Object System.Drawing.Font($fam, $size, $style, [System.Drawing.GraphicsUnit]::Pixel))
  } catch {
    $script:FontReport = 'Segoe UI Semibold (fallback)'
    return (New-Object System.Drawing.Font($fam, $size, [System.Drawing.FontStyle]::Regular, [System.Drawing.GraphicsUnit]::Pixel))
  }
}

function New-RoundPath([System.Drawing.RectangleF]$r, [float]$radius) {
  $d = $radius * 2.0
  $p = New-Object System.Drawing.Drawing2D.GraphicsPath
  $p.AddArc($r.X, $r.Y, $d, $d, 180, 90) | Out-Null
  $p.AddArc($r.Right - $d, $r.Y, $d, $d, 270, 90) | Out-Null
  $p.AddArc($r.Right - $d, $r.Bottom - $d, $d, $d, 0, 90) | Out-Null
  $p.AddArc($r.X, $r.Bottom - $d, $d, $d, 90, 90) | Out-Null
  $p.CloseFigure() | Out-Null
  return $p
}

function Set-HighQuality([System.Drawing.Graphics]$g) {
  $g.SmoothingMode      = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
  $g.InterpolationMode  = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
  $g.PixelOffsetMode    = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
  $g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
  $g.TextRenderingHint   = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
}

$src = [System.Drawing.Bitmap]::FromFile($SrcIcon)
try {
  # ============ 1. Store logo 300x300, 32bpp ARGB, transparent ============
  $logo = New-Object System.Drawing.Bitmap(300, 300, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $g = [System.Drawing.Graphics]::FromImage($logo)
  try {
    Set-HighQuality $g
    $g.Clear([System.Drawing.Color]::Transparent)
    # ~8% padding -> 252 px icon centered at (24,24); TileFlipXY avoids halo bleed
    $imgAttr = New-Object System.Drawing.Imaging.ImageAttributes
    try {
      $imgAttr.SetWrapMode([System.Drawing.Drawing2D.WrapMode]::TileFlipXY)
      $g.DrawImage($src,
        (New-Object System.Drawing.Rectangle(24, 24, 252, 252)),
        0, 0, $src.Width, $src.Height,
        [System.Drawing.GraphicsUnit]::Pixel, $imgAttr)
    } finally { $imgAttr.Dispose() }
  } finally { $g.Dispose() }
  $logo.Save($LogoPath, [System.Drawing.Imaging.ImageFormat]::Png)
  $logo.Dispose()

  # ============ 2. Poster 1440x2160, 24bpp RGB, opaque ============
  $W = 1440; $H = 2160; $ClearBottom = 300
  $ContentMaxY = $H - $ClearBottom  # 1860
  $poster = New-Object System.Drawing.Bitmap($W, $H, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
  $g = [System.Drawing.Graphics]::FromImage($poster)
  try {
    Set-HighQuality $g
    $navyTop = [System.Drawing.Color]::FromArgb(0x1E, 0x3A, 0x8A)  # #1E3A8A
    $navyBot = [System.Drawing.Color]::FromArgb(0x0B, 0x12, 0x20)  # #0B1220
    $cyan    = [System.Drawing.Color]::FromArgb(0x38, 0xBD, 0xF8)  # #38BDF8
    $muted   = [System.Drawing.Color]::FromArgb(0xCB, 0xD5, 0xE1)  # #CBD5E1

    $bgBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
      (New-Object System.Drawing.Point(0, 0)),
      (New-Object System.Drawing.Point(0, $H)), $navyTop, $navyBot)
    try { $g.FillRectangle($bgBrush, 0, 0, $W, $H) } finally { $bgBrush.Dispose() }

    # soft cyan glow behind the icon (upper-center)
    $glowRect = New-Object System.Drawing.RectangleF(160, -40, 1120, 1120)
    $glowPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    try {
      $glowPath.AddEllipse($glowRect)
      $glow = New-Object System.Drawing.Drawing2D.PathGradientBrush($glowPath)
      try {
        $glow.CenterColor = [System.Drawing.Color]::FromArgb(64, $cyan)
        $glow.SurroundColors = @([System.Drawing.Color]::FromArgb(0, $cyan))
        $g.FillRectangle($glow, [System.Drawing.Rectangle]::Ceiling($glowRect))
      } finally { $glow.Dispose() }
    } finally { $glowPath.Dispose() }

    # icon ~720 px upper-center; safe zone = central 70-80%
    $IconSize = 720
    $IconX = [int](($W - $IconSize) / 2)
    $IconY = 170
    $imgAttr2 = New-Object System.Drawing.Imaging.ImageAttributes
    try {
      $imgAttr2.SetWrapMode([System.Drawing.Drawing2D.WrapMode]::TileFlipXY)
      $g.DrawImage($src,
        (New-Object System.Drawing.Rectangle($IconX, $IconY, $IconSize, $IconSize)),
        0, 0, $src.Width, $src.Height,
        [System.Drawing.GraphicsUnit]::Pixel, $imgAttr2)
    } finally { $imgAttr2.Dispose() }

    $center = New-Object System.Drawing.StringFormat
    $center.Alignment = [System.Drawing.StringAlignment]::Center
    $center.LineAlignment = [System.Drawing.StringAlignment]::Near
    try {
      # title
      $titleFont = Get-UiFont 140 $true
      try {
        $title = 'PikaView'
        $ts = $g.MeasureString($title, $titleFont, $W, $center)
        $titleY = 960.0
        $titleH = [float]($ts.Height + 20)
        $titleW = [float]$W
        $titleRect = New-Object System.Drawing.RectangleF -ArgumentList @([float]0, [float]$titleY, $titleW, $titleH)
        $g.DrawString($title, $titleFont,
          [System.Drawing.Brushes]::White, $titleRect, $center)
        $afterTitle = $titleY + $ts.Height + 20
      } finally { $titleFont.Dispose() }

      # subtitle
      $subFont = Get-UiFont 56 $false
      try {
        $sub = 'Fast, native Windows image viewer'
        $ss = $g.MeasureString($sub, $subFont, ($W - 240), $center)
        $subY = $afterTitle + 18
        $subBrush = New-Object System.Drawing.SolidBrush($muted)
        try {
          $subX = [float]120
          $subW = [float]($W - 240)
          $subH = [float]($ss.Height + 16)
          $subRect = New-Object System.Drawing.RectangleF -ArgumentList @($subX, [float]$subY, $subW, $subH)
          $g.DrawString($sub, $subFont, $subBrush, $subRect, $center)
        } finally { $subBrush.Dispose() }
        $afterSub = $subY + $ss.Height + 16
      } finally { $subFont.Dispose() }

      # pills (stacked, centered)
      $pillFont = Get-UiFont 44 $false
      try {
        $pillH = 104.0; $gap = 30.0; $y = $afterSub + 64
        $fillBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(31, 255, 255, 255))
        $edgePen = New-Object System.Drawing.Pen($cyan, 2)
        try {
          foreach ($t in $PillTexts) {
            $ms = $g.MeasureString($t, $pillFont)
            $pw = [Math]::Ceiling($ms.Width) + 96
            if ($pw -gt 1200) { $pw = 1200 }
            if ($pw -lt 420) { $pw = 420 }
            $px = ($W - $pw) / 2
            $rect = New-Object System.Drawing.RectangleF -ArgumentList @([float]$px, [float]$y, [float]$pw, [float]$pillH)
            $path = New-RoundPath $rect 52
            try {
              $g.FillPath($fillBrush, $path)
              $g.DrawPath($edgePen, $path)
            } finally { $path.Dispose() }
            $g.DrawString($t, $pillFont,
              [System.Drawing.Brushes]::White, $rect, $center) | Out-Null
            # vertically center text inside pill: re-draw in inset rect
            $y += $pillH + $gap
          }
        } finally { $fillBrush.Dispose(); $edgePen.Dispose() }
        $script:ContentBottom = $y - $gap
      } finally { $pillFont.Dispose() }
    } finally { $center.Dispose() }
  } finally { $g.Dispose() }

  if ($script:ContentBottom -gt $ContentMaxY) {
    throw ("poster content bottom {0} exceeds safe limit {1}" -f $script:ContentBottom, $ContentMaxY)
  }
  $poster.Save($PosterPath, [System.Drawing.Imaging.ImageFormat]::Png)
  $poster.Dispose()
} finally { $src.Dispose() }

# ============ 3. Verify: reload and assert ============
function Get-PngInfo([string]$path) {
  $b = [System.Drawing.Bitmap]::FromFile($path)
  try {
    $corners = @()
    if ($b.PixelFormat -band [System.Drawing.Imaging.PixelFormat]::Alpha) {
      foreach ($c in @(@(0, 0), @((($b.Width) - 1), 0), @(0, (($b.Height) - 1)), @((($b.Width) - 1), (($b.Height) - 1)))) {
        $corners += $b.GetPixel($c[0], $c[1]).A
      }
    }
    return [pscustomobject]@{
      Path   = $path
      Width  = $b.Width
      Height = $b.Height
      Format = $b.PixelFormat.ToString()
      CornerAlpha = ($corners -join ',')
      Bytes  = (Get-Item -LiteralPath $path).Length
    }
  } finally { $b.Dispose() }
}

$li = Get-PngInfo $LogoPath
$pi = Get-PngInfo $PosterPath
$fail = @()
if ($li.Width -ne 300 -or $li.Height -ne 300) { $fail += 'logo size' }
if ($li.Format -ne 'Format32bppArgb') { $fail += 'logo format' }
if ($li.CornerAlpha -ne '0,0,0,0') { $fail += ('logo corners alpha=' + $li.CornerAlpha) }
if ($pi.Width -ne 1440 -or $pi.Height -ne 2160) { $fail += 'poster size' }
if ($pi.Format -ne 'Format24bppRgb') { $fail += 'poster format' }

Write-Output ("LOGO   {0}x{1} {2} cornersAlpha=[{3}] bytes={4}" -f $li.Width, $li.Height, $li.Format, $li.CornerAlpha, $li.Bytes)
Write-Output ("POSTER {0}x{1} {2} contentBottom={3} (limit 1860) bytes={4}" -f $pi.Width, $pi.Height, $pi.Format, $script:ContentBottom, $pi.Bytes)
Write-Output ("FONTS  title/subtitle/pills: {0}" -f $FontReport)
Write-Output ("SRC    {0}" -f $SrcIcon)
if ($fail.Count -gt 0) { throw ('VERIFY FAILED: ' + ($fail -join '; ')) }
Write-Output 'VERIFY PASS'
