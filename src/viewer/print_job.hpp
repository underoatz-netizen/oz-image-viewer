// oz/viewer/print_job.hpp - pure print pixel/preview helpers and eligibility seams.
//
// Dependency-free policy/helper layer between the interactive Print dialog
// (print_dialog.cpp / print_worker.cpp) and the layout math (print_layout.hpp,
// the single layout truth). Everything here is pure (no HWND, no HDC, no GDI,
// no filesystem, no threads) so the eligibility, premultiplied alpha-white
// composition, and preview thumbnail/rotation contracts are deterministically
// testable without a printer:
//
//   - print_command_enabled: interactive-only eligibility. Enabled only with a
//     presented image, a committed document, a usable source AND a file path
//     (pathless clipboard documents are ineligible), and no modal/busy state
//     (crop, resize, save, copy, print). Benchmark/noninteractive callers pass
//     interactive=false and are always rejected.
//   - compose_pbgra_over_white_to_bgr24: canonical premultiplied BGRA8 over
//     opaque white into a validated top-down 24-bpp BGR DIB with DWORD-aligned
//     rows. Exact integer matte: out = premul + (255 - alpha).
//   - make_print_preview_thumbnail / rotate_bgr24_quarters: pure preview
//     thumbnail downscale and quarter-turn rotation helpers.
//
// Never throws. No pagination/color management/file export/renderer readback.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace oz::viewer {

namespace print_job_detail {
inline bool cancel_requested(const std::function<bool()>& cancel_check) noexcept {
    if (!static_cast<bool>(cancel_check)) {
        return false;
    }
    try {
        return static_cast<bool>(cancel_check());
    } catch (...) {
        return false;
    }
}
}  // namespace print_job_detail

// Bounded error taxonomy for the Print worker. `none` is the only success
// value.
enum class print_error {
    none,
    cancelled,         // cooperative cancellation (dialog cancel/teardown mid-job)
    invalid_request,   // missing source/path, bad capture, fail-closed Editing-OFF commands
    admission_denied,  // composed DIB exceeds the memory budget
    acquire_failed,    // stable source acquisition/decode/identity check failed
    materialize_failed,// bounded edit materialization or DIB composition failed
    invalid_caps,      // printer HORZRES/VERTRES caps invalid
    spool_failed,      // StartDoc/StartPage/StretchDIBits/EndPage/EndDoc failed
};

[[nodiscard]] inline std::string_view to_string(print_error error) noexcept {
    switch (error) {
        case print_error::none: return "none";
        case print_error::cancelled: return "cancelled";
        case print_error::invalid_request: return "invalid_request";
        case print_error::admission_denied: return "admission_denied";
        case print_error::acquire_failed: return "acquire_failed";
        case print_error::materialize_failed: return "materialize_failed";
        case print_error::invalid_caps: return "invalid_caps";
        case print_error::spool_failed: return "spool_failed";
    }
    return "unknown";
}

// --- premultiplied alpha-white composition ----------------------------------

struct print_bgr24_dib {
    print_error error = print_error::none;
    std::vector<std::uint8_t> pixels;  // top-down 24-bpp BGR, DWORD-aligned rows
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::int32_t stride = 0;  // bytes per row, multiple of 4

    [[nodiscard]] bool is_valid() const noexcept {
        return error == print_error::none && width > 0 && height > 0 && stride >= width * 3 &&
               (stride % 4) == 0 && !pixels.empty() &&
               pixels.size() >= static_cast<std::size_t>(stride) * static_cast<std::size_t>(height);
    }
};

