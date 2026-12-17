# PikaView 0.2.0 — Verified Fact Sheet (B2)

| Fact | Value | Source |
|---|---|---|
| Product name | PikaView (formerly OZ Image Viewer) | `packaging/msix/AppxManifest.xml` |
| Version | 0.2.0.0 | `AppxManifest.xml`, `VERSIONINFO` |
| Identity | `OZLab.PikaView` / **sideload** PFN `OZLab.PikaView_q66gamxezb2zt` (Store PFN depends on the publisher) | MSIX install evidence |
| Platform | x64 native Win32, C++23, D3D11 / Direct2D | `src/viewer/CMakeLists.txt` |
| Package / installed | 2,785,390 B / 6,512,102 B (16 files) | Milestone A artifact |
| Idle private working set | ~6.4 MB | VM measurement (internal) |
| 24 MP loaded private WS | ~31.8 MB | VM measurement (internal) |
| Formats | jpg, jpeg, png, webp, avif, heic, heif, bmp, gif, tif, tiff, ico, cur, tga | `packaging/portable-package.json:21-36` |
| Codecs | WIC for PNG/BMP/GIF/TIFF/ICO/CUR; bundled libheif 1.23.2 + libde265 1.1.1 (LGPL-3.0) for HEIC | `THIRD-PARTY-NOTICES.md` |
| Network / telemetry / updater | None | source audit (0 matches) |
| Settings | `%LOCALAPPDATA%\OZViewer\settings.json` (MSIX → package `LocalCache`) | `src/viewer/app_menu.hpp:78-87` |
| Features | open/zoom/pan, fit/fill, crop/rotate/flip, fullscreen, print, clipboard copy/paste, drag-and-drop, keyboard shortcuts, Recycle-Bin delete | Milestone A inspection |

## Not publishable
- Any "cold start" claim, any startup milliseconds (VM-only, n=5), the 50 ms target, battery life, or competitor comparisons.
- Numbers must be described qualitatively in listing copy ("fast, native", "lightweight").
