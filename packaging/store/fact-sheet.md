# PikaView 0.2.0 — Verified Fact Sheet (final 0.2.0)

| Fact | Value | Source |
|---|---|---|
| Product name | PikaView (formerly OZ Image Viewer) | `packaging/msix/AppxManifest.xml` |
| Version | 0.2.0.0 | `AppxManifest.xml`, `VERSIONINFO` |
| Commit / tag | `14b43e8` (v0.2.0 — v0.1.2 Lucide UI with PikaPrint custom print dialog) | git log |
| Identity (name) | `OZLab.PikaView` | `AppxManifest.xml` |
| Dev (sideload) MSIX PFN | `OZLab.PikaView_q66gamxezb2zt` | Dev MSIX install evidence |
| Store PFN | `OZLab.PikaView_81we41zcpabw6` | Partner Center reserved identity |
| Platform | x64 native Win32, C++23, D3D11 / Direct2D | `src/viewer/CMakeLists.txt` |
| Main executable | `ozviewer.exe` 4,040,704 B, SHA-256 `2084ba62ec72c27024ad0974ba1cdb484f9be9b9f48c4073ea6f94eae84f0e38` | release payload |
| Dev MSIX | `PikaView_0.2.0.0_x64.msix` 2,918,681 B, SHA-256 `C5C63AD910A5B25ADD0001B78871259E60C8B4AFF8DBF066879298956FDB07FB` (22 entries, version 0.2.0.0) | `dist/` |
| Release installer | `pikaview-0.2.0-win-x64-installer.exe` 4,320,508 B, SHA-256 `51b674b9…` | `SHA256SUMS` (v0.2.0 release) |
| Portable ZIP | `pikaview-0.2.0-win-x64-portable.zip` 2,799,396 B, SHA-256 `d2714b73…` | `SHA256SUMS` (v0.2.0 release) |
| LGPL corresponding source | `pikaview-0.2.0-lgpl-corresponding-source.zip` 2,421,057 B | v0.2.0 release |
| SHA256SUMS | 316 B, SHA-256 `61554071…` | v0.2.0 release |
| Formats | jpg, jpeg, png, webp, avif, heic, heif, bmp, gif, tif, tiff, ico, cur, tga | `packaging/portable-package.json:21-36` |
| Codecs | WIC for PNG/BMP/GIF/TIFF/ICO/CUR; bundled libheif 1.23.2 + libde265 1.1.1 (LGPL-3.0) for HEIC | `THIRD-PARTY-NOTICES.md` |
| Network / telemetry / updater | None | source audit (0 matches) |
| Settings | None — no profile, no preferences/settings file, no registry writes at runtime (only reads the system light/dark theme) | source audit (step 1) |
| Features | open/zoom/pan, fit/fill, crop/rotate/flip, fullscreen, PikaPrint custom print dialog (live layout preview, printer + properties, pages, paper, Fit/Actual Size, orientation, copies, pages-per-sheet 1–6, color, sides, quality, order), clipboard copy/paste, drag-and-drop, keyboard shortcuts, Recycle-Bin delete | 0.2.0 inspection |
| Idle private working set | *Previous build only (0.1.x): ~6.4 MB — not re-measured for the final 0.2.0 build.* | VM measurement (internal, older build) |
| 24 MP loaded private WS | *Previous build only (0.1.x): ~31.8 MB — not re-measured for the final 0.2.0 build.* | VM measurement (internal, older build) |
| Startup time | *Not measured for the final 0.2.0 build; previous-build startup numbers apply to 0.1.x only.* | n/a |

## Not publishable
- Any "cold start" claim, any startup milliseconds (VM-only, n=5), the 50 ms target, battery life, or competitor comparisons.
- The previous-build RAM numbers above are for internal reference only and are not to be published as 0.2.0 measurements.
- Numbers must be described qualitatively in listing copy ("fast, native", "lightweight").