// Composite canonical top-down premultiplied BGRA8 over opaque white into a
// validated top-down 24-bpp BGR DIB. Exact integer matte per channel:
// out = premul + (255 - alpha), which equals white blended under the
// premultiplied source with no rounding error. `memory_budget` bounds the
// composed allocation (0 = unbounded); exceeding it is admission_denied.
// Never throws; allocation faults are materialize_failed.
[[nodiscard]] inline print_bgr24_dib compose_pbgra_over_white_to_bgr24(
    const std::uint8_t* pbgra, std::int32_t width, std::int32_t height,
    std::int32_t src_stride, std::size_t memory_budget = 0) noexcept {
    print_bgr24_dib out;
    try {
        if (pbgra == nullptr || width <= 0 || height <= 0 || width > 65535 || height > 65535) {
            out.error = print_error::invalid_request;
            return out;
        }
        if (src_stride < width * 4) {
            out.error = print_error::invalid_request;
            return out;
        }
        const std::uint64_t row_bytes = static_cast<std::uint64_t>(width) * 3u;
        const std::uint64_t aligned_row = (row_bytes + 3u) & ~std::uint64_t{3u};
        const std::uint64_t required =
            aligned_row * static_cast<std::uint64_t>(height);
        constexpr std::uint64_t kMaxDibBytes = std::uint64_t{2u} << 30u;  // 2 GiB, mirrors the pipeline ceiling
        if (required == 0 || required > kMaxDibBytes ||
            aligned_row > static_cast<std::uint64_t>(INT32_MAX)) {
            out.error = print_error::invalid_request;
            return out;
        }
        if (memory_budget > 0 && required > memory_budget) {
            out.error = print_error::admission_denied;
            return out;
        }
        std::vector<std::uint8_t> bgr;
        try {
            bgr.resize(static_cast<std::size_t>(required), 0);
        } catch (const std::bad_alloc&) {
            out.error = print_error::materialize_failed;
            return out;
        } catch (const std::length_error&) {
            out.error = print_error::materialize_failed;
            return out;
        }
        const std::size_t dst_stride = static_cast<std::size_t>(aligned_row);
        for (std::int32_t y = 0; y < height; ++y) {
            const std::uint8_t* src_row = pbgra + static_cast<std::size_t>(y) * static_cast<std::size_t>(src_stride);
            std::uint8_t* dst_row = bgr.data() + static_cast<std::size_t>(y) * dst_stride;
            for (std::int32_t x = 0; x < width; ++x) {
                const std::uint8_t b = src_row[x * 4 + 0];
                const std::uint8_t g = src_row[x * 4 + 1];
                const std::uint8_t r = src_row[x * 4 + 2];
                const std::uint8_t a = src_row[x * 4 + 3];
                const unsigned inv = static_cast<unsigned>(255u - a);
                // Clamp is structural: premultiplied channels never exceed
                // alpha, so b/g/r + (255 - a) <= 255 always.
                unsigned cb = static_cast<unsigned>(b) + inv;
                unsigned cg = static_cast<unsigned>(g) + inv;
                unsigned cr = static_cast<unsigned>(r) + inv;
                dst_row[x * 3 + 0] = static_cast<std::uint8_t>(cb > 255u ? 255u : cb);
                dst_row[x * 3 + 1] = static_cast<std::uint8_t>(cg > 255u ? 255u : cg);
                dst_row[x * 3 + 2] = static_cast<std::uint8_t>(cr > 255u ? 255u : cr);
            }
        }
        out.pixels = std::move(bgr);
        out.width = width;
        out.height = height;
        out.stride = static_cast<std::int32_t>(aligned_row);
        out.error = print_error::none;
        return out;
    } catch (...) {
        print_bgr24_dib failed;
        failed.error = print_error::materialize_failed;
        return failed;
    }
}

// --- preview thumbnail / rotation helpers -----------------------------------
//
// Pure preview helpers (no GDI/Win32): white-matted BGR24 area-average
// downscale (never upscale) and BGR24 quarter-turn rotation. Same admission
// error taxonomy and DWORD-aligned top-down DIB layout as the print DIB.

