[CmdletBinding()]
param(
  [string]$OutDir = 'packaging\store\screenshots',
  [string]$ImageDir = (Join-Path $env:TEMP 'opencode\pikaview-shots'),
  [string]$ExePath = 'build\vs2022-msix\src\viewer\Release\ozviewer.exe',
  [int]$Width = 1920,
  [int]$Height = 1080
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class StoreShot {
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr v);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(IntPtr cls, IntPtr win);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint a, uint b, bool attach);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
  [DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
  [DllImport("gdi32.dll")] public static extern IntPtr CreateCompatibleDC(IntPtr dc);
  [DllImport("gdi32.dll")] public static extern IntPtr CreateCompatibleBitmap(IntPtr dc, int w, int h);
  [DllImport("gdi32.dll")] public static extern IntPtr SelectObject(IntPtr dc, IntPtr obj);
  [DllImport("gdi32.dll")] public static extern bool BitBlt(IntPtr dst,int x,int y,int w,int h,IntPtr src,int sx,int sy,int rop);
  [DllImport("gdi32.dll")] public static extern bool DeleteObject(IntPtr o);
  [DllImport("gdi32.dll")] public static extern bool DeleteDC(IntPtr dc);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
}
"@
[void][StoreShot]::SetProcessDpiAwarenessContext([IntPtr](-4))
function Find-OzWindow {
  $p = [Runtime.InteropServices.Marshal]::StringToHGlobalUni('OZViewerStage1')
  try { return [StoreShot]::FindWindowW($p, [IntPtr]::Zero) } finally { [Runtime.InteropServices.Marshal]::FreeHGlobal($p) }
}
function Force-Foreground([IntPtr]$h) {
  [void][StoreShot]::ShowWindow($h, 9)
  [void][StoreShot]::BringWindowToTop($h)
  [void][StoreShot]::SetWindowPos($h, [IntPtr](-1), 0, 0, 0, 0, 0x43)
  $fg = [StoreShot]::GetForegroundWindow()
  if ($fg -ne $h) {
    $fgPid = [uint32]0; $ourPid = [uint32]0
    $fgT = [StoreShot]::GetWindowThreadProcessId($fg, [ref]$fgPid)
    $ourT = [StoreShot]::GetWindowThreadProcessId($h, [ref]$ourPid)
    [void][StoreShot]::AttachThreadInput($ourT, $fgT, $true)
    [void][StoreShot]::SetForegroundWindow($h)
    [void][StoreShot]::AttachThreadInput($ourT, $fgT, $false)
  }
  Start-Sleep -Milliseconds 400
}
function Send-Key([int]$vk) {
  [void][StoreShot]::keybd_event([byte]$vk, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 60
  [void][StoreShot]::keybd_event([byte]$vk, 0, 2, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 150
}
function Send-CtrlP {
  [void][StoreShot]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 60
  [void][StoreShot]::keybd_event(0x50, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 60
  [void][StoreShot]::keybd_event(0x50, 0, 2, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 60
  [void][StoreShot]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero)
}
function Capture([string]$path) {
  $src = [StoreShot]::GetDC([IntPtr]::Zero)
  $mem = [StoreShot]::CreateCompatibleDC($src)
  $bmp = [StoreShot]::CreateCompatibleBitmap($src, $Width, $Height)
  $old = [StoreShot]::SelectObject($mem, $bmp)
  try {
    if (-not [StoreShot]::BitBlt($mem,0,0,$Width,$Height,$src,0,0,0x40CC0020)) { throw 'BitBlt failed' }
    $img = [System.Drawing.Image]::FromHbitmap($bmp)
    try { $img.Save($path, [System.Drawing.Imaging.ImageFormat]::Png) } finally { $img.Dispose() }
  } finally {
    [void][StoreShot]::SelectObject($mem,$old)
    [void][StoreShot]::DeleteObject($bmp)
    [void][StoreShot]::DeleteDC($mem)
    [void][StoreShot]::ReleaseDC([IntPtr]::Zero,$src)
  }
}
$ExePath = (Resolve-Path -LiteralPath $ExePath).Path
if (-not (Test-Path -LiteralPath $ImageDir)) { throw "ImageDir not found: $ImageDir" }
$shot2 = Join-Path $ImageDir 'shot-02.png'
if (-not (Test-Path $shot2) -or (Get-Item $shot2).Length -lt 200000) {
  $srcJpg = Get-ChildItem -Path 'test viewer\*.jpg' | Where-Object { $_.Name -ne 'ISS075-E-70481.jpg' } | Select-Object -First 1
  if ($srcJpg) { $b = [System.Drawing.Image]::FromFile($srcJpg.FullName); try { $b.Save($shot2, [System.Drawing.Imaging.ImageFormat]::Png) } finally { $b.Dispose() } }
}
if (-not (Test-Path $OutDir)) { $null = New-Item -ItemType Directory -Path $OutDir -Force }
$old04 = Join-Path $OutDir '04-second-format.png'
if (Test-Path -LiteralPath $old04) { Remove-Item -LiteralPath $old04 -Force }
Get-Process ozviewer -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500
$script:hwnd = [IntPtr]::Zero
$taskbar = [IntPtr]::Zero
$proc = Start-Process -FilePath $ExePath -ArgumentList ('"' + (Join-Path $ImageDir 'shot-01.jpg') + '"') -PassThru
try {
  for ($i = 0; $i -lt 60; $i++) { Start-Sleep -Milliseconds 250; $script:hwnd = Find-OzWindow; if ($script:hwnd -ne [IntPtr]::Zero) { break } }
  if ($script:hwnd -eq [IntPtr]::Zero) { throw 'OZViewerStage1 window not found' }
  Force-Foreground $script:hwnd
  Send-Key 0x7A
  Start-Sleep -Milliseconds 1500
  Force-Foreground $script:hwnd
  if ([StoreShot]::GetForegroundWindow() -ne $script:hwnd) { throw 'PikaView is not the foreground window after F11' }
  $p = [Runtime.InteropServices.Marshal]::StringToHGlobalUni('Shell_TrayWnd')
  try { $taskbar = [StoreShot]::FindWindowW($p, [IntPtr]::Zero) } finally { [Runtime.InteropServices.Marshal]::FreeHGlobal($p) }
  if ($taskbar -ne [IntPtr]::Zero) { [void][StoreShot]::ShowWindow($taskbar, 0) }
  Start-Sleep -Milliseconds 600
  Capture (Join-Path $OutDir '01-main.png')
  Send-Key 0xBB; Send-Key 0xBB
  Start-Sleep -Milliseconds 800
  Capture (Join-Path $OutDir '02-zoom.png')
  Send-Key 0x43
  Start-Sleep -Milliseconds 900
  Capture (Join-Path $OutDir '03-edit-crop.png')
  Send-Key 0x1B
  Start-Sleep -Milliseconds 500
  Send-CtrlP
  Start-Sleep -Milliseconds 2000
  Capture (Join-Path $OutDir '04-pikaprint.png')
  Send-Key 0x1B
  Start-Sleep -Milliseconds 500
  foreach ($n in @('01-main.png','02-zoom.png','03-edit-crop.png','04-pikaprint.png')) {
    $f = Join-Path $OutDir $n
    if (-not (Test-Path -LiteralPath $f)) { throw "missing $n" }
    $b = [System.Drawing.Image]::FromFile($f)
    try { if ($b.Width -ne $Width -or $b.Height -ne $Height) { throw "$n is $($b.Width)x$($b.Height)" } } finally { $b.Dispose() }
  }
  Write-Host 'CAPTURE_OK'
  Get-ChildItem -LiteralPath $OutDir -Filter '*.png' | ForEach-Object { Write-Host ("SHOT {0} {1} bytes" -f $_.Name, $_.Length) }
}
finally {
  if ($taskbar -ne [IntPtr]::Zero) { [void][StoreShot]::ShowWindow($taskbar, 5) }
  if ($script:hwnd -ne [IntPtr]::Zero) {
    [void][StoreShot]::SetWindowPos($script:hwnd, [IntPtr](-2), 0, 0, 0, 0, 0x43)
    [void][StoreShot]::PostMessageW($script:hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
  }
  Start-Sleep -Milliseconds 500
  if ($proc -and -not $proc.HasExited) { $proc.Kill() }
}
