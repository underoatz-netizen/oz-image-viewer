# PikaView 0.2.0 — Notes for Certification

## runFullTrust justification (<= 485 characters)
PikaView is a native Win32 desktop image viewer. runFullTrust is required to (1) create a D3D11/Direct2D window for image display and zoom/pan, (2) decode images locally (Windows WIC for standard formats; bundled libheif/libde265 for HEIC/HEIF), (3) use the Windows print and clipboard APIs (PikaPrint, Ctrl+P), and (4) send deleted files to the Recycle Bin. The app collects no data and opens no network connections.

## Reviewer verification (4 steps)
1. Install the PikaView_0.2.0.0_x64_Store.msix submitted in Partner Center (signed with the Store publisher identity).
2. Launch PikaView and open a JPEG, a PNG and a HEIC image from the Open button or drag-and-drop.
3. Press Ctrl+P; confirm the PikaPrint dialog opens with a live first-sheet layout preview and print options, then click Cancel to close it without printing.
4. Uninstall PikaView from Settings > Apps; confirm no app files remain under `%LOCALAPPDATA%\Packages\<PFN>`.

## Data paths
- PikaView does not create a profile and does not write preferences, settings, history, cache files, or log files; there is no settings file and no registry write at runtime.
- Under MSIX, Windows manages the package folder `%LOCALAPPDATA%\Packages\<PFN>`; the app writes no app data into it.
- The only registry access is a read of the system light/dark theme (`HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize\AppsUseLightTheme`).
- No services, no scheduled tasks (the optional StartupTask is shipped `Enabled="false"`).

The PFN is assigned by the Store publisher identity; do not reuse the sideload PFN.

## Third-party codecs (LGPLv3)
- `heif.dll` (libheif 1.23.2) and `libde265.dll` (libde265 1.1.1) are bundled as separate DLLs and loaded dynamically.
- Licence text and notices are included in the package: `THIRD-PARTY-NOTICES.md`, `THIRD-PARTY-LICENSES.txt`, and `THIRD-PARTY-SOURCE.txt` (which states source availability for the LGPL components), together with the bundled `LICENSE`, `BUILD-PROVENANCE.json` and `THIRD-PARTY-*` files.

## Network and privacy
- No network APIs, no telemetry, no auto-updater. Clipboard and print actions are user-initiated only.
- Privacy policy: https://ozlab.pages.dev/privacy-pikaview