[[nodiscard]] inline print_bgr24_dib make_print_preview_thumbnail(
    const std::uint8_t* pbgra, std::int32_t width, std::int32_t height,
    std::int32_t src_stride, std::int32_t max_dim = 256,
    std::size_t memory_budget = 0,
    const std::function<bool()>& cancel_check = {}) noexcept {
    print_bgr24_dib out;
    try {
        if (pbgra == nullptr || width <= 0 || height <= 0 || width > 65535 ||
            height > 65535 || max_dim <= 0) {
            out.error = print_error::invalid_request;
            return out;
        }
        if (src_stride < width * 4) {
            out.error = print_error::invalid_request;
            return out;
        }
        if (print_job_detail::cancel_requested(cancel_check)) {
            out.error = print_error::cancelled;
            return out;
        }
        // No upscale: destination fits inside the source and max_dim.
        const std::int32_t longest = std::max(width, height);
        std::int32_t dst_w = width;
        std::int32_t dst_h = height;
        if (longest > max_dim) {
            const double scale = static_cast<double>(max_dim) /
                                 static_cast<double>(longest);
            const long long dw =
                static_cast<long long>(std::llround(static_cast<double>(width) * scale));
            const long long dh =
                static_cast<long long>(std::llround(static_cast<double>(height) * scale));
            dst_w = static_cast<std::int32_t>(std::max<long long>(1, std::min<long long>(max_dim, dw)));
            dst_h = static_cast<std::int32_t>(std::max<long long>(1, std::min<long long>(max_dim, dh)));
        }
        const std::uint64_t row_bytes = static_cast<std::uint64_t>(dst_w) * 3u;
        const std::uint64_t aligned_row = (row_bytes + 3u) & ~std::uint64_t{3u};
        const std::uint64_t required =
            aligned_row * static_cast<std::uint64_t>(dst_h);
        constexpr std::uint64_t kMaxDibBytes = std::uint64_t{2u} << 30u;
        if (required == 0 || required > kMaxDibBytes ||
            aligned_row > static_cast<std::uint64_t>(INT32_MAX)) {
            out.error = print_error::invalid_request;
            return out;
        }
        if (memory_budget > 0 && required > memory_budget) {
            out.error = print_error::admission_denied;
            return out;
        }
        std::vector<std::uint8_t> bgr;
        try {
            bgr.resize(static_cast<std::size_t>(required), 0);
        } catch (const std::bad_alloc&) {
            out.error = print_error::materialize_failed;
            return out;
        } catch (const std::length_error&) {
            out.error = print_error::materialize_failed;
            return out;
        }
        const std::size_t dst_stride = static_cast<std::size_t>(aligned_row);
        for (std::int32_t dy = 0; dy < dst_h; ++dy) {
            if (print_job_detail::cancel_requested(cancel_check)) {
                out.error = print_error::cancelled;
                out.pixels.clear();
                return out;
            }
            const std::int32_t sy0 = static_cast<std::int32_t>(
                (static_cast<long long>(dy) * height) / dst_h);
            std::int32_t sy1 = static_cast<std::int32_t>(
                (static_cast<long long>(dy + 1) * height) / dst_h);
            if (sy1 <= sy0) {
                sy1 = sy0 + 1;
            }
            std::uint8_t* dst_row =
                bgr.data() + static_cast<std::size_t>(dy) * dst_stride;
            for (std::int32_t dx = 0; dx < dst_w; ++dx) {
                if ((dx & 31) == 0 &&
                    print_job_detail::cancel_requested(cancel_check)) {
                    out.error = print_error::cancelled;
                    out.pixels.clear();
                    return out;
                }
                const std::int32_t sx0 = static_cast<std::int32_t>(
                    (static_cast<long long>(dx) * width) / dst_w);
                std::int32_t sx1 = static_cast<std::int32_t>(
                    (static_cast<long long>(dx + 1) * width) / dst_w);
                if (sx1 <= sx0) {
                    sx1 = sx0 + 1;
                }
                std::uint64_t sum_b = 0, sum_g = 0, sum_r = 0, sum_a = 0;
                std::uint64_t area = 0;
                for (std::int32_t sy = sy0; sy < sy1 && sy < height; ++sy) {
                    const std::uint8_t* src_row =
                        pbgra + static_cast<std::size_t>(sy) *
                                    static_cast<std::size_t>(src_stride);
                    for (std::int32_t sx = sx0; sx < sx1 && sx < width; ++sx) {
                        sum_b += src_row[sx * 4 + 0];
                        sum_g += src_row[sx * 4 + 1];
                        sum_r += src_row[sx * 4 + 2];
                        sum_a += src_row[sx * 4 + 3];
                        ++area;
                    }
                }
                if (area == 0) {
                    dst_row[dx * 3 + 0] = 255;
                    dst_row[dx * 3 + 1] = 255;
                    dst_row[dx * 3 + 2] = 255;
                    continue;
                }
                // Exact white matte then average: avg(premul + (255 - alpha)).
                const std::uint64_t white = area * 255u;
                std::uint64_t cb = (sum_b + white - sum_a + area / 2u) / area;
                std::uint64_t cg = (sum_g + white - sum_a + area / 2u) / area;
                std::uint64_t cr = (sum_r + white - sum_a + area / 2u) / area;
                dst_row[dx * 3 + 0] = static_cast<std::uint8_t>(cb > 255u ? 255u : cb);
                dst_row[dx * 3 + 1] = static_cast<std::uint8_t>(cg > 255u ? 255u : cg);
                dst_row[dx * 3 + 2] = static_cast<std::uint8_t>(cr > 255u ? 255u : cr);
            }
        }
        out.pixels = std::move(bgr);
        out.width = dst_w;
        out.height = dst_h;
        out.stride = static_cast<std::int32_t>(aligned_row);
        out.error = print_error::none;
        return out;
    } catch (...) {
        print_bgr24_dib failed;
        failed.error = print_error::materialize_failed;
        return failed;
    }
}

