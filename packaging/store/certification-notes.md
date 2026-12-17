# PikaView 0.2.0 — Notes for Certification

## runFullTrust justification (<= 485 characters)
PikaView is a native Win32 desktop image viewer. runFullTrust is required to (1) create a D3D11/Direct2D window for image display and zoom/pan, (2) decode images locally (Windows WIC for standard formats; bundled libheif/libde265 for HEIC/HEIF), (3) use the Windows print and clipboard APIs, and (4) send deleted files to the Recycle Bin. The app collects no data and opens no network connections; settings stay in the package LocalCache.

## Reviewer verification (4 steps)
1. Install the PikaView_0.2.0.0_x64_Store.msix submitted in Partner Center (signed with the Store publisher identity).
2. Launch PikaView and open a JPEG, a PNG and a HEIC image from the Open button or drag-and-drop.
3. Open the View menu and toggle **Show Menu Bar**; confirm the app keeps running and the preference persists after restart.
4. Uninstall PikaView from Settings > Apps; confirm no files remain in `%LOCALAPPDATA%\Packages\<PFN>`.

## Data paths
- Settings: `%LOCALAPPDATA%\OZViewer\settings.json`; under MSIX this is redirected to `%LOCALAPPDATA%\Packages\<PFN>\LocalCache\Local\OZViewer\settings.json`.
- No registry writes at runtime, no services, no scheduled tasks (the optional StartupTask is shipped `Enabled="false"`).

The PFN is assigned by the Store publisher identity; do not reuse the sideload PFN.

## Third-party codecs (LGPLv3)
- `heif.dll` (libheif 1.23.2) and `libde265.dll` (libde265 1.1.1) are bundled as separate DLLs and loaded dynamically; licence text is included in `THIRD-PARTY-NOTICES.md` inside the package.
- Source availability for the LGPL components is stated in the notices file.

## Network and privacy
- No network APIs, no telemetry, no auto-updater. Clipboard and print actions are user-initiated only.
