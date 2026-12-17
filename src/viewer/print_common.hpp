// oz/viewer/print_common.hpp - Win32 spooler/GDI printer plumbing (no UI):
// printer/paper/capability enumeration, DEVMODE query/apply/properties prompt,
// printer metrics via CreateICW+GetDeviceCaps, printer-DC creation with RAII
// handles, and print-error message mapping. Pure capability/DEVMODE value
// mapping lives in print_layout.hpp; this module only calls Win32.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winspool.h>

#include "print_job.hpp"
#include "print_layout.hpp"

#include <cstdint>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace oz::viewer {

struct printer_info {
    std::wstring name;
    bool is_default = false;
};

struct paper_info {
    std::wstring name;
    short paper_size = 0;  // DMPAPER_* constant (0 = printer default)
    int width_mm = 0;
    int height_mm = 0;
};

// Actual selected-printer capabilities (queried, never invented). All default
// to false when the printer name is empty or the driver reports nothing.
struct printer_capabilities {
    bool color_supported = false;
    bool duplex_supported = false;
    bool quality_supported = false;          // >= 2 distinct positive resolutions
    bool devmode_quality_supported = false;  // usable default-DEVMODE quality control
    bool collate_supported = false;          // DC_COLLATE (informational)
};

// DEVMODE option request. Paper 0 = printer default; printer_default color/
// duplex leave the corresponding DEVMODE fields untouched; orientation
// automatic means "leave DM_ORIENTATION unset here" (resolved per job).
struct print_devmode_request {
    short paper_size = 0;
    print_color_mode color = print_color_mode::printer_default;
    print_duplex_mode duplex = print_duplex_mode::printer_default;
    print_quality_mode quality = k_default_print_quality;
    // Explicit numeric resolution (DPI). When both > 0 these win over the
    // symbolic/preset quality selection and set dmPrintQuality +
    // dmYResolution (DM_PRINTQUALITY | DM_YRESOLUTION); 0 keeps the legacy
    // resolution-list / symbolic-preset behavior.
    std::int32_t quality_dpi_x = 0;
    std::int32_t quality_dpi_y = 0;
    print_orientation orientation = print_orientation::automatic;
};

std::wstring get_default_printer_name() noexcept;
std::vector<printer_info> enumerate_printers() noexcept;
std::vector<paper_info> enumerate_papers(const std::wstring& printer_name) noexcept;
std::vector<printer_resolution> enumerate_printer_resolutions(
    const std::wstring& printer_name) noexcept;
// When out_resolutions is non-null, the single DC_ENUMRESOLUTIONS query feeds
// both quality_supported and *out_resolutions (no duplicate enumeration).
printer_capabilities query_printer_capabilities(
    const std::wstring& printer_name,
    std::vector<printer_resolution>* out_resolutions = nullptr) noexcept;
bool query_collate_supported(const std::wstring& printer_name) noexcept;
bool query_devmode_print_quality_supported(const std::wstring& printer_name) noexcept;

// Owned DEVMODEW bytes (empty when unavailable).
struct print_devmode {
    bool valid = false;
    std::vector<std::uint8_t> bytes;  // DEVMODEW-compatible buffer
};

// DEVMODE buffer contract: at least sizeof(DEVMODEW) bytes, dmSize covers the
// public fields we touch, and dmSize + dmDriverExtra fits in buffer_bytes
// (overflow-safe). Null/short/inconsistent buffers are rejected.
bool is_valid_devmode_buffer(const void* buffer, std::size_t buffer_bytes) noexcept;
bool is_valid_devmode(const print_devmode& devmode) noexcept;

print_devmode query_default_devmode(const std::wstring& printer_name) noexcept;

// Applies the user options to a DEVMODE buffer through the pure print_layout
// mappings, capability-gated (color/duplex/quality) and paper-guarded against
// the enumerated paper list. Returns false when the buffer is invalid.
// Collation/copy count are never applied here: copies are forced to 1
// (force_single_driver_copy) and copy order is delivered by software sheets.
bool apply_options_to_devmode(const std::wstring& printer_name,
                              print_devmode& devmode,
                              const print_devmode_request& request,
                              const printer_capabilities& caps,
                              const std::vector<printer_resolution>& resolutions,
                              const std::vector<paper_info>& papers) noexcept;