// Area-average downscale of an already white-matted opaque BGR24 DIB. Never
// upscales. Same admission errors/budget semantics as the DIB helpers.
[[nodiscard]] inline print_bgr24_dib make_print_preview_thumbnail_from_bgr24(
    const print_bgr24_dib& src, std::int32_t max_dim = 256,
    std::size_t memory_budget = 0,
    const std::function<bool()>& cancel_check = {}) noexcept {
    print_bgr24_dib out;
    try {
        if (!src.is_valid() || max_dim <= 0) {
            out.error = print_error::invalid_request;
            return out;
        }
        if (print_job_detail::cancel_requested(cancel_check)) {
            out.error = print_error::cancelled;
            return out;
        }
        const std::int32_t width = src.width;
        const std::int32_t height = src.height;
        const std::int32_t longest = std::max(width, height);
        std::int32_t dst_w = width;
        std::int32_t dst_h = height;
        if (longest > max_dim) {
            const double scale = static_cast<double>(max_dim) /
                                 static_cast<double>(longest);
            const long long dw =
                static_cast<long long>(std::llround(static_cast<double>(width) * scale));
            const long long dh =
                static_cast<long long>(std::llround(static_cast<double>(height) * scale));
            dst_w = static_cast<std::int32_t>(std::max<long long>(1, std::min<long long>(max_dim, dw)));
            dst_h = static_cast<std::int32_t>(std::max<long long>(1, std::min<long long>(max_dim, dh)));
        }
        const std::uint64_t aligned_row =
            ((static_cast<std::uint64_t>(dst_w) * 3u) + 3u) & ~std::uint64_t{3u};
        const std::uint64_t required =
            aligned_row * static_cast<std::uint64_t>(dst_h);
        constexpr std::uint64_t kMaxDibBytes = std::uint64_t{2u} << 30u;
        if (required == 0 || required > kMaxDibBytes ||
            aligned_row > static_cast<std::uint64_t>(INT32_MAX)) {
            out.error = print_error::invalid_request;
            return out;
        }
        if (memory_budget > 0 && required > memory_budget) {
            out.error = print_error::admission_denied;
            return out;
        }
        std::vector<std::uint8_t> bgr;
        try {
            bgr.resize(static_cast<std::size_t>(required), 0);
        } catch (const std::bad_alloc&) {
            out.error = print_error::materialize_failed;
            return out;
        } catch (const std::length_error&) {
            out.error = print_error::materialize_failed;
            return out;
        }
        const std::size_t dst_stride = static_cast<std::size_t>(aligned_row);
        for (std::int32_t dy = 0; dy < dst_h; ++dy) {
            if (print_job_detail::cancel_requested(cancel_check)) {
                out.error = print_error::cancelled;
                out.pixels.clear();
                return out;
            }
            const std::int32_t sy0 = static_cast<std::int32_t>(
                (static_cast<long long>(dy) * height) / dst_h);
            std::int32_t sy1 = static_cast<std::int32_t>(
                (static_cast<long long>(dy + 1) * height) / dst_h);
            if (sy1 <= sy0) {
                sy1 = sy0 + 1;
            }
            std::uint8_t* dst_row =
                bgr.data() + static_cast<std::size_t>(dy) * dst_stride;
            for (std::int32_t dx = 0; dx < dst_w; ++dx) {
                if ((dx & 31) == 0 &&
                    print_job_detail::cancel_requested(cancel_check)) {
                    out.error = print_error::cancelled;
                    out.pixels.clear();
                    return out;
                }
                const std::int32_t sx0 = static_cast<std::int32_t>(
                    (static_cast<long long>(dx) * width) / dst_w);
                std::int32_t sx1 = static_cast<std::int32_t>(
                    (static_cast<long long>(dx + 1) * width) / dst_w);
                if (sx1 <= sx0) {
                    sx1 = sx0 + 1;
                }
                std::uint64_t sum_b = 0, sum_g = 0, sum_r = 0;
                std::uint64_t area = 0;
                for (std::int32_t sy = sy0; sy < sy1 && sy < height; ++sy) {
                    const std::uint8_t* src_row =
                        src.pixels.data() +
                        static_cast<std::size_t>(sy) *
                            static_cast<std::size_t>(src.stride);
                    for (std::int32_t sx = sx0; sx < sx1 && sx < width; ++sx) {
                        sum_b += src_row[sx * 3 + 0];
                        sum_g += src_row[sx * 3 + 1];
                        sum_r += src_row[sx * 3 + 2];
                        ++area;
                    }
                }
                if (area == 0) {
                    dst_row[dx * 3 + 0] = 255;
                    dst_row[dx * 3 + 1] = 255;
                    dst_row[dx * 3 + 2] = 255;
                    continue;
                }
                std::uint64_t cb = (sum_b + area / 2u) / area;
                std::uint64_t cg = (sum_g + area / 2u) / area;
                std::uint64_t cr = (sum_r + area / 2u) / area;
                dst_row[dx * 3 + 0] = static_cast<std::uint8_t>(cb > 255u ? 255u : cb);
                dst_row[dx * 3 + 1] = static_cast<std::uint8_t>(cg > 255u ? 255u : cg);
                dst_row[dx * 3 + 2] = static_cast<std::uint8_t>(cr > 255u ? 255u : cr);
            }
        }
        out.pixels = std::move(bgr);
        out.width = dst_w;
        out.height = dst_h;
        out.stride = static_cast<std::int32_t>(aligned_row);
        out.error = print_error::none;
        return out;
    } catch (...) {
        print_bgr24_dib failed;
        failed.error = print_error::materialize_failed;
        return failed;
    }
}

