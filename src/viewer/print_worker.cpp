// oz/viewer/print_worker.cpp - dialog-owned print job worker implementation.
// Source acquisition/materialization mirrors the previous print worker;
// spooling uses the new pure print_layout math over an injectable GDI seam.
#include "print_worker.hpp"

#include "print_common.hpp"
#include "source_identity.hpp"
#include "viewer_strings.hpp"
#include "oz/viewer_core/codec.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wingdi.h>

#include <cmath>
#include <cstddef>
#include <cstring>
#include <span>

#if OZVIEWER_ENABLE_EDITING
#include "oz/viewer_core/edit_pipeline.hpp"
#endif

namespace oz::viewer {

namespace {

// Admission policy mirror for the composed DIB when the caller passes no
// budget (Editing-OFF always passes 0): min(1 GiB, available physical / 4),
// 256 MiB fallback. Same numbers as the Stage 5 admission policy.
std::size_t print_default_memory_budget() noexcept {
    constexpr std::uint64_t kCap = 1024ull * 1024ull * 1024ull;  // 1 GiB
    MEMORYSTATUSEX mem_status{};
    mem_status.dwLength = sizeof(mem_status);
    if (GlobalMemoryStatusEx(&mem_status)) {
        const std::uint64_t quarter = mem_status.ullAvailPhys / 4ull;
        return static_cast<std::size_t>(quarter < kCap ? quarter : kCap);
    }
    return 256ull * 1024ull * 1024ull;
}

// Retained caller-owned source bytes that coexist with the print DIB for the
// job's lifetime (used for aggregate rotation admission).
std::uint64_t retained_source_bytes(const print_source_spec& spec) noexcept {
    if (spec.existing_source && spec.existing_source->is_valid()) {
        return static_cast<std::uint64_t>(spec.existing_source->pixels.size());
    }
    if (spec.existing_decoded) {
        return static_cast<std::uint64_t>(spec.existing_decoded->pixels.size());
    }
    return 0;
}

bool call_cancel(const std::function<bool()>& cancel_check) noexcept {
    try {
        return static_cast<bool>(cancel_check) && cancel_check();
    } catch (...) {
        return false;
    }
}

void call_progress(
    const std::function<void(const print_job_progress&)>& progress_cb,
    int current_sheet, int total_sheets) noexcept {
    if (!static_cast<bool>(progress_cb)) {
        return;
    }
    try {
        progress_cb(print_job_progress{current_sheet, total_sheets});
    } catch (...) {
    }
}

int call_cap(const print_job_api_seam& seam, HDC hdc, int index) noexcept {
    try {
        if (static_cast<bool>(seam.get_device_caps)) {
            return seam.get_device_caps(hdc, index);
        }
    } catch (...) {
    }
    return 0;
}

}  // namespace

print_bgr24_dib prepare_print_pixels(
    const print_source_spec& spec,
    const std::function<bool()>& cancel_check, std::string& detail) noexcept {
    detail.clear();
    try {
        std::shared_ptr<const edit_source_buffer> source = spec.existing_source;
        const oz::viewer_core::decoded_image_data* decoded_direct = nullptr;

        auto decoded_is_usable =
            [](const oz::viewer_core::decoded_image_data& img) noexcept {
                if (img.width <= 0 || img.height <= 0 || img.width > 65535 ||
                    img.height > 65535) {
                    return false;
                }
                if (img.stride < img.width * 4) {
                    return false;
                }
                return img.pixels.size() >=
                       static_cast<std::size_t>(img.stride) *
                           static_cast<std::size_t>(img.height);
            };

        if (source && !source->is_valid()) {
            source.reset();
        }
        // Share the caller's decoded pixels directly when no immutable
        // edit_source_buffer is supplied (no vector copy).
        if (!source && spec.existing_decoded &&
            decoded_is_usable(*spec.existing_decoded)) {
            decoded_direct = spec.existing_decoded.get();
        }

        // Optional source-only full-resolution acquisition: an immutable
        // decode of the original file, never a materialized edit result.
        if (!source && decoded_direct == nullptr &&
            spec.needs_source_acquisition) {
            std::vector<std::uint8_t> encoded;
            std::string read_error;
            std::uint64_t stable_size = 0;
            std::uint64_t stable_write = 0;
            if (!read_file_stable_identity(spec.source_path, encoded,
                                           spec.expected_file_size,
                                           spec.expected_last_write_time,
                                           stable_size, stable_write, read_error,
                                           cancel_check)) {
                if (call_cancel(cancel_check)) {
                    print_bgr24_dib out;
                    out.error = print_error::cancelled;
                    detail = "cancelled during source acquisition";
                    return out;
                }
                print_bgr24_dib out;
                out.error = print_error::acquire_failed;
                detail = read_error.empty() ? "source acquisition failed"
                                            : read_error;
                return out;
            }
            if (call_cancel(cancel_check)) {
                print_bgr24_dib out;
                out.error = print_error::cancelled;
                detail = "cancelled after source acquisition";
                return out;
            }
            auto decoded = oz::viewer_core::decode_image(
                encoded.data(), encoded.size(), 1);
            if (decoded.error != oz::viewer_core::codec_error::none) {
                print_bgr24_dib out;
                out.error = print_error::acquire_failed;
                detail = decoded.detail.empty() ? "full-resolution decode failed"
                                                : decoded.detail;
                return out;
            }
            auto buffer = std::make_shared<edit_source_buffer>();
            buffer->document_instance_id = spec.document_instance_id;
            buffer->source_path = spec.source_path;
            buffer->file_size = stable_size;
            buffer->last_write_time = stable_write;
            buffer->dimensions = {decoded.image.width, decoded.image.height};
            buffer->stride = decoded.image.stride;
            buffer->pixels = std::move(decoded.image.pixels);
            buffer->dpi_x = decoded.image.dpi_x;
            buffer->dpi_y = decoded.image.dpi_y;

            if (spec.expected_dimensions.is_valid() &&
                buffer->dimensions != spec.expected_dimensions) {
                print_bgr24_dib out;
                out.error = print_error::acquire_failed;
                detail = "decoded source dimensions do not match document metadata";
                return out;
            }
            source = std::move(buffer);
        }

        if (!source && decoded_direct == nullptr) {
            print_bgr24_dib out;
            out.error = print_error::invalid_request;
            detail = "no valid immutable source available for printing";
            return out;
        }
        if (call_cancel(cancel_check)) {
            print_bgr24_dib out;
            out.error = print_error::cancelled;
            detail = "cancelled before edit materialization";
            return out;
        }

        // Materialize the captured command sequence exactly once into
        // canonical PBGRA8. The source and caller state are never mutated.
        const std::uint8_t* pbgr_pixels = nullptr;
        std::int32_t pbgr_width = 0;
        std::int32_t pbgr_height = 0;
        std::int32_t pbgr_stride = 0;
        std::vector<std::uint8_t> materialized;
        if (spec.commands.empty()) {
            if (source) {
                pbgr_pixels = source->pixels.data();
                pbgr_width = source->dimensions.width;
                pbgr_height = source->dimensions.height;
                pbgr_stride = source->stride;
            } else {
                pbgr_pixels = decoded_direct->pixels.data();
                pbgr_width = decoded_direct->width;
                pbgr_height = decoded_direct->height;
                pbgr_stride = decoded_direct->stride;
            }
        } else {
#if OZVIEWER_ENABLE_EDITING
            oz::viewer_core::edit_source_view src_view;
            if (source) {
                src_view = source->make_view();
            } else {
                src_view.pixels = std::span<const std::uint8_t>(
                    decoded_direct->pixels.data(),
                    static_cast<std::size_t>(decoded_direct->stride) *
                        static_cast<std::size_t>(decoded_direct->height));
                src_view.dimensions = {decoded_direct->width,
                                       decoded_direct->height};
                src_view.stride = decoded_direct->stride;
            }
            const std::size_t budget = spec.memory_budget > 0
                                           ? spec.memory_budget
                                           : print_default_memory_budget();
            auto mat_res = oz::viewer_core::materialize_edits(
                src_view,
                std::span<const oz::viewer_core::edit_command>(
                    spec.commands.data(), spec.commands.size()),
                budget);
            if (mat_res.error != oz::viewer_core::edit_pipeline_error::none) {
                print_bgr24_dib out;
                out.error = print_error::materialize_failed;
                detail = mat_res.detail.empty() ? "edit materialization failed"
                                                : mat_res.detail;
                return out;
            }
            materialized = std::move(mat_res.pixels);
            pbgr_width = mat_res.dimensions.width;
            pbgr_height = mat_res.dimensions.height;
            pbgr_stride = mat_res.stride;
            pbgr_pixels = materialized.data();
#else
            // Editing-OFF builds exclude the edit pipeline; fail closed
            // without linking the materialization engine.
            print_bgr24_dib out;
            out.error = print_error::invalid_request;
            detail = "edit commands not supported when editing is disabled";
            return out;
#endif
        }

        // Aggregate admission for the DIB allocation: the composed DIB
        // coexists with the live source pixels (retained by the caller or
        // acquired locally) and any edit-materialized PBGRA8 buffer, so those
        // bytes are deducted from the same budget to bound the pipeline peak.
        const std::uint64_t live_source_bytes =
            source ? static_cast<std::uint64_t>(source->pixels.size())
                   : (decoded_direct != nullptr
                          ? static_cast<std::uint64_t>(
                                decoded_direct->pixels.size())
                          : 0ull);
        const std::uint64_t coexist_bytes =
            live_source_bytes +
            static_cast<std::uint64_t>(materialized.size());
        const std::size_t budget = spec.memory_budget > 0
                                       ? spec.memory_budget
                                       : print_default_memory_budget();
        std::size_t dib_budget = budget;
        if (budget > 0) {
            if (coexist_bytes >= static_cast<std::uint64_t>(budget)) {
                // No positive budget remains for the DIB; a zero budget would
                // mean unbounded in compose, so pass the smallest positive
                // budget and let compose validate dimensions before rejecting.
                dib_budget = 1;
            } else {
                dib_budget =
                    budget - static_cast<std::size_t>(coexist_bytes);
            }
        }
        print_bgr24_dib dib = compose_pbgra_over_white_to_bgr24(
            pbgr_pixels, pbgr_width, pbgr_height, pbgr_stride, dib_budget);
        materialized.clear();
        materialized.shrink_to_fit();
        if (!dib.is_valid()) {
            if (dib.error == print_error::admission_denied) {
                detail = "print image exceeds the memory budget";
            } else if (dib.error == print_error::invalid_request) {
                detail = "invalid print image dimensions";
            } else {
                detail = "print image composition failed";
            }
            return dib;
        }
        if (call_cancel(cancel_check)) {
            print_bgr24_dib out;
            out.error = print_error::cancelled;
            detail = "cancelled after image composition";
            return out;
        }
        return dib;
    } catch (...) {
        print_bgr24_dib out;
        out.error = print_error::materialize_failed;
        detail = "print image preparation failed";
        return out;
    }
}

print_bgr24_dib make_preview_thumbnail_from_source(
    const print_source_spec& spec, std::int32_t max_dim,
    const std::function<bool()>& cancel_check, std::string& detail,
    std::int32_t* out_width_px, std::int32_t* out_height_px) noexcept {
    try {
        if (out_width_px != nullptr) {
            *out_width_px = 0;
        }
        if (out_height_px != nullptr) {
            *out_height_px = 0;
        }
        print_bgr24_dib prepared = prepare_print_pixels(spec, cancel_check, detail);
        if (!prepared.is_valid()) {
            return prepared;
        }
        // Post-edit materialized dimensions are authoritative for layout.
        if (out_width_px != nullptr) {
            *out_width_px = prepared.width;
        }
        if (out_height_px != nullptr) {
            *out_height_px = prepared.height;
        }
        print_bgr24_dib thumb = make_print_preview_thumbnail_from_bgr24(
            prepared, max_dim, 0, cancel_check);
        if (!thumb.is_valid() && thumb.error == print_error::cancelled) {
            detail = "preview thumbnail preparation cancelled";
            return thumb;
        }
        if (!thumb.is_valid() && thumb.error == print_error::invalid_request) {
            detail = "preview thumbnail preparation failed";
        }
        return thumb;
    } catch (...) {
        if (out_width_px != nullptr) {
            *out_width_px = 0;
        }
        if (out_height_px != nullptr) {
            *out_height_px = 0;
        }
        print_bgr24_dib out;
        out.error = print_error::materialize_failed;
        return out;
    }
}

print_job_api_seam default_print_job_api_seam() noexcept {
    print_job_api_seam seam;
    try {
        seam.create_dc = [](const std::wstring& printer_name,
                            const void* devmode) -> HDC {
            return CreateDCW(L"WINSPOOL", printer_name.c_str(), nullptr,
                             const_cast<DEVMODEW*>(
                                 static_cast<const DEVMODEW*>(devmode)));
        };
        seam.delete_dc = [](HDC hdc) noexcept {
            if (hdc != nullptr) {
                DeleteDC(hdc);
            }
        };
        seam.get_device_caps = [](HDC hdc, int index) noexcept -> int {
            return GetDeviceCaps(hdc, index);
        };
        seam.start_doc = [](HDC hdc, const std::wstring& doc_name) noexcept -> int {
            DOCINFOW info{};
            info.cbSize = sizeof(info);
            info.lpszDocName = doc_name.c_str();
            return StartDocW(hdc, &info);
        };
        seam.start_page = [](HDC hdc) noexcept -> int { return StartPage(hdc); };
        seam.stretch_dibits = [](HDC hdc, int dest_x, int dest_y, int dest_w,
                                 int dest_h, int src_x, int src_y, int src_w,
                                 int src_h, const void* bits, const void* bmi,
                                 unsigned int usage, unsigned long rop) noexcept
            -> int {
            return StretchDIBits(hdc, dest_x, dest_y, dest_w, dest_h, src_x,
                                 src_y, src_w, src_h, bits,
                                 static_cast<const BITMAPINFO*>(bmi), usage, rop);
        };
        seam.end_page = [](HDC hdc) noexcept -> int { return EndPage(hdc); };
        seam.end_doc = [](HDC hdc) noexcept -> int { return EndDoc(hdc); };
        seam.abort_doc = [](HDC hdc) noexcept -> int { return AbortDoc(hdc); };
        seam.save_dc = [](HDC hdc) noexcept -> int { return SaveDC(hdc); };
        seam.intersect_clip_rect = [](HDC hdc, int left, int top, int right,
                                      int bottom) noexcept -> int {
            return IntersectClipRect(hdc, left, top, right, bottom);
        };
        seam.restore_dc = [](HDC hdc, int saved) noexcept -> int {
            return RestoreDC(hdc, saved);
        };
    } catch (...) {
    }
    return seam;
}

print_job_result run_print_job(
    const print_job_request& request,
    const std::function<bool()>& cancel_check,
    const std::function<void(const print_job_progress&)>& progress_cb,
    const print_job_api_seam& seam) noexcept {
    print_job_result result{};
    HDC hdc = nullptr;
    bool doc_started = false;

    // Single owner of the printer DC + job cleanup: any post-StartDoc exit
    // (failure, cancel, exception) runs AbortDoc before DeleteDC.
    struct job_cleanup {
        const print_job_api_seam& seam;
        HDC& hdc;
        bool& doc_started;
        ~job_cleanup() noexcept {
            if (hdc == nullptr) {
                return;
            }
            if (doc_started) {
                try {
                    if (static_cast<bool>(seam.abort_doc)) {
                        seam.abort_doc(hdc);
                    }
                } catch (...) {
                }
                doc_started = false;
            }
            try {
                if (static_cast<bool>(seam.delete_dc)) {
                    seam.delete_dc(hdc);
                }
            } catch (...) {
            }
            hdc = nullptr;
        }
    } cleanup{seam, hdc, doc_started};

    auto set_canceled = [&](const char* detail) {
        result.ok = false;
        result.canceled = true;
        result.error = print_error::cancelled;
        result.detail = detail;
    };

    try {
        if (request.printer_name.empty()) {
            result.error = print_error::invalid_request;
            result.detail = "no printer selected for the print job";
            return result;
        }
        if (request.image_width_px <= 0 || request.image_height_px <= 0) {
            result.error = print_error::invalid_request;
            result.detail = "print image dimensions are invalid";
            return result;
        }

        // 2. Validate the caller-supplied DEVMODE before touching it; a
        // malformed buffer is rejected, never passed to the driver.
        std::vector<std::uint8_t> devmode_bytes;
        DEVMODEW* dm = nullptr;
        if (!request.devmode.empty()) {
            if (!is_valid_devmode_buffer(request.devmode.data(),
                                         request.devmode.size())) {
                result.error = print_error::invalid_request;
                result.detail = "print devmode is invalid";
                return result;
            }
            devmode_bytes = request.devmode;  // allocation before StartDoc
            dm = reinterpret_cast<DEVMODEW*>(devmode_bytes.data());
            force_single_driver_copy(dm);
        }

        if (call_cancel(cancel_check)) {
            set_canceled("cancelled before the print started");
            return result;
        }

        // 3. Prepare print pixels (source acquisition / materialize / compose).
        std::string prep_detail;
        print_bgr24_dib dib =
            prepare_print_pixels(request.source, cancel_check, prep_detail);
        if (!dib.is_valid()) {
            if (dib.error == print_error::cancelled) {
                result.canceled = true;
            }
            result.error = dib.error;
            result.detail = prep_detail;
            return result;
        }

        // 1 (post-edit). Natural size in points from the materialized DIB's
        // actual dimensions with embedded DPI (96 fallback).
        const image_size_pt natural = image_natural_size_pt(
            dib.width, dib.height, request.dpi_x, request.dpi_y);
        if (natural.width_pt <= 0.0 || natural.height_pt <= 0.0) {
            result.error = print_error::invalid_request;
            result.detail = "natural image size is invalid";
            return result;
        }
        if (dm != nullptr) {
            // Only write orientation when the public DEVMODE covers it.
            const print_orientation effective = resolve_orientation(
                request.options.orientation, natural.width_pt,
                natural.height_pt);
            const short orient = (effective == print_orientation::landscape)
                                     ? k_dm_orient_landscape
                                     : k_dm_orient_portrait;
            if (dm->dmSize >=
                offsetof(DEVMODEW, dmOrientation) + sizeof(dm->dmOrientation)) {
                dm->dmOrientation = orient;
                dm->dmFields |= DM_ORIENTATION;
            }
            // Numeric quality (DPI) from the job options: coverage-checked
            // against dmSize; 0 leaves the prepared DEVMODE untouched.
            if (request.options.quality_dpi_x > 0 &&
                request.options.quality_dpi_y > 0) {
                const printer_resolution res{
                    static_cast<int>(request.options.quality_dpi_x),
                    static_cast<int>(request.options.quality_dpi_y)};
                if (is_dm_resolution_applicable(res)) {
                    if (dm->dmSize >= offsetof(DEVMODEW, dmPrintQuality) +
                                          sizeof(dm->dmPrintQuality)) {
                        dm->dmPrintQuality = to_dm_print_quality_x(res);
                        dm->dmFields |= DM_PRINTQUALITY;
                    }
                    if (dm->dmSize >= offsetof(DEVMODEW, dmYResolution) +
                                          sizeof(dm->dmYResolution)) {
                        dm->dmYResolution = static_cast<short>(
                            to_dm_y_resolution(res));
                        dm->dmFields |= DM_YRESOLUTION;
                    }
                }
            }
        }

        if (call_cancel(cancel_check)) {
            set_canceled("cancelled before the printer device context");
            return result;
        }

        // 4. Create the printer DC through the seam (RAII guard owns it).
        try {
            if (static_cast<bool>(seam.create_dc)) {
                hdc = seam.create_dc(request.printer_name,
                                     dm != nullptr ? devmode_bytes.data()
                                                   : nullptr);
            }
        } catch (...) {
            hdc = nullptr;
        }
        if (hdc == nullptr) {
            result.error = print_error::spool_failed;
            result.detail = "printer device context could not be created";
            return result;
        }

        // 5. Schedule all sheets and prepare all allocations BEFORE StartDoc.
        const int pages_per_sheet =
            validate_pages_per_sheet(request.options.pages_per_sheet);
        const int copies = validate_copies(request.options.copies);
        const std::vector<std::vector<int>> base_sheets =
            group_pages_into_sheets({0}, pages_per_sheet);
        const std::vector<std::vector<int>> sheets = build_collated_sheet_sequence(
            base_sheets, copies, request.options.collation);
        const int total_sheets = static_cast<int>(sheets.size());
        if (total_sheets <= 0 || sheets.empty()) {
            result.error = print_error::invalid_request;
            result.detail = "print sheet schedule is empty";
            return result;
        }

        // Device metrics/layout/rotation for the first sheet, before StartDoc.
        print_target_metrics metrics;
        metrics.dpi_x = call_cap(seam, hdc, LOGPIXELSX);
        metrics.dpi_y = call_cap(seam, hdc, LOGPIXELSY);
        metrics.physical_width = call_cap(seam, hdc, PHYSICALWIDTH);
        metrics.physical_height = call_cap(seam, hdc, PHYSICALHEIGHT);
        metrics.printable_width = call_cap(seam, hdc, HORZRES);
        metrics.printable_height = call_cap(seam, hdc, VERTRES);
        metrics.hardware_margin_left = call_cap(seam, hdc, PHYSICALOFFSETX);
        metrics.hardware_margin_top = call_cap(seam, hdc, PHYSICALOFFSETY);
        if (metrics.dpi_x <= 0 || metrics.dpi_y <= 0 ||
            metrics.printable_width <= 0 || metrics.printable_height <= 0) {
            result.error = print_error::invalid_caps;
            result.detail = "printer reports invalid page dimensions";
            return result;
        }

        const std::vector<sheet_cell> cells =
            compute_sheet_cells(metrics, pages_per_sheet);
        if (cells.empty()) {
            result.error = print_error::invalid_caps;
            result.detail = "printer reports an unusable printable area";
            return result;
        }

        // Layout page 1 into the first N-up cell (pure math, shared with the
        // preview).
        const print_page_placement placement = compute_placement_in_cell(
            natural.width_pt, natural.height_pt, metrics, cells[0],
            request.options.scale_mode, request.options.orientation);
        if (placement.dest_width <= 0 || placement.dest_height <= 0) {
            result.error = print_error::invalid_caps;
            result.detail =
                "print page layout failed for the reported printer caps";
            return result;
        }

        // Rotate the full DIB one quarter-turn when the layout requires it
        // (allocates; done before StartDoc so spooling cannot start on a
        // failed rotation). Rotation admission charges only buffers actually
        // alive now: caller-retained source (if any) + the current DIB + the
        // rotation buffer. The edit-materialized PBGRA8 buffer was already
        // freed inside prepare_print_pixels (clear + shrink_to_fit).
        const int rot = rotation_quarters_for_placement(placement);
        print_bgr24_dib rotated;
        const print_bgr24_dib* source_dib = &dib;
        if (rot != 0) {
            const std::size_t budget = request.source.memory_budget > 0
                                           ? request.source.memory_budget
                                           : print_default_memory_budget();
            const std::uint64_t dib_bytes =
                static_cast<std::uint64_t>(dib.stride) *
                static_cast<std::uint64_t>(dib.height);
            const std::uint64_t aggregate_used =
                retained_source_bytes(request.source) + dib_bytes;
            std::size_t rotation_budget = 0;
            if (budget > 0) {
                if (aggregate_used >= static_cast<std::uint64_t>(budget)) {
                    result.error = print_error::admission_denied;
                    result.detail = "print rotation exceeds the memory budget";
                    return result;
                }
                rotation_budget =
                    budget - static_cast<std::size_t>(aggregate_used);
            }
            rotated =
                rotate_bgr24_quarters(dib, rot, rotation_budget, cancel_check);
            if (!rotated.is_valid()) {
                if (rotated.error == print_error::cancelled) {
                    set_canceled("cancelled during print image rotation");
                    return result;
                }
                if (rotated.error == print_error::admission_denied) {
                    result.error = print_error::admission_denied;
                    result.detail = "print rotation exceeds the memory budget";
                    return result;
                }
                result.error = print_error::materialize_failed;
                result.detail = "preview/print rotation failed";
                return result;
            }
            source_dib = &rotated;
        }

        if (call_cancel(cancel_check)) {
            set_canceled("cancelled before the print started");
            return result;
        }

        // 6. StartDoc with the app title as document name.
        const std::wstring doc_name = viewer_string(IDS_APP_TITLE);
        int start_doc_rc = 0;
        try {
            if (static_cast<bool>(seam.start_doc)) {
                start_doc_rc = seam.start_doc(hdc, doc_name);
            }
        } catch (...) {
            start_doc_rc = 0;
        }
        if (start_doc_rc <= 0) {
            result.error = print_error::spool_failed;
            result.detail = "printer spool failed at StartDoc";
            return result;
        }
        doc_started = true;

        call_progress(progress_cb, 0, total_sheets);  // "spooling" state

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = source_dib->width;
        bmi.bmiHeader.biHeight = -source_dib->height;  // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 24;
        bmi.bmiHeader.biCompression = BI_RGB;

        const bool clip_to_cell = (pages_per_sheet > 1);
        const sheet_cell& clip_cell = cells[0];

        for (std::size_t sheet_index = 0; sheet_index < sheets.size();
             ++sheet_index) {
            if (call_cancel(cancel_check)) {
                set_canceled("cancelled during printing");
                result.sheets = static_cast<int>(sheet_index);
                result.pages = static_cast<int>(sheet_index);
                return result;
            }
            call_progress(progress_cb,
                          static_cast<int>(sheet_index) + 1, total_sheets);

            int start_page_rc = 0;
            try {
                if (static_cast<bool>(seam.start_page)) {
                    start_page_rc = seam.start_page(hdc);
                }
            } catch (...) {
                start_page_rc = 0;
            }
            if (start_page_rc <= 0) {
                result.error = print_error::spool_failed;
                result.detail = "printer spool failed at StartPage";
                return result;
            }

            // N-up: clip the destination to the first sheet cell so Actual
            // Size overflow cannot bleed into neighboring cells.
            int saved_dc = 0;
            if (clip_to_cell) {
                try {
                    if (static_cast<bool>(seam.save_dc) &&
                        static_cast<bool>(seam.intersect_clip_rect) &&
                        static_cast<bool>(seam.restore_dc)) {
                        saved_dc = seam.save_dc(hdc);
                        if (saved_dc != 0) {
                            const int clip_rc = seam.intersect_clip_rect(
                                hdc, clip_cell.x, clip_cell.y,
                                clip_cell.x + clip_cell.width,
                                clip_cell.y + clip_cell.height);
                            if (clip_rc <= 0) {
                                seam.restore_dc(hdc, saved_dc);
                                saved_dc = 0;
                            }
                        }
                    }
                } catch (...) {
                    saved_dc = 0;
                }
                if (saved_dc == 0) {
                    result.error = print_error::spool_failed;
                    result.detail = "printer spool failed at cell clipping";
                    return result;
                }
            }

            auto restore_cell_clip = [&]() noexcept -> bool {
                if (saved_dc == 0) {
                    return true;
                }
                const int saved = saved_dc;
                saved_dc = 0;
                try {
                    if (static_cast<bool>(seam.restore_dc)) {
                        return seam.restore_dc(hdc, saved) != 0;
                    }
                } catch (...) {
                }
                return false;
            };

            int stretch_rc = 0;
            try {
                if (static_cast<bool>(seam.stretch_dibits)) {
                    stretch_rc = seam.stretch_dibits(
                        hdc, placement.dest_x, placement.dest_y,
                        placement.dest_width, placement.dest_height, 0, 0,
                        source_dib->width, source_dib->height,
                        source_dib->pixels.data(), &bmi, DIB_RGB_COLORS,
                        SRCCOPY);
                }
            } catch (...) {
                stretch_rc = 0;
            }
            const bool restore_ok = restore_cell_clip();
            if (stretch_rc <= 0) {
                result.error = print_error::spool_failed;
                result.detail = "printer spool failed at StretchDIBits";
                return result;
            }
            if (!restore_ok) {
                result.error = print_error::spool_failed;
                result.detail = "printer spool failed at cell clip restore";
                return result;
            }

            // Cancel after StretchDIBits, before EndPage.
            if (call_cancel(cancel_check)) {
                set_canceled("cancelled during printing");
                result.sheets = static_cast<int>(sheet_index);
                result.pages = static_cast<int>(sheet_index);
                return result;
            }

            int end_page_rc = 0;
            try {
                if (static_cast<bool>(seam.end_page)) {
                    end_page_rc = seam.end_page(hdc);
                }
            } catch (...) {
                end_page_rc = 0;
            }
            if (end_page_rc <= 0) {
                result.error = print_error::spool_failed;
                result.detail = "printer spool failed at EndPage";
                return result;
            }
            result.sheets = static_cast<int>(sheet_index) + 1;
            result.pages = result.sheets;  // single image page per sheet

            // Cancel after EndPage (sheet completed, job not finished yet).
            if (call_cancel(cancel_check)) {
                set_canceled("cancelled during printing");
                return result;
            }
        }

        // Never report success if cancel was requested before EndDoc.
        if (call_cancel(cancel_check)) {
            set_canceled("cancelled before finishing the print job");
            return result;
        }

        // 7. EndDoc (failure aborts the job so no partial document lingers).
        int end_doc_rc = 0;
        try {
            if (static_cast<bool>(seam.end_doc)) {
                end_doc_rc = seam.end_doc(hdc);
            }
        } catch (...) {
            end_doc_rc = 0;
        }
        if (end_doc_rc <= 0) {
            result.error = print_error::spool_failed;
            result.detail = "printer spool failed at EndDoc";
            return result;
        }

        doc_started = false;
        result.ok = true;
        result.canceled = false;
        result.error = print_error::none;
        result.detail.clear();
        return result;
    } catch (...) {
        result.ok = false;
        result.canceled = false;
        result.error = print_error::spool_failed;
        try {
            result.detail = "print job failed unexpectedly";
        } catch (...) {
        }
        return result;
    }
}

}  // namespace oz::viewer
