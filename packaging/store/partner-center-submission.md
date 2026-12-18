# PikaView 0.2.0 — Partner Center Submission (menu map)

Source of truth for the Microsoft Store submission of PikaView 0.2.0 (x64, MSIX).
Store ID is internal only and is intentionally not recorded in this file.

## Reserved app identity

| Field | Value |
|---|---|
| Package/Identity/Name | `OZLab.PikaView` |
| Package/Identity/Publisher | `CN=32712C20-BC4B-401E-88B4-4958AC476B66` |
| Package/Properties/PublisherDisplayName | `OZ Lab` |
| Package Family Name (PFN) | `OZLab.PikaView_81we41zcpabw6` |
| Privacy policy URL | https://ozlab.pages.dev/privacy-pikaview |
| Support URL | https://github.com/underoatz-netizen/oz-image-viewer/issues |

The uploaded `AppxManifest.xml` must match this identity exactly (Name, Publisher, Version 0.2.0.0, x64). Do not reuse the sideload publisher (`CN=OZ Lab`) or sideload PFN.

## 1. Pricing and availability
- Price: **Free** (base price Free; no add-ons, no subscriptions, no in-app purchases, no trials).
- Markets: all markets (or the default selection); visibility: **Public**, available immediately after certification.
- Free trial: none. Sale price / organizational licensing: none.
- Category: **Utilities & tools** (draft — confirm the closest subcategory in Partner Center).

## 2. Properties
- Category / Subcategory: Utilities & tools → photo & image tools (confirm in UI).
- What kind of product: **App** (not Game); Additional categories: none.
- System requirements: Windows 10 version 2004 (build 19041) or later, x64.
- Declarations: no network access, no telemetry, no ads, no accounts, no data collection.
- Export compliance: **No encryption** — the app uses only Windows OS APIs and ships no encryption code.
- Age rating: see section 3.

## 3. Age ratings
- IARC questionnaire answers: no user-generated content, no social/communication features, no location sharing, no ads, no purchases, no data collection.
- Expected result: **3+ / Everyone** (confirm the generated IARC certificate in Partner Center before submit).

## 4. Packages
- Upload: `PikaView_0.2.0.0_x64_Store.msix` (package signed with the Store publisher identity) from `dist/`.
- Architecture: x64; version: 0.2.0.0; device family: Windows.Desktop 10.0.19041+.
- Restricted capability: `runFullTrust` — paste the justification from `certification-notes.md` (≤ 485 characters, measured in that file).
- Submission notes: `packaging/store/certification-notes.md` (4 reviewer verification steps + accurate data paths: the app persists no settings/profile; LGPL notice; bundled `BUILD-PROVENANCE.json`, `LICENSE`, `THIRD-PARTY-*`).
- Verify the Store-signed MSIX installs cleanly on a clean Win11 VM and that the EF/AppxManifest identity matches the reserved identity above.

## 5. Store listings
Paste copy from `packaging/store/listing-copy.md`:

| Listing field | Source |
|---|---|
| Description (en-US, th-TH) | `listing-copy.md` — Full Description |
| Short description (≤ 200 chars, en-US and th-TH) | `listing-copy.md` — Short Description / คำอธิบายสั้น |
| What's New in this version (en-US, th-TH) | `listing-copy.md` — PikaPrint summary |
| Product features (exactly 7 per language) | `listing-copy.md` — Product Features / คุณสมบัติ |
| Search terms (exactly 7 per language) | `listing-copy.md` — Search Terms / คำค้นหา |
| Screenshot captions (exactly 4 per language) | `listing-copy.md` — Screenshot Captions / คำบรรยายภาพ (keep `04-second-format.png`) |
| Store logos / screenshots | `packaging/store/assets/` |
| Privacy policy | https://ozlab.pages.dev/privacy-pikaview |
| Support | https://github.com/underoatz-netizen/oz-image-viewer/issues |
| Additional help / website | optional: https://ozlab.pages.dev/ |

**Export/Import listings note:** Partner Center supports exporting the current listing (all languages) and re-importing it for bulk edits. Export the existing listing first, apply only the 0.2.0 copy from `listing-copy.md` (Description, Short description, What's New, 7 features, 7 search terms, 4 captions, Privacy URL and Support URL), then re-export and diff before and after import to confirm no field was dropped. Keep this document and `listing-copy.md` as the source of truth; do not bulk-import without a post-import check of character limits and EN/TH parity.

## 6. Submission options
- Notes for certification: reference the 4 reviewer steps in `certification-notes.md` (install → open JPEG/PNG/HEIC → Ctrl+P shows PikaPrint with live preview → Cancel → uninstall; confirm nothing persists).
- Publishing option: **Publish this submission as soon as it passes certification** (no scheduled hold).
- Restart / update requirements: none; no services, no drivers, no startup tasks enabled (`StartupTask` ships `Enabled="false"`).
- Submit only after the package, listing copy, assets, age rating and runFullTrust justification are all verified in the same submission.
