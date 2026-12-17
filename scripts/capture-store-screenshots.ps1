#Requires -Version 5.1
<#
.SYNOPSIS
  PikaView Store screenshot capture - Milestone B1 Phase 2 (interactive).

.DESCRIPTION
  Captures the PikaView MSIX window (class 'OZViewerStage1') 4 times at
  exactly 1920x1080 via Win32 BitBlt (SRCCOPY | CAPTUREBLT) into
  packaging\store\screenshots\ as Format32bppRgb PNGs. The user arranges
  each of the 4 app states on the interactive desktop; the script only
  prompts and captures, it never types into the app. No upscaling: if the
  client area is not exactly -Width x -Height the capture fails.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\capture-store-screenshots.ps1
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\capture-store-screenshots.ps1 -WaitSeconds 5
#>
[CmdletBinding()]
param(
  [string]$OutDir = "packaging\store\screenshots",
  [int]$WaitSeconds = 0,
  [int]$SettleSeconds = 3,
  [int]$Width = 1920,
  [int]$Height = 1080
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class CapWin32 {
  [DllImport("user32.dll", SetLastError = true)]
  public static extern IntPtr FindWindowW(IntPtr lpClassName, IntPtr lpWindowName);
  [DllImport("user32.dll", SetLastError = true)]
  [return: MarshalAs(UnmanagedType.Bool)]
  public static extern bool GetClientRect(IntPtr hWnd, out RECT lpRect);
  [DllImport("user32.dll", SetLastError = true)]
  [return: MarshalAs(UnmanagedType.Bool)]
  public static extern bool ClientToScreen(IntPtr hWnd, ref POINT lpPoint);
  [DllImport("user32.dll")]
  public static extern IntPtr GetDC(IntPtr hWnd);
  [DllImport("user32.dll")]
  public static extern int ReleaseDC(IntPtr hWnd, IntPtr hDC);
  [DllImport("gdi32.dll")]
  public static extern IntPtr CreateCompatibleDC(IntPtr hdc);
  [DllImport("gdi32.dll")]
  public static extern IntPtr CreateCompatibleBitmap(IntPtr hdc, int cx, int cy);
  [DllImport("gdi32.dll")]
  public static extern IntPtr SelectObject(IntPtr hdc, IntPtr h);
  [DllImport("gdi32.dll")]
  [return: MarshalAs(UnmanagedType.Bool)]
  public static extern bool BitBlt(IntPtr hdcDest, int xDest, int yDest, int wDest, int hDest, IntPtr hdcSrc, int xSrc, int ySrc, int rop);
  [DllImport("gdi32.dll")]
  [return: MarshalAs(UnmanagedType.Bool)]
  public static extern bool DeleteObject(IntPtr ho);
  [DllImport("gdi32.dll")]
  [return: MarshalAs(UnmanagedType.Bool)]
  public static extern bool DeleteDC(IntPtr hdc);
  [DllImport("user32.dll")]
  [return: MarshalAs(UnmanagedType.Bool)]
  public static extern bool SetProcessDPIAware();
  [DllImport("shcore.dll")]
  public static extern int SetProcessDpiAwareness(int value);
  [DllImport("user32.dll")]
  public static extern IntPtr SetProcessDpiAwarenessContext(IntPtr value);
  [StructLayout(LayoutKind.Sequential)]
  public struct RECT { public int left; public int top; public int right; public int bottom; }
  [StructLayout(LayoutKind.Sequential)]
  public struct POINT { public int x; public int y; }
}
"@

$SRCCOPY = 0x00CC0020
$CAPTUREBLT = 0x40000000
$ROP = ($SRCCOPY -bor $CAPTUREBLT)
$CLASS_NAME = 'OZViewerStage1'

function Set-CaptureDpiAwareness {
  # PerMonitorV2 so screen pixels are physical, not virtualized.
  try {
    $r = [CapWin32]::SetProcessDpiAwarenessContext([IntPtr](-4))
    if ($r -ne [IntPtr]::Zero) { return 'PerMonitorV2(Context)' }
  } catch { }
  try {
    $hr = [CapWin32]::SetProcessDpiAwareness(2)
    if ($hr -eq 0) { return 'PerMonitorV2(Shcore)' }
  } catch { }
  try {
    if ([CapWin32]::SetProcessDPIAware()) { return 'SystemAware(fallback)' }
  } catch { }
  return 'Unaware(fallback)'
}

function Find-PikaViewWindow {
  $clsPtr = [System.Runtime.InteropServices.Marshal]::StringToHGlobalUni($CLASS_NAME)
  try {
    $hWnd = [CapWin32]::FindWindowW($clsPtr, [IntPtr]::Zero)
  } finally {
    [System.Runtime.InteropServices.Marshal]::FreeHGlobal($clsPtr)
  }
  return $hWnd
}

function Wait-CaptureGate([string]$label) {
  Write-Host ''
  Write-Host ("[STATE] {0}" -f $label)
  if ($WaitSeconds -gt 0) {
    Write-Host ("Waiting {0}s before capture..." -f $WaitSeconds)
    Start-Sleep -Seconds $WaitSeconds
  } else {
    Write-Host 'Arrange the app state now, then press Enter to capture...'
    [void](Read-Host 'Press Enter to capture')
  }
  if ($SettleSeconds -gt 0) {
    # The console is focused right after Enter, so give the user time to bring
    # PikaView back to the front before BitBlt grabs the screen.
    Write-Host ("Capturing in {0}s - bring PikaView to the front..." -f $SettleSeconds)
    Start-Sleep -Seconds $SettleSeconds
  }
}

function Capture-ClientShot([IntPtr]$hWnd, [string]$destPath) {
  $rect = New-Object CapWin32+RECT
  if (-not [CapWin32]::GetClientRect($hWnd, [ref]$rect)) {
    throw 'GetClientRect failed on PikaView window.'
  }
  $cw = ($rect.right - $rect.left)
  $ch = ($rect.bottom - $rect.top)
  if ($cw -ne $Width -or $ch -ne $Height) {
    throw ("PikaView client size is {0}x{1}, expected {2}x{3}. Resize the app window to exactly {2}x{3} client area and retry (no upscaling)." -f $cw, $ch, $Width, $Height)
  }
  $pt = New-Object CapWin32+POINT
  $pt.x = 0; $pt.y = 0
  if (-not [CapWin32]::ClientToScreen($hWnd, [ref]$pt)) {
    throw 'ClientToScreen failed on PikaView window.'
  }

  $hdcScreen = [IntPtr]::Zero
  $hdcMem = [IntPtr]::Zero
  $hBmp = [IntPtr]::Zero
  $hOld = [IntPtr]::Zero
  try {
    $hdcScreen = [CapWin32]::GetDC([IntPtr]::Zero)
    if ($hdcScreen -eq [IntPtr]::Zero) { throw 'GetDC(NULL) failed.' }
    $hdcMem = [CapWin32]::CreateCompatibleDC($hdcScreen)
    if ($hdcMem -eq [IntPtr]::Zero) { throw 'CreateCompatibleDC failed.' }
    $hBmp = [CapWin32]::CreateCompatibleBitmap($hdcScreen, $Width, $Height)
    if ($hBmp -eq [IntPtr]::Zero) { throw 'CreateCompatibleBitmap failed.' }
    $hOld = [CapWin32]::SelectObject($hdcMem, $hBmp)
    if ($hOld -eq [IntPtr]::Zero) { throw 'SelectObject failed.' }
    if (-not [CapWin32]::BitBlt($hdcMem, 0, 0, $Width, $Height, $hdcScreen, $pt.x, $pt.y, $ROP)) {
      throw 'BitBlt(SRCCOPY|CAPTUREBLT) failed.'
    }
    [void][CapWin32]::SelectObject($hdcMem, $hOld)
    $hOld = [IntPtr]::Zero

    $tmp = [System.Drawing.Bitmap]::FromHbitmap($hBmp)
    try {
      $bmp = New-Object System.Drawing.Bitmap($Width, $Height, [System.Drawing.Imaging.PixelFormat]::Format32bppRgb)
      try {
        $gx = [System.Drawing.Graphics]::FromImage($bmp)
        try {
          $gx.DrawImage($tmp, 0, 0, $Width, $Height)
        } finally { $gx.Dispose() }
        $bmp.Save($destPath, [System.Drawing.Imaging.ImageFormat]::Png)
      } finally { $bmp.Dispose() }
    } finally { $tmp.Dispose() }
  } finally {
    if ($hOld -ne [IntPtr]::Zero -and $hdcMem -ne [IntPtr]::Zero) {
      [void][CapWin32]::SelectObject($hdcMem, $hOld)
    }
    if ($hBmp -ne [IntPtr]::Zero) { [void][CapWin32]::DeleteObject($hBmp) }
    if ($hdcMem -ne [IntPtr]::Zero) { [void][CapWin32]::DeleteDC($hdcMem) }
    if ($hdcScreen -ne [IntPtr]::Zero) { [void][CapWin32]::ReleaseDC([IntPtr]::Zero, $hdcScreen) }
  }
}

function Test-ShotFile([string]$path) {
  if (-not [System.IO.File]::Exists($path)) { throw ("missing output: {0}" -f $path) }
  $b = [System.Drawing.Bitmap]::FromFile($path)
  try {
    if ($b.Width -ne $Width -or $b.Height -ne $Height) {
      throw ("{0} is {1}x{2}, expected {3}x{4}." -f $path, $b.Width, $b.Height, $Width, $Height)
    }
    # The surface we build and save is Format32bppRgb; GDI+ decodes an 8-bit
    # RGB PNG back as 32bppArgb, so accept the 32bpp reload form.
    if ($b.PixelFormat -ne [System.Drawing.Imaging.PixelFormat]::Format32bppArgb -and
        $b.PixelFormat -ne [System.Drawing.Imaging.PixelFormat]::Format32bppRgb) {
      throw ("{0} pixel format is {1}, expected a 32bpp RGB/ARGB PNG." -f $path, $b.PixelFormat)
    }
    # Blank check: sample a grid; a real screenshot must vary.
    $seen = @{}
    $stepX = [Math]::Max(1, [int]($b.Width / 12))
    $stepY = [Math]::Max(1, [int]($b.Height / 8))
    for ($y = 0; $y -lt $b.Height; $y += $stepY) {
      for ($x = 0; $x -lt $b.Width; $x += $stepX) {
        $seen[($b.GetPixel($x, $y).ToArgb())] = $true
      }
    }
    if ($seen.Count -lt 5) {
      throw ("{0} looks blank (only {1} distinct sampled colors)." -f $path, $seen.Count)
    }
    return $seen.Count
  } finally { $b.Dispose() }
}

# ---- resolve output dir (default is repo-relative) ----
$RepoRoot = [System.IO.Path]::GetFullPath([System.IO.Path]::Combine($PSScriptRoot, '..'))
if (-not [System.IO.Path]::IsPathRooted($OutDir)) {
  $OutDir = [System.IO.Path]::GetFullPath([System.IO.Path]::Combine($RepoRoot, $OutDir))
}
[System.IO.Directory]::CreateDirectory($OutDir) | Out-Null

$dpiMode = Set-CaptureDpiAwareness
Write-Host ("DPI awareness: {0}" -f $dpiMode)

$hWnd = Find-PikaViewWindow
if ($hWnd -eq [IntPtr]::Zero) {
  throw ("PikaView window not found (class '{0}'). Launch the Store/MSIX app on this interactive desktop and retry." -f $CLASS_NAME)
}

$states = @(
  @{ File = '01-main.png'; Label = '1/4 01-main.png - main view with a JPEG open' },
  @{ File = '02-zoom.png'; Label = '2/4 02-zoom.png - zoomed/fit state (press + or F in the app first)' },
  @{ File = '03-edit-crop.png'; Label = '3/4 03-edit-crop.png - crop/edit UI (press C in the app first)' },
  @{ File = '04-second-format.png'; Label = '4/4 04-second-format.png - a second format, PNG or HEIC (next/previous first)' }
)

$paths = @()
foreach ($s in $states) {
  Wait-CaptureGate $s.Label
  $dest = [System.IO.Path]::Combine($OutDir, $s.File)
  Capture-ClientShot $hWnd $dest
  $n = Test-ShotFile $dest
  $bytes = (Get-Item -LiteralPath $dest).Length
  Write-Host ("SAVED {0} ({1}x{2} Format32bppRgb bytes={3} colors={4})" -f $dest, $Width, $Height, $bytes, $n)
  $paths += $dest
}

Write-Host ''
Write-Host ("CAPTURE_OK {0}" -f ($paths -join ' | '))
