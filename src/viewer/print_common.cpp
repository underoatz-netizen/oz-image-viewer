// oz/viewer/print_common.cpp - Win32 spooler/GDI printer plumbing.
// No UI: enumeration, DEVMODE query/apply/properties, metrics, DC creation.
#include "print_common.hpp"

#include "viewer_strings.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winspool.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <vector>

namespace oz::viewer {

namespace {

constexpr int kFallbackDpi = 300;
constexpr int kFallbackPhysicalWidth = 2480;   // A4 at 300 DPI
constexpr int kFallbackPhysicalHeight = 3508;
constexpr int kFallbackPrintableWidth = 2400;
constexpr int kFallbackPrintableHeight = 3400;
constexpr int kFallbackMarginLeft = 40;
constexpr int kFallbackMarginTop = 54;

const DEVMODEW* as_devmode(const print_devmode& devmode) noexcept {
    if (!is_valid_devmode(devmode)) {
        return nullptr;
    }
    return reinterpret_cast<const DEVMODEW*>(devmode.bytes.data());
}

DEVMODEW* as_devmode_mut(print_devmode& devmode) noexcept {
    if (!is_valid_devmode(devmode)) {
        return nullptr;
    }
    return reinterpret_cast<DEVMODEW*>(devmode.bytes.data());
}

bool devmode_covers_fields(const DEVMODEW* dm, DWORD fields) noexcept {
    if (dm == nullptr) {
        return false;
    }
    constexpr std::size_t kFieldsEnd =
        offsetof(DEVMODEW, dmFields) + sizeof(dm->dmFields);
    if (dm->dmSize < kFieldsEnd) {
        return false;
    }
    const DWORD required_end = [&]() -> DWORD {
        switch (fields) {
            case DM_COPIES: return offsetof(DEVMODEW, dmCopies) + sizeof(dm->dmCopies);
            case DM_PAPERSIZE: return offsetof(DEVMODEW, dmPaperSize) + sizeof(dm->dmPaperSize);
            case DM_COLOR: return offsetof(DEVMODEW, dmColor) + sizeof(dm->dmColor);
            case DM_DUPLEX: return offsetof(DEVMODEW, dmDuplex) + sizeof(dm->dmDuplex);
            case DM_PRINTQUALITY: return offsetof(DEVMODEW, dmPrintQuality) + sizeof(dm->dmPrintQuality);
            case DM_YRESOLUTION: return offsetof(DEVMODEW, dmYResolution) + sizeof(dm->dmYResolution);
            case DM_ORIENTATION: return offsetof(DEVMODEW, dmOrientation) + sizeof(dm->dmOrientation);
            default: return sizeof(DEVMODEW);
        }
    }();
    return dm->dmSize >= required_end;
}

constexpr std::size_t kPaperNameChars = 64;  // CCHPAPERNAME

}  // namespace

bool is_valid_devmode_buffer(const void* buffer, std::size_t buffer_bytes) noexcept {
    if (buffer == nullptr || buffer_bytes < sizeof(DEVMODEW)) {
        return false;
    }
    const auto* dm = static_cast<const DEVMODEW*>(buffer);
    constexpr std::size_t kMinPublicSize =
        offsetof(DEVMODEW, dmFields) + sizeof(dm->dmFields);
    const std::size_t dm_size = dm->dmSize;
    if (dm_size < kMinPublicSize || dm_size > buffer_bytes) {
        return false;
    }
    const std::size_t driver_extra = dm->dmDriverExtra;
    if (driver_extra > buffer_bytes - dm_size) {
        return false;
    }
    return true;
}

bool is_valid_devmode(const print_devmode& devmode) noexcept {
    return devmode.valid &&
           is_valid_devmode_buffer(devmode.bytes.data(), devmode.bytes.size());
}

std::wstring get_default_printer_name() noexcept {
    try {
        DWORD size = 0;
        GetDefaultPrinterW(nullptr, &size);
        if (size == 0) {
            return L"";
        }
        std::wstring name(size, L'\0');
        if (GetDefaultPrinterW(name.data(), &size)) {
            while (!name.empty() && name.back() == L'\0') {
                name.pop_back();
            }
            return name;
        }
    } catch (...) {
    }
    return L"";
}

std::vector<printer_info> enumerate_printers() noexcept {
    try {
        std::vector<printer_info> result;
        const DWORD flags = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
        DWORD bytes_needed = 0;
        DWORD count = 0;

        EnumPrintersW(flags, nullptr, 2, nullptr, 0, &bytes_needed, &count);
        if (bytes_needed == 0) {
            return result;
        }

        std::vector<BYTE> buffer(bytes_needed);
        if (!EnumPrintersW(flags, nullptr, 2, buffer.data(), bytes_needed,
                           &bytes_needed, &count)) {
            return result;
        }

        const std::wstring default_printer = get_default_printer_name();
        auto* info = reinterpret_cast<PRINTER_INFO_2W*>(buffer.data());
        result.reserve(count);
        for (DWORD i = 0; i < count; ++i) {
            if (info[i].pPrinterName != nullptr) {
                printer_info entry;
                entry.name = info[i].pPrinterName;
                entry.is_default = (entry.name == default_printer);
                result.push_back(std::move(entry));
            }
        }
        std::sort(result.begin(), result.end(),
                  [](const printer_info& a, const printer_info& b) {
                      if (a.is_default != b.is_default) {
                          return a.is_default > b.is_default;
                      }
                      return a.name < b.name;
                  });
        return result;
    } catch (...) {
        return {};
    }
}

std::vector<paper_info> enumerate_papers(const std::wstring& printer_name) noexcept {
    std::vector<paper_info> papers;
    try {
        if (printer_name.empty()) {
            return papers;
        }
        // Each capability is sized from its OWN required count, never derived
        // from another capability's count.
        const int codes_count = DeviceCapabilitiesW(
            printer_name.c_str(), nullptr, DC_PAPERS, nullptr, nullptr);
        if (codes_count <= 0) {
            return papers;
        }
        std::vector<WORD> codes(static_cast<std::size_t>(codes_count), 0);
        const int codes_got = DeviceCapabilitiesW(
            printer_name.c_str(), nullptr, DC_PAPERS,
            reinterpret_cast<LPWSTR>(codes.data()), nullptr);
        if (codes_got <= 0 || codes_got > codes_count) {
            return papers;
        }

        const int names_count = DeviceCapabilitiesW(
            printer_name.c_str(), nullptr, DC_PAPERNAMES, nullptr, nullptr);
        const int sizes_count = DeviceCapabilitiesW(
            printer_name.c_str(), nullptr, DC_PAPERSIZE, nullptr, nullptr);
        if (names_count <= 0 || sizes_count <= 0) {
            return papers;
        }
        std::vector<wchar_t> names(
            static_cast<std::size_t>(names_count) * kPaperNameChars, L'\0');
        const int names_got = DeviceCapabilitiesW(
            printer_name.c_str(), nullptr, DC_PAPERNAMES, names.data(), nullptr);
        std::vector<POINT> sizes(static_cast<std::size_t>(sizes_count),
                                 POINT{0, 0});
        const int sizes_got = DeviceCapabilitiesW(
            printer_name.c_str(), nullptr, DC_PAPERSIZE,
            reinterpret_cast<LPWSTR>(sizes.data()), nullptr);

        // Pairing is index-based: require every capability to report the exact
        // same entry count and a successful fill.
        if (names_got != codes_got || sizes_got != codes_got) {
            return papers;
        }

        papers.reserve(static_cast<std::size_t>(codes_got));
        for (int i = 0; i < codes_got; ++i) {
            const std::size_t idx = static_cast<std::size_t>(i);
            paper_info pi;
            pi.paper_size = static_cast<short>(codes[idx]);
            // DC_PAPERNAMES slots are fixed 64-WCHAR and not guaranteed
            // null-terminated; read bounded to exactly the slot width.
            const wchar_t* slot = &names[idx * kPaperNameChars];
            std::size_t len = 0;
            while (len < kPaperNameChars && slot[len] != L'\0') {
                ++len;
            }
            pi.name.assign(slot, len);
            pi.width_mm = sizes[idx].x / 10;
            pi.height_mm = sizes[idx].y / 10;
            papers.push_back(std::move(pi));
        }
    } catch (...) {
        papers.clear();
    }
    return papers;
}

std::vector<printer_resolution> enumerate_printer_resolutions(
    const std::wstring& printer_name) noexcept {
    try {
        std::vector<printer_resolution> resolutions;
        if (printer_name.empty()) {
            return resolutions;
        }
        const int count = DeviceCapabilitiesW(printer_name.c_str(), nullptr,
                                              DC_ENUMRESOLUTIONS, nullptr, nullptr);
        if (count <= 0) {
            return resolutions;
        }
        std::vector<LONG> buffer(static_cast<std::size_t>(count) * 2, 0);
        const int got = DeviceCapabilitiesW(
            printer_name.c_str(), nullptr, DC_ENUMRESOLUTIONS,
            reinterpret_cast<LPWSTR>(buffer.data()), nullptr);
        if (got <= 0) {
            return resolutions;
        }
        int pairs = std::min(count, got);
        if (static_cast<std::size_t>(pairs) * 2 > buffer.size()) {
            pairs = static_cast<int>(buffer.size() / 2);
        }
        resolutions.reserve(static_cast<std::size_t>(pairs));
        for (int i = 0; i < pairs; ++i) {
            const LONG x = buffer[static_cast<std::size_t>(i) * 2];
            const LONG y = buffer[static_cast<std::size_t>(i) * 2 + 1];
            if (x > 0 && y > 0) {
                resolutions.push_back(
                    printer_resolution{static_cast<int>(x), static_cast<int>(y)});
            }
        }
        return resolutions;
    } catch (...) {
        return {};
    }
}

bool query_collate_supported(const std::wstring& printer_name) noexcept {
    if (printer_name.empty()) {
        return false;
    }
    return DeviceCapabilitiesW(printer_name.c_str(), nullptr, DC_COLLATE,
                               nullptr, nullptr) > 0;
}

bool query_devmode_print_quality_supported(const std::wstring& printer_name) noexcept {
    try {
        if (printer_name.empty()) {
            return false;
        }
        HANDLE handle = nullptr;
        if (!OpenPrinterW(const_cast<LPWSTR>(printer_name.c_str()), &handle, nullptr)) {
            return false;
        }
        print_printer_handle guard(handle);
        const LONG size = DocumentPropertiesW(nullptr, handle,
                                              const_cast<LPWSTR>(printer_name.c_str()),
                                              nullptr, nullptr, 0);
        if (size <= 0 || static_cast<std::size_t>(size) < sizeof(DEVMODEW)) {
            return false;
        }
        std::vector<BYTE> buffer(static_cast<std::size_t>(size), 0);
        auto* dm = reinterpret_cast<DEVMODEW*>(buffer.data());
        const LONG rc = DocumentPropertiesW(nullptr, handle,
                                            const_cast<LPWSTR>(printer_name.c_str()),
                                            dm, nullptr, DM_OUT_BUFFER);
        if (rc < 0 || !is_valid_devmode_buffer(buffer.data(), buffer.size())) {
            return false;
        }
        constexpr std::size_t kQualityFieldEnd =
            offsetof(DEVMODEW, dmPrintQuality) + sizeof(dm->dmPrintQuality);
        if (dm->dmSize < kQualityFieldEnd) {
            return false;
        }
        const short pq = dm->dmPrintQuality;
        if (pq >= -4 && pq <= -1) {
            return true;
        }
        return pq >= 1 && pq <= 32767;
    } catch (...) {
        return false;
    }
}

printer_capabilities query_printer_capabilities(
    const std::wstring& printer_name,
    std::vector<printer_resolution>* out_resolutions) noexcept {
    try {
        printer_capabilities caps{};
        if (printer_name.empty()) {
            if (out_resolutions != nullptr) {
                out_resolutions->clear();
            }
            return caps;
        }
        caps.color_supported =
            DeviceCapabilitiesW(printer_name.c_str(), nullptr, DC_COLORDEVICE,
                                nullptr, nullptr) > 0;
        caps.duplex_supported =
            DeviceCapabilitiesW(printer_name.c_str(), nullptr, DC_DUPLEX,
                                nullptr, nullptr) > 0;
        std::vector<printer_resolution> resolutions =
            enumerate_printer_resolutions(printer_name);
        caps.quality_supported = is_print_quality_selectable(resolutions);
        if (out_resolutions != nullptr) {
            *out_resolutions = std::move(resolutions);
        }
        caps.devmode_quality_supported =
            query_devmode_print_quality_supported(printer_name);
        caps.collate_supported = query_collate_supported(printer_name);
        return caps;
    } catch (...) {
        if (out_resolutions != nullptr) {
            try {
                out_resolutions->clear();
            } catch (...) {
            }
        }
        return printer_capabilities{};
    }
}

print_devmode query_default_devmode(const std::wstring& printer_name) noexcept {
    try {
        print_devmode out;
        if (printer_name.empty()) {
            return out;
        }
        HANDLE handle = nullptr;
        if (!OpenPrinterW(const_cast<LPWSTR>(printer_name.c_str()), &handle, nullptr)) {
            return out;
        }
        print_printer_handle guard(handle);
        const LONG size = DocumentPropertiesW(nullptr, handle,
                                              const_cast<LPWSTR>(printer_name.c_str()),
                                              nullptr, nullptr, 0);
        if (size <= 0 || static_cast<std::size_t>(size) < sizeof(DEVMODEW)) {
            return out;
        }
        out.bytes.assign(static_cast<std::size_t>(size), 0);
        auto* dm = reinterpret_cast<DEVMODEW*>(out.bytes.data());
        if (DocumentPropertiesW(nullptr, handle,
                                const_cast<LPWSTR>(printer_name.c_str()), dm, nullptr,
                                DM_OUT_BUFFER) < 0 ||
            !is_valid_devmode_buffer(out.bytes.data(), out.bytes.size())) {
            out.bytes.clear();
            return out;
        }
        out.valid = true;
        return out;
    } catch (...) {
        return print_devmode{};
    }
}

void force_single_driver_copy(DEVMODEW* devmode) noexcept {
    if (devmode == nullptr) {
        return;
    }
    if (!devmode_covers_fields(devmode, DM_COPIES)) {
        return;
    }
    devmode->dmCopies = 1;
    devmode->dmFields |= DM_COPIES;
}

bool apply_options_to_devmode(const std::wstring& printer_name,
                              print_devmode& devmode,
                              const print_devmode_request& request,
                              const printer_capabilities& caps,
                              const std::vector<printer_resolution>& resolutions,
                              const std::vector<paper_info>& papers) noexcept {
    try {
    DEVMODEW* dm = as_devmode_mut(devmode);
    if (dm == nullptr) {
        return false;
    }
    (void)printer_name;
    // Paper: only values present on this printer are applied.
    std::vector<short> codes;
    codes.reserve(papers.size());
    for (const auto& p : papers) {
        codes.push_back(p.paper_size);
    }
    const short effective_paper =
        resolve_effective_paper_size(request.paper_size, codes);
    if (effective_paper != 0 && devmode_covers_fields(dm, DM_PAPERSIZE)) {
        dm->dmPaperSize = effective_paper;
        dm->dmFields |= DM_PAPERSIZE;
    }
    // Color, gated on DC_COLORDEVICE.
    const auto effective_color =
        resolve_effective_color_mode(request.color, caps.color_supported);
    if (should_apply_color_mode(effective_color) &&
        devmode_covers_fields(dm, DM_COLOR)) {
        dm->dmColor = to_dm_color(effective_color);
        dm->dmFields |= DM_COLOR;
    }
    // Duplex, gated on DC_DUPLEX.
    const auto effective_duplex =
        resolve_effective_duplex_mode(request.duplex, caps.duplex_supported);
    if (should_apply_duplex_mode(effective_duplex) &&
        devmode_covers_fields(dm, DM_DUPLEX)) {
        dm->dmDuplex = to_dm_duplex(effective_duplex);
        dm->dmFields |= DM_DUPLEX;
    }
    // Print quality: explicit numeric DPI wins, else numeric DPI list, else
    // symbolic fallback.
    if (request.quality_dpi_x > 0 && request.quality_dpi_y > 0) {
        const printer_resolution explicit_resolution{
            static_cast<int>(request.quality_dpi_x),
            static_cast<int>(request.quality_dpi_y)};
        if (is_dm_resolution_applicable(explicit_resolution) &&
            devmode_covers_fields(dm, DM_PRINTQUALITY)) {
            dm->dmPrintQuality = to_dm_print_quality_x(explicit_resolution);
            dm->dmFields |= DM_PRINTQUALITY;
            if (devmode_covers_fields(dm, DM_YRESOLUTION)) {
                dm->dmYResolution = static_cast<short>(
                    to_dm_y_resolution(explicit_resolution));
                dm->dmFields |= DM_YRESOLUTION;
            }
        }
    } else if (is_print_quality_selectable(resolutions)) {
        const auto selected =
            select_print_resolution(resolutions, request.quality);
        if (selected.has_value() &&
            is_dm_resolution_applicable(*selected) &&
            devmode_covers_fields(dm, DM_PRINTQUALITY)) {
            dm->dmPrintQuality = to_dm_print_quality_x(*selected);
            dm->dmFields |= DM_PRINTQUALITY;
            if (devmode_covers_fields(dm, DM_YRESOLUTION)) {
                dm->dmYResolution =
                    static_cast<short>(to_dm_y_resolution(*selected));
                dm->dmFields |= DM_YRESOLUTION;
            }
        }
    } else if (caps.devmode_quality_supported &&
               devmode_covers_fields(dm, DM_PRINTQUALITY)) {
        dm->dmPrintQuality = to_dm_print_quality_symbolic(request.quality);
        dm->dmFields |= DM_PRINTQUALITY;
        if (devmode_covers_fields(dm, DM_YRESOLUTION)) {
            dm->dmFields &= ~static_cast<DWORD>(DM_YRESOLUTION);
        }
    }
    // Explicit orientation only; automatic resolution happens per job.
    if (request.orientation == print_orientation::portrait &&
        devmode_covers_fields(dm, DM_ORIENTATION)) {
        dm->dmOrientation = k_dm_orient_portrait;
        dm->dmFields |= DM_ORIENTATION;
    } else if (request.orientation == print_orientation::landscape &&
               devmode_covers_fields(dm, DM_ORIENTATION)) {
        dm->dmOrientation = k_dm_orient_landscape;
        dm->dmFields |= DM_ORIENTATION;
    }
    return true;
    } catch (...) {
        return false;
    }
}

print_target_metrics query_target_metrics(const std::wstring& printer_name,
                                          const print_devmode& devmode) noexcept {
    print_target_metrics metrics{};
    if (printer_name.empty()) {
        return metrics;
    }
    const DEVMODEW* dm = as_devmode(devmode);
    HDC hdc = CreateICW(L"WINSPOOL", printer_name.c_str(), nullptr,
                        const_cast<DEVMODEW*>(dm));
    if (hdc == nullptr) {
        return metrics;
    }
    print_dc_handle guard(hdc);
    metrics.dpi_x = GetDeviceCaps(hdc, LOGPIXELSX);
    metrics.dpi_y = GetDeviceCaps(hdc, LOGPIXELSY);
    metrics.physical_width = GetDeviceCaps(hdc, PHYSICALWIDTH);
    metrics.physical_height = GetDeviceCaps(hdc, PHYSICALHEIGHT);
    metrics.printable_width = GetDeviceCaps(hdc, HORZRES);
    metrics.printable_height = GetDeviceCaps(hdc, VERTRES);
    metrics.hardware_margin_left = GetDeviceCaps(hdc, PHYSICALOFFSETX);
    metrics.hardware_margin_top = GetDeviceCaps(hdc, PHYSICALOFFSETY);
    if (metrics.dpi_x <= 0 || metrics.dpi_y <= 0 ||
        metrics.printable_width <= 0 || metrics.printable_height <= 0) {
        // Fallback 300 DPI A4 metrics (never invent caps from a broken DC).
        metrics = print_target_metrics{};
    }
    return metrics;
}

print_properties_result prompt_printer_properties(
    HWND owner, const std::wstring& printer_name,
    const print_devmode& devmode,
    std::vector<std::uint8_t>& out_bytes) noexcept {
    try {
        if (printer_name.empty()) {
            return print_properties_result::error;
        }
        HANDLE handle = nullptr;
        if (!OpenPrinterW(const_cast<LPWSTR>(printer_name.c_str()), &handle,
                          nullptr)) {
            return print_properties_result::error;
        }
        print_printer_handle guard(handle);

        const LONG size = DocumentPropertiesW(
            owner, handle, const_cast<LPWSTR>(printer_name.c_str()), nullptr,
            nullptr, 0);
        if (size <= 0 || static_cast<std::size_t>(size) < sizeof(DEVMODEW)) {
            return print_properties_result::error;
        }
        const std::size_t buffer_size = static_cast<std::size_t>(size);

        // Input DEVMODE: the current valid buffer if available, otherwise the
        // driver default. Never pass a truncated/inconsistent buffer.
        std::vector<BYTE> input(buffer_size, 0);
        bool have_input = false;
        if (is_valid_devmode(devmode) && devmode.bytes.size() <= buffer_size) {
            std::memcpy(input.data(), devmode.bytes.data(),
                        devmode.bytes.size());
            have_input = is_valid_devmode_buffer(input.data(), input.size());
        }
        if (!have_input) {
            input.assign(buffer_size, 0);
            if (DocumentPropertiesW(
                    nullptr, handle,
                    const_cast<LPWSTR>(printer_name.c_str()),
                    reinterpret_cast<DEVMODEW*>(input.data()), nullptr,
                    DM_OUT_BUFFER) < 0 ||
                !is_valid_devmode_buffer(input.data(), input.size())) {
                return print_properties_result::error;
            }
        }

        std::vector<BYTE> output(buffer_size, 0);
        std::memcpy(output.data(), input.data(), input.size());
        const LONG rc = DocumentPropertiesW(
            owner, handle, const_cast<LPWSTR>(printer_name.c_str()),
            reinterpret_cast<DEVMODEW*>(output.data()),
            reinterpret_cast<DEVMODEW*>(input.data()),
            DM_IN_PROMPT | DM_IN_BUFFER | DM_OUT_BUFFER);
        if (rc == IDOK) {
            if (!is_valid_devmode_buffer(output.data(), output.size())) {
                return print_properties_result::error;
            }
            out_bytes.assign(output.begin(), output.end());
            return print_properties_result::applied;
        }
        if (rc == IDCANCEL) {
            return print_properties_result::cancelled;
        }
        return print_properties_result::error;
    } catch (...) {
        return print_properties_result::error;
    }
}

std::wstring print_error_message(print_error error,
                                 std::wstring_view detail) noexcept {
    try {
        UINT head_id = 0;
        switch (error) {
            case print_error::none:
            case print_error::cancelled:
                return {};
            case print_error::invalid_request:
                head_id = IDS_PRINT_ERR_INVALID;
                break;
            case print_error::admission_denied:
                head_id = IDS_PRINT_ERR_ADMISSION;
                break;
            case print_error::acquire_failed:
                head_id = IDS_PRINT_ERR_ACQUIRE;
                break;
            case print_error::materialize_failed:
                head_id = IDS_PRINT_ERR_MATERIALIZE;
                break;
            case print_error::invalid_caps:
                head_id = IDS_PRINT_ERR_CAPS;
                break;
            case print_error::spool_failed:
                head_id = IDS_PRINT_ERR_SPOOL;
                break;
        }
        std::wstring message = viewer_string(head_id);
        if (!detail.empty()) {
            constexpr std::size_t kMaxDetail = 512;
            const std::wstring_view bounded =
                detail.size() > kMaxDetail ? detail.substr(0, kMaxDetail) : detail;
            message += L"\n\n";
            message += bounded;
        }
        return message;
    } catch (...) {
        return {};
    }
}

}  // namespace oz::viewer