// Pins dmCopies=1 with DM_COPIES so the driver never multiplies the job
// (software copies/collation own emission order). Null-safe.
void force_single_driver_copy(DEVMODEW* devmode) noexcept;

// Dialog-path target metrics from CreateICW(L"WINSPOOL")+GetDeviceCaps. On
// failure or invalid caps returns the fallback 300 DPI A4 metrics
// (2480x3508 physical, 2400x3400 printable, margins 40/54).
print_target_metrics query_target_metrics(const std::wstring& printer_name,
                                          const print_devmode& devmode) noexcept;

// DocumentPropertiesW(DM_IN_PROMPT|DM_IN_BUFFER|DM_OUT_BUFFER) driver prompt
// with pDevModeOutput=buffer and pDevModeInput=current DEVMODE. Returns
// applied (driver returned IDOK; out_bytes holds updated bytes), cancelled
// (IDCANCEL; keep prior DEVMODE, not an error), or error (rc < 0 / open fail).
enum class print_properties_result {
    applied,
    cancelled,
    error
};

print_properties_result prompt_printer_properties(
    HWND owner, const std::wstring& printer_name,
    const print_devmode& devmode,
    std::vector<std::uint8_t>& out_bytes) noexcept;

// RAII printer DC (DeleteDC on destruction; move-only).
class print_dc_handle {
public:
    print_dc_handle() noexcept = default;
    explicit print_dc_handle(HDC hdc) noexcept : hdc_(hdc) {}
    ~print_dc_handle() noexcept { reset(); }
    print_dc_handle(const print_dc_handle&) = delete;
    print_dc_handle& operator=(const print_dc_handle&) = delete;
    print_dc_handle(print_dc_handle&& other) noexcept : hdc_(other.hdc_) {
        other.hdc_ = nullptr;
    }
    print_dc_handle& operator=(print_dc_handle&& other) noexcept {
        if (this != &other) {
            reset();
            hdc_ = other.hdc_;
            other.hdc_ = nullptr;
        }
        return *this;
    }
    [[nodiscard]] HDC get() const noexcept { return hdc_; }
    [[nodiscard]] explicit operator bool() const noexcept { return hdc_ != nullptr; }
    HDC release() noexcept {
        HDC h = hdc_;
        hdc_ = nullptr;
        return h;
    }
    void reset(HDC hdc = nullptr) noexcept {
        if (hdc_ != nullptr) {
            DeleteDC(hdc_);
        }
        hdc_ = hdc;
    }

private:
    HDC hdc_ = nullptr;
};

// RAII printer handle (ClosePrinter on destruction; move-only).
class print_printer_handle {
public:
    print_printer_handle() noexcept = default;
    explicit print_printer_handle(HANDLE handle) noexcept : handle_(handle) {}
    ~print_printer_handle() noexcept { reset(); }
    print_printer_handle(const print_printer_handle&) = delete;
    print_printer_handle& operator=(const print_printer_handle&) = delete;
    print_printer_handle(print_printer_handle&& other) noexcept
        : handle_(other.handle_) {
        other.handle_ = nullptr;
    }
    print_printer_handle& operator=(print_printer_handle&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }
    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] explicit operator bool() const noexcept {
        return handle_ != nullptr;
    }
    void reset(HANDLE handle = nullptr) noexcept {
        if (handle_ != nullptr) {
            ClosePrinter(handle_);
        }
        handle_ = handle;
    }

private:
    HANDLE handle_ = nullptr;
};

// Presentation message for a worker print_error (+ optional bounded detail).
// Returns an empty string for none/cancelled (quiet paths).
[[nodiscard]] std::wstring print_error_message(print_error error,
                                               std::wstring_view detail) noexcept;

}  // namespace oz::viewer
