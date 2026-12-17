// oz/viewer/print_worker.hpp - dialog-owned print job worker.
//
// - prepare_print_pixels: source acquisition (stable-identity file read),
//   full-res decode, Editing-ON materialize / Editing-OFF fail-closed gate,
//   compose PBGRA8 over opaque white to a validated BGR24 DIB.
// - make_preview_thumbnail_from_source: same source path, then white-matted
//   BGR24 area-average downscale (<= max_dim, never upscale).
// - run_print_job: one job over an injectable GDI seam (CreateDC/DeleteDC/
//   GetDeviceCaps/StartDoc/StartPage/StretchDIBits/EndPage/EndDoc/AbortDoc).
//   Software copies/collation via build_collated_sheet_sequence; driver
//   copies forced to 1; per-sheet layout via pure print_layout math; all GDI
//   resources released on every path; cooperative cancel between steps with
//   AbortDoc after StartDoc.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "edit_controller.hpp"
#include "print_job.hpp"
#include "print_layout.hpp"
#include "oz/viewer_core/cache.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace oz::viewer {

// Immutable source request (logical copy of the old print_work_request, minus
// the transferred HDC).
struct print_source_spec {
    std::uint64_t document_instance_id = 0;
    std::uint64_t diagnostic_revision = 0;
    std::uint64_t document_generation = 0;

    // Retained immutable source supplied by the UI when available.
    std::shared_ptr<const edit_source_buffer> existing_source;

    // Presented decoded image shared without copying (Editing-OFF fast path
    // and other callers that already hold canonical PBGRA8). Consumed
    // directly when existing_source is absent.
    std::shared_ptr<const oz::viewer_core::decoded_image_data> existing_decoded;

    // Otherwise the worker acquires a full-resolution immutable source from
    // the original file (source-only decode; never a materialized edit result).
    bool needs_source_acquisition = false;
    std::filesystem::path source_path;
    std::uint64_t expected_file_size = 0;
    std::uint64_t expected_last_write_time = 0;
    oz::viewer_core::edit_dimensions expected_dimensions{};

    // Copied active command sequence captured on the UI thread.
    std::vector<oz::viewer_core::edit_command> commands;
    std::size_t memory_budget = 0;
};

// Acquires/materializes the print pixels exactly once from the immutable
// canonical source (same gates as the old worker: stable-identity read,
// dimension match, Editing-ON materialize, Editing-OFF fail-closed, compose
// over white). On failure returns an invalid DIB and sets `detail`.
[[nodiscard]] print_bgr24_dib prepare_print_pixels(
    const print_source_spec& spec, const std::function<bool()>& cancel_check,
    std::string& detail) noexcept;

// Same source path as prepare_print_pixels, but outputs a preview thumbnail:
// white-matted BGR24 area-average downscale with max_dim (<=256 default).
// Optional out-params report the post-edit prepared image dimensions (full
// resolution, after edit materialization) even when the thumbnail fails.
[[nodiscard]] print_bgr24_dib make_preview_thumbnail_from_source(
    const print_source_spec& spec, std::int32_t max_dim,
    const std::function<bool()>& cancel_check, std::string& detail,
    std::int32_t* out_width_px = nullptr,
    std::int32_t* out_height_px = nullptr) noexcept;

struct print_job_options {
    print_scale_mode scale_mode = print_scale_mode::fit;
    print_orientation orientation = print_orientation::automatic;
    int copies = 1;
    int pages_per_sheet = k_default_pages_per_sheet;
    print_color_mode color = print_color_mode::printer_default;
    print_duplex_mode duplex = print_duplex_mode::printer_default;
    print_quality_mode quality = k_default_print_quality;
    // Explicit numeric resolution (DPI); when both > 0 the worker writes
    // dmPrintQuality/dmYResolution (coverage-checked via dmSize). 0 keeps the
    // existing prepared-DEVMODE/symbolic behavior untouched.
    std::int32_t quality_dpi_x = 0;
    std::int32_t quality_dpi_y = 0;
    print_collation_mode collation = k_default_print_collation;
};

// Full job request: source + printer + prepared DEVMODE + options + natural
// image geometry/DPI (Actual Size uses embedded DPI with 96 fallback).
struct print_job_request {
    print_source_spec source;
    std::wstring printer_name;
    std::vector<std::uint8_t> devmode;  // DEVMODEW bytes or empty
    print_job_options options;
    int image_width_px = 0;
    int image_height_px = 0;
    double dpi_x = 96.0;
    double dpi_y = 96.0;
};

// Progress callback: {current_sheet, total_sheets}. {0, total} means
// "spooling" (job started, no sheet yet); i>=1 means printing sheet i.
struct print_job_progress {
    int current_sheet = 0;
    int total_sheets = 0;
};

struct print_job_result {
    bool ok = false;
    bool canceled = false;
    print_error error = print_error::none;
    std::string detail;
    int pages = 0;   // image pages actually printed
    int sheets = 0;  // physical sheets actually printed
};

// Injectable GDI/spooler calls. Production binds these to the real functions;
// tests bind recording fakes. Never throws by contract; a null entry is
// treated as a failure of that step.
struct print_job_api_seam {
    std::function<HDC(const std::wstring&, const void*)> create_dc;
    std::function<void(HDC)> delete_dc;
    std::function<int(HDC, int)> get_device_caps;
    std::function<int(HDC, const std::wstring&)> start_doc;  // job id > 0 or <= 0
    std::function<int(HDC)> start_page;
    std::function<int(HDC, int, int, int, int, int, int, int, int, const void*,
                      const void*, unsigned int, unsigned long)> stretch_dibits;
    std::function<int(HDC)> end_page;
    std::function<int(HDC)> end_doc;
    std::function<int(HDC)> abort_doc;
    // Cell clipping for N-up (SaveDC/IntersectClipRect/RestoreDC).
    std::function<int(HDC)> save_dc;
    std::function<int(HDC, int, int, int, int)> intersect_clip_rect;
    std::function<int(HDC, int)> restore_dc;
};

// Real-GDI/winspool seam (CreateDCW/L"WINSPOOL", StartDocW, ...).
print_job_api_seam default_print_job_api_seam() noexcept;

// Runs one print job synchronously on the calling thread (dialog-owned
// worker thread). Layout/natural-size/placement use the materialized BGR24
// DIB's actual post-edit width/height with the request DPI. All allocations
// (pixels, DEVMODE copy, sheet schedule, rotated DIB) happen within the
// aggregate memory budget before StartDoc. Cancel is checked around every
// sheet step and right before EndDoc; any cancel/failure after StartDoc runs
// AbortDoc; the DC is released on every path. Copies and collation are
// delivered by software sheet sequencing with driver copies forced to 1.
[[nodiscard]] print_job_result run_print_job(
    const print_job_request& request,
    const std::function<bool()>& cancel_check,
    const std::function<void(const print_job_progress&)>& progress_cb = {},
    const print_job_api_seam& seam = default_print_job_api_seam()) noexcept;

}  // namespace oz::viewer
