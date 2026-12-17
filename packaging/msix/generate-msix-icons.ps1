# generate-msix-icons.ps1
#
# Authoring-time generator for the MSIX tile assets in packaging/msix/Assets.
# NOT part of the build. Depends only on System.Drawing (.NET Framework, ships
# with Windows), so it adds no runtime or build dependency.
#
# Downscales the canonical PikaView icon (assets/icons/pikaview.png) with
# alpha-safe HighQualityBicubic + TileFlipXY wrap mode so transparent corners
# remain clean without edge halos.
#
# Usage:  powershell -ExecutionPolicy Bypass -File packaging/msix/generate-msix-icons.ps1
#
# Repo outputs (packaging/msix/Assets):
#   Square44x44Logo.png      44 x 44
#   StoreLogo.png            50 x 50
#   Square150x150Logo.png    150 x 150
#
# Each file is reloaded after saving and must be Format32bppArgb, have the exact
# size, have alpha 0 at all four corners (no white box), and alpha > 0 at the
# centre (tile is opaque). Any mismatch throws and the script exits non-zero.

[CmdletBinding()]
param(
    [string]$AssetsDir = '',
    [string]$SourcePath = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$scriptDir = [System.IO.Path]::GetDirectoryName($MyInvocation.MyCommand.Path)
if ([string]::IsNullOrEmpty($scriptDir)) { $scriptDir = (Get-Location).Path }

if ([string]::IsNullOrEmpty($AssetsDir)) {
    $AssetsDir = Join-Path $scriptDir 'Assets'
}
if ([string]::IsNullOrEmpty($SourcePath)) {
    $repoRoot = (Resolve-Path -LiteralPath (Join-Path $scriptDir '..\..')).ProviderPath
    $SourcePath = Join-Path $repoRoot 'assets\icons\pikaview.png'
}

if (-not (Test-Path -LiteralPath $SourcePath -PathType Leaf)) {
    throw "Source icon not found: $SourcePath"
}
$SourcePath = (Resolve-Path -LiteralPath $SourcePath).ProviderPath

function New-ResizedIconBitmap {
    param(
        [System.Drawing.Bitmap]$SourceBitmap,
        [int]$Size
    )

    $bmp = [System.Drawing.Bitmap]::new(
        [int]$Size,
        [int]$Size,
        [System.Drawing.Imaging.PixelFormat]::Format32bppArgb
    )
    $g = $null
    $imgAttr = $null
    try {
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceOver
        $g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
        $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
        $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
        $g.Clear([System.Drawing.Color]::Transparent)

        $imgAttr = New-Object System.Drawing.Imaging.ImageAttributes
        $imgAttr.SetWrapMode([System.Drawing.Drawing2D.WrapMode]::TileFlipXY)

        $destRect = New-Object System.Drawing.Rectangle -ArgumentList @(0, 0, [int]$Size, [int]$Size)
        $g.DrawImage(
            $SourceBitmap,
            $destRect,
            0,
            0,
            $SourceBitmap.Width,
            $SourceBitmap.Height,
            [System.Drawing.GraphicsUnit]::Pixel,
            $imgAttr
        )
        return $bmp
    }
    catch {
        $bmp.Dispose()
        throw
    }
    finally {
        if ($null -ne $imgAttr) { $imgAttr.Dispose() }
        if ($null -ne $g) { $g.Dispose() }
    }
}

function Save-VerifiedPng {
    param(
        [System.Drawing.Bitmap]$SourceBitmap,
        [string]$Path,
        [int]$Size
    )

    $dir = [System.IO.Path]::GetDirectoryName($Path)
    if (-not (Test-Path -LiteralPath $dir)) {
        New-Item -ItemType Directory -Path $dir -Force | Out-Null
    }

    $bmp = New-ResizedIconBitmap -SourceBitmap $SourceBitmap -Size $Size
    try {
        $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
    }
    finally {
        $bmp.Dispose()
    }

    # Reload from disk so the check reflects the bytes actually written.
    $check = [System.Drawing.Bitmap]::FromFile($Path)
    try {
        $w = $check.Width
        $h = $check.Height
        $fmt = $check.PixelFormat
        $cTL = $check.GetPixel(0, 0).A
        $cTR = $check.GetPixel(($w - 1), 0).A
        $cBL = $check.GetPixel(0, ($h - 1)).A
        $cBR = $check.GetPixel(($w - 1), ($h - 1)).A
        $centreA = $check.GetPixel([int]($w / 2), [int]($h / 2)).A
    }
    finally {
        $check.Dispose()
    }

    if ($w -ne $Size -or $h -ne $Size) {
        throw "Size mismatch for $Path : got ${w}x${h}, expected ${Size}x${Size}"
    }
    if ($fmt -ne [System.Drawing.Imaging.PixelFormat]::Format32bppArgb) {
        throw "PixelFormat mismatch for $Path : got $fmt"
    }
    foreach ($a in @($cTL, $cTR, $cBL, $cBR)) {
        if ($a -ne 0) { throw "Corner alpha not 0 for $Path (values: $cTL,$cTR,$cBL,$cBR)" }
    }
    if ($centreA -le 0) { throw "Centre alpha not > 0 for $Path : got $centreA" }

    return [pscustomobject]@{
        Path        = $Path
        Width       = $w
        Height      = $h
        PixelFormat = [string]$fmt
        Corners     = "$cTL,$cTR,$cBL,$cBR"
        Centre      = $centreA
        Bytes       = (Get-Item -LiteralPath $Path).Length
    }
}

# --- Build --------------------------------------------------------------------

$targets = @(
    [pscustomobject]@{ Name = 'Square44x44Logo.png';   Size = 44 },
    [pscustomobject]@{ Name = 'StoreLogo.png';         Size = 50 },
    [pscustomobject]@{ Name = 'Square150x150Logo.png'; Size = 150 }
)

$srcBmp = [System.Drawing.Bitmap]::FromFile($SourcePath)
try {
    $results = @()
    foreach ($t in $targets) {
        $results += Save-VerifiedPng -SourceBitmap $srcBmp -Path (Join-Path $AssetsDir $t.Name) -Size $t.Size
    }
}
finally {
    $srcBmp.Dispose()
}

$results | Format-Table -AutoSize Path, Width, Height, PixelFormat, Corners, Centre, Bytes
Write-Host 'OK: all MSIX icon PNGs passed verification.'