// Rotate a white-matted BGR24 DIB clockwise by `quarters` quarter turns
// (normalized mod 4; negative values rotate counter-clockwise).
[[nodiscard]] inline print_bgr24_dib rotate_bgr24_quarters(
    const print_bgr24_dib& src, int quarters,
    std::size_t memory_budget = 0,
    const std::function<bool()>& cancel_check = {}) noexcept {
    print_bgr24_dib out;
    try {
        if (!src.is_valid()) {
            out.error = print_error::invalid_request;
            return out;
        }
        int q = quarters % 4;
        if (q < 0) {
            q += 4;
        }
        const bool swap_dims = (q & 1) != 0;
        const std::int32_t dst_w = swap_dims ? src.height : src.width;
        const std::int32_t dst_h = swap_dims ? src.width : src.height;
        const std::uint64_t aligned_row =
            ((static_cast<std::uint64_t>(dst_w) * 3u) + 3u) & ~std::uint64_t{3u};
        const std::uint64_t required = aligned_row * static_cast<std::uint64_t>(dst_h);
        constexpr std::uint64_t kMaxDibBytes = std::uint64_t{2u} << 30u;
        if (required == 0 || required > kMaxDibBytes ||
            aligned_row > static_cast<std::uint64_t>(INT32_MAX)) {
            out.error = print_error::invalid_request;
            return out;
        }
        if (memory_budget > 0 && required > memory_budget) {
            out.error = print_error::admission_denied;
            return out;
        }
        std::vector<std::uint8_t> pixels;
        try {
            pixels.resize(static_cast<std::size_t>(required), 0);
        } catch (const std::bad_alloc&) {
            out.error = print_error::materialize_failed;
            return out;
        } catch (const std::length_error&) {
            out.error = print_error::materialize_failed;
            return out;
        }
        const std::size_t dst_stride = static_cast<std::size_t>(aligned_row);
        for (std::int32_t y = 0; y < src.height; ++y) {
            if (print_job_detail::cancel_requested(cancel_check)) {
                out.error = print_error::cancelled;
                out.pixels.clear();
                return out;
            }
            const std::uint8_t* src_row =
                src.pixels.data() +
                static_cast<std::size_t>(y) * static_cast<std::size_t>(src.stride);
            for (std::int32_t x = 0; x < src.width; ++x) {
                std::int32_t dx = x;
                std::int32_t dy = y;
                switch (q) {
                    case 1:  // 90 CW: (x, y) -> (h - 1 - y, x)
                        dx = src.height - 1 - y;
                        dy = x;
                        break;
                    case 2:  // 180
                        dx = src.width - 1 - x;
                        dy = src.height - 1 - y;
                        break;
                    case 3:  // 90 CCW: (x, y) -> (y, w - 1 - x)
                        dx = y;
                        dy = src.width - 1 - x;
                        break;
                    default:
                        break;
                }
                std::uint8_t* dst_row =
                    pixels.data() + static_cast<std::size_t>(dy) * dst_stride;
                dst_row[dx * 3 + 0] = src_row[x * 3 + 0];
                dst_row[dx * 3 + 1] = src_row[x * 3 + 1];
                dst_row[dx * 3 + 2] = src_row[x * 3 + 2];
            }
        }
        out.pixels = std::move(pixels);
        out.width = dst_w;
        out.height = dst_h;
        out.stride = static_cast<std::int32_t>(aligned_row);
        out.error = print_error::none;
        return out;
    } catch (...) {
        print_bgr24_dib failed;
        failed.error = print_error::materialize_failed;
        return failed;
    }
}

// --- eligibility ------------------------------------------------------------

struct print_eligibility_input {
    bool interactive = false;  // false in --benchmark / --navigation-benchmark
    bool have_image = false;
    bool has_document = false;
    bool has_source = false;
    bool has_file_path = false;  // pathless (clipboard) documents are ineligible
    bool crop_active = false;
    bool resize_busy = false;
    bool save_busy = false;
    bool copy_busy = false;
    bool print_busy = false;  // single-flight: at most one pending/in-flight print
};

// Pure pre-submit eligibility for the Print command. Mirrors the UI-thread
// gate in the viewer's start_print exactly so it is deterministically
// testable. Never throws.
[[nodiscard]] inline bool print_command_enabled(const print_eligibility_input& in) noexcept {
    if (!in.interactive) {
        return false;
    }
    if (!in.have_image || !in.has_document) {
        return false;
    }
    if (!in.has_source || !in.has_file_path) {
        return false;
    }
    if (in.crop_active || in.resize_busy || in.save_busy || in.copy_busy || in.print_busy) {
        return false;
    }
    return true;
}

}  // namespace oz::viewer
