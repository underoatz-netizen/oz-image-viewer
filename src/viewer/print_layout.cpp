#include "print_layout.hpp"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <set>

namespace oz::viewer {

namespace {

void append_uint(std::wstring& out, int value) {
    if (value < 0) {
        return;
    }
    wchar_t digits[16]{};
    int count = 0;
    unsigned int v = static_cast<unsigned int>(value);
    if (v == 0) {
        digits[count++] = L'0';
    } else {
        while (v > 0 && count < static_cast<int>(sizeof(digits) / sizeof(digits[0]))) {
            digits[count++] = static_cast<wchar_t>(L'0' + (v % 10u));
            v /= 10u;
        }
    }
    while (count > 0) {
        out.push_back(digits[--count]);
    }
}

std::wstring_view trim(std::wstring_view s) noexcept {
    while (!s.empty() && std::iswspace(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::iswspace(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

bool parse_int(std::wstring_view s, int& out_val) noexcept {
    s = trim(s);
    if (s.empty()) {
        return false;
    }
    long long val = 0;
    for (wchar_t ch : s) {
        if (ch < L'0' || ch > L'9') {
            return false;
        }
        val = val * 10 + (ch - L'0');
        if (val > 1'000'000) {
            return false;
        }
    }
    out_val = static_cast<int>(val);
    return true;
}

print_page_placement place_in_rect(
    double page_width_pt, double page_height_pt, double px_per_pt_x,
    double px_per_pt_y, bool target_is_landscape, double avail_w,
    double avail_h, int base_x, int base_y,
    print_orientation effective_orientation,
    print_scale_mode scale_mode) noexcept {
    print_page_placement placement{};
    placement.effective_orientation = effective_orientation;

    // Rotation is decided on physical (point) sizes; device-pixel conversion
    // then applies dpiX to the physical width axis and dpiY to the physical
    // height axis after rotation (non-square printer DPI stays correct).
    const bool content_is_landscape =
        (placement.effective_orientation == print_orientation::landscape);
    placement.content_rotated = (target_is_landscape != content_is_landscape);
    const double physical_width_pt =
        placement.content_rotated ? page_height_pt : page_width_pt;
    const double physical_height_pt =
        placement.content_rotated ? page_width_pt : page_height_pt;
    const double natural_width_px = physical_width_pt * px_per_pt_x;
    const double natural_height_px = physical_height_pt * px_per_pt_y;

    if (scale_mode == print_scale_mode::fit) {
        const double scale_x = avail_w / natural_width_px;
        const double scale_y = avail_h / natural_height_px;
        const double scale = std::min(scale_x, scale_y);

        placement.scale = scale;
        placement.dest_width =
            std::max(1, static_cast<int>(std::round(natural_width_px * scale)));
        placement.dest_height =
            std::max(1, static_cast<int>(std::round(natural_height_px * scale)));
        placement.will_crop = false;
        placement.crop_ratio = 0.0;
    } else {
        placement.scale = 1.0;
        placement.dest_width =
            std::max(1, static_cast<int>(std::round(natural_width_px)));
        placement.dest_height =
            std::max(1, static_cast<int>(std::round(natural_height_px)));

        if (static_cast<double>(placement.dest_width) > avail_w ||
            static_cast<double>(placement.dest_height) > avail_h) {
            placement.will_crop = true;
            const double content_area = natural_width_px * natural_height_px;
            const double visible_w = std::min(natural_width_px, avail_w);
            const double visible_h = std::min(natural_height_px, avail_h);
            const double visible_area = visible_w * visible_h;
            placement.crop_ratio =
                (content_area > 0.0)
                    ? std::max(0.0, 1.0 - (visible_area / content_area))
                    : 0.0;
        } else {
            placement.will_crop = false;
            placement.crop_ratio = 0.0;
        }
    }

    placement.dest_x =
        base_x + (static_cast<int>(std::round(avail_w)) - placement.dest_width) / 2;
    placement.dest_y =
        base_y + (static_cast<int>(std::round(avail_h)) - placement.dest_height) / 2;
    return placement;
}

}  // namespace

double normalize_image_dpi(double dpi) noexcept {
    if (!std::isfinite(dpi) || dpi < k_min_image_dpi || dpi > k_max_image_dpi) {
        return k_default_image_dpi;
    }
    return dpi;
}

image_size_pt image_natural_size_pt(int px_width, int px_height, double dpi_x,
                                    double dpi_y) noexcept {
    image_size_pt out{};
    if (px_width <= 0 || px_height <= 0) {
        return out;
    }
    const double ndx = normalize_image_dpi(dpi_x);
    const double ndy = normalize_image_dpi(dpi_y);
    const double w_pt =
        static_cast<double>(px_width) * 72.0 / ndx;
    const double h_pt =
        static_cast<double>(px_height) * 72.0 / ndy;
    out.width_pt = std::clamp(w_pt, k_min_natural_size_pt, k_max_natural_size_pt);
    out.height_pt = std::clamp(h_pt, k_min_natural_size_pt, k_max_natural_size_pt);
    return out;
}

print_orientation resolve_orientation(print_orientation requested,
                                      double page_width_pt,
                                      double page_height_pt) noexcept {
    if (requested == print_orientation::portrait) {
        return print_orientation::portrait;
    }
    if (requested == print_orientation::landscape) {
        return print_orientation::landscape;
    }
    return (page_width_pt > page_height_pt) ? print_orientation::landscape
                                            : print_orientation::portrait;
}

print_page_placement compute_placement(double page_width_pt,
                                       double page_height_pt,
                                       const print_target_metrics& metrics,
                                       print_scale_mode scale_mode,
                                       print_orientation orientation) noexcept {
    print_page_placement placement{};
    if (page_width_pt <= 0.0 || page_height_pt <= 0.0 ||
        metrics.printable_width <= 0 || metrics.printable_height <= 0 ||
        metrics.dpi_x <= 0 || metrics.dpi_y <= 0) {
        return placement;
    }
    const print_orientation effective =
        resolve_orientation(orientation, page_width_pt, page_height_pt);
    const double px_per_pt_x = static_cast<double>(metrics.dpi_x) / 72.0;
    const double px_per_pt_y = static_cast<double>(metrics.dpi_y) / 72.0;
    // Compare physical (inch) extents, not raw device pixels, so non-square
    // printer DPI does not flip the perceived page orientation.
    const double printable_w_in =
        static_cast<double>(metrics.printable_width) / metrics.dpi_x;
    const double printable_h_in =
        static_cast<double>(metrics.printable_height) / metrics.dpi_y;
    const bool target_is_landscape = printable_w_in > printable_h_in;
    return place_in_rect(page_width_pt, page_height_pt, px_per_pt_x,
                         px_per_pt_y, target_is_landscape,
                         static_cast<double>(metrics.printable_width),
                         static_cast<double>(metrics.printable_height), 0, 0,
                         effective, scale_mode);
}

print_page_placement compute_placement_in_cell(
    double page_width_pt, double page_height_pt,
    const print_target_metrics& metrics, const sheet_cell& cell,
    print_scale_mode scale_mode, print_orientation orientation) noexcept {
    print_page_placement placement{};
    if (page_width_pt <= 0.0 || page_height_pt <= 0.0 || metrics.dpi_x <= 0 ||
        metrics.dpi_y <= 0 || cell.width <= 0 || cell.height <= 0) {
        return placement;
    }
    const print_orientation effective =
        resolve_orientation(orientation, page_width_pt, page_height_pt);
    const double px_per_pt_x = static_cast<double>(metrics.dpi_x) / 72.0;
    const double px_per_pt_y = static_cast<double>(metrics.dpi_y) / 72.0;
    const double cell_w_in =
        static_cast<double>(cell.width) / metrics.dpi_x;
    const double cell_h_in =
        static_cast<double>(cell.height) / metrics.dpi_y;
    const bool target_is_landscape = cell_w_in > cell_h_in;
    return place_in_rect(page_width_pt, page_height_pt, px_per_pt_x,
                         px_per_pt_y, target_is_landscape,
                         static_cast<double>(cell.width),
                         static_cast<double>(cell.height), cell.x, cell.y,
                         effective, scale_mode);
}

// Current grid mapping (rows x cols): 1 -> 1x1, 2 -> 2x1, 3 -> 2x2,
// 4 -> 2x2, 5 -> 3x2, 6 -> 3x2. Behavior is locked by print_layout_tests.
sheet_grid grid_for_pages_per_sheet(int pages_per_sheet) noexcept {
    const int n = validate_pages_per_sheet(pages_per_sheet);
    int rows = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n))));
    if (rows < 1) {
        rows = 1;
    }
    const int cols = (n + rows - 1) / rows;
    return sheet_grid{rows, (cols < 1) ? 1 : cols};
}

std::vector<sheet_cell> compute_sheet_cells(
    const print_target_metrics& metrics, int pages_per_sheet) noexcept {
    std::vector<sheet_cell> cells;
    try {
        if (metrics.printable_width <= 0 || metrics.printable_height <= 0) {
            return cells;
        }
        const sheet_grid grid = grid_for_pages_per_sheet(pages_per_sheet);
        cells.reserve(static_cast<std::size_t>(grid.rows * grid.cols));
        for (int r = 0; r < grid.rows; ++r) {
            const int y0 = (r * metrics.printable_height) / grid.rows;
            const int y1 = ((r + 1) * metrics.printable_height) / grid.rows;
            for (int c = 0; c < grid.cols; ++c) {
                const int x0 = (c * metrics.printable_width) / grid.cols;
                const int x1 = ((c + 1) * metrics.printable_width) / grid.cols;
                sheet_cell cell;
                cell.x = x0;
                cell.y = y0;
                cell.width = x1 - x0;
                cell.height = y1 - y0;
                if (cell.width > 0 && cell.height > 0) {
                    cells.push_back(cell);
                }
            }
        }
    } catch (...) {
        cells.clear();
    }
    return cells;
}

std::vector<std::vector<int>> group_pages_into_sheets(
    const std::vector<int>& page_indices, int pages_per_sheet) noexcept {
    std::vector<std::vector<int>> sheets;
    try {
        if (page_indices.empty()) {
            return sheets;
        }
        const int n = validate_pages_per_sheet(pages_per_sheet);
        const std::size_t count = page_indices.size();
        sheets.reserve((count + static_cast<std::size_t>(n) - 1U) /
                       static_cast<std::size_t>(n));
        for (std::size_t i = 0; i < count; i += static_cast<std::size_t>(n)) {
            const std::size_t end =
                std::min(count, i + static_cast<std::size_t>(n));
            sheets.emplace_back(page_indices.begin() + i,
                                page_indices.begin() + end);
        }
    } catch (...) {
        sheets.clear();
    }
    return sheets;
}

std::vector<std::vector<int>> build_collated_sheet_sequence(
    const std::vector<std::vector<int>>& sheets, int copies,
    print_collation_mode mode) noexcept {
    try {
        const int n = validate_copies(copies);
        if (sheets.empty() || n <= 1) {
            return sheets;
        }
        std::vector<std::vector<int>> ordered;
        ordered.reserve(sheets.size() * static_cast<std::size_t>(n));
        if (mode == print_collation_mode::by_page) {
            for (const auto& sheet : sheets) {
                for (int c = 0; c < n; ++c) {
                    ordered.push_back(sheet);
                }
            }
        } else {
            for (int c = 0; c < n; ++c) {
                for (const auto& sheet : sheets) {
                    ordered.push_back(sheet);
                }
            }
        }
        return ordered;
    } catch (...) {
        return {};
    }
}

bool parse_print_page_range(std::wstring_view text, int total_pages,
                            std::vector<int>& out_page_indices) noexcept {
    out_page_indices.clear();
    if (total_pages <= 0) {
        return false;
    }
    try {
        // Single-page document (PikaView): Custom accepts only the exact text
        // "1" after whitespace trim. Lists/ranges/leading zeros/signs such as
        // "1,2", "1-99", "01", "001", "+1", "1,," are invalid.
        if (total_pages == 1) {
            const std::wstring_view trimmed = trim(text);
            if (trimmed != L"1") {
                return false;
            }
            out_page_indices.push_back(0);
            return true;
        }

        std::set<int> unique_pages;
        std::size_t start = 0;

        while (start < text.size()) {
            const std::size_t comma_pos = text.find(L',', start);
            const std::wstring_view token =
                (comma_pos == std::wstring_view::npos)
                    ? text.substr(start)
                    : text.substr(start, comma_pos - start);
            start = (comma_pos == std::wstring_view::npos) ? text.size()
                                                           : comma_pos + 1;

            const std::wstring_view trimmed_token = trim(token);
            if (trimmed_token.empty()) {
                continue;
            }

            const std::size_t dash_pos = trimmed_token.find(L'-');
            if (dash_pos != std::wstring_view::npos) {
                const std::wstring_view p1_str = trimmed_token.substr(0, dash_pos);
                const std::wstring_view p2_str = trimmed_token.substr(dash_pos + 1);
                int p1 = 0;
                int p2 = 0;
                if (!parse_int(p1_str, p1) || !parse_int(p2_str, p2)) {
                    return false;
                }
                if (p1 < 1 || p2 < 1) {
                    return false;
                }
                if (p1 > p2) {
                    std::swap(p1, p2);
                }
                const int clamped_start = std::max(1, p1);
                const int clamped_end = std::min(total_pages, p2);
                for (int p = clamped_start; p <= clamped_end; ++p) {
                    unique_pages.insert(p - 1);
                }
            } else {
                int p = 0;
                if (!parse_int(trimmed_token, p)) {
                    return false;
                }
                if (p >= 1 && p <= total_pages) {
                    unique_pages.insert(p - 1);
                }
            }
        }

        if (unique_pages.empty()) {
            return false;
        }
        out_page_indices.assign(unique_pages.begin(), unique_pages.end());
        return true;
    } catch (...) {
        out_page_indices.clear();
        return false;
    }
}

bool resolve_pages_to_print(page_selection_mode mode, int current_page,
                            std::wstring_view custom_range_text,
                            int total_pages,
                            std::vector<int>& out_page_indices) noexcept {
    out_page_indices.clear();
    if (total_pages <= 0) {
        return false;
    }
    try {
        switch (mode) {
            case page_selection_mode::all:
                out_page_indices.resize(static_cast<std::size_t>(total_pages));
                for (int i = 0; i < total_pages; ++i) {
                    out_page_indices[static_cast<std::size_t>(i)] = i;
                }
                return true;
            case page_selection_mode::current:
                if (current_page >= 0 && current_page < total_pages) {
                    out_page_indices.push_back(current_page);
                    return true;
                }
                return false;
            case page_selection_mode::custom:
                return parse_print_page_range(custom_range_text, total_pages,
                                              out_page_indices);
        }
        return false;
    } catch (...) {
        out_page_indices.clear();
        return false;
    }
}

bool is_print_quality_selectable(
    const std::vector<printer_resolution>& resolutions) noexcept {
    printer_resolution first{0, 0};
    bool have_first = false;
    for (const auto& r : resolutions) {
        if (r.x_dpi <= 0 || r.y_dpi <= 0) {
            continue;
        }
        if (!have_first) {
            first = r;
            have_first = true;
        } else if (r != first) {
            return true;
        }
    }
    return false;
}

std::optional<printer_resolution> select_print_resolution(
    const std::vector<printer_resolution>& resolutions,
    print_quality_mode mode) noexcept {
    try {
        std::vector<printer_resolution> sorted;
        sorted.reserve(resolutions.size());
        for (const auto& r : resolutions) {
            if (r.x_dpi > 0 && r.y_dpi > 0) {
                sorted.push_back(r);
            }
        }
        if (sorted.empty()) {
            return std::nullopt;
        }
        std::sort(sorted.begin(), sorted.end(),
                  [](const printer_resolution& a, const printer_resolution& b) {
                      if (a.x_dpi != b.x_dpi) {
                          return a.x_dpi < b.x_dpi;
                      }
                      return a.y_dpi < b.y_dpi;
                  });
        switch (mode) {
            case print_quality_mode::fast:
                return sorted.front();
            case print_quality_mode::detailed:
                return sorted.back();
            case print_quality_mode::medium:
            default:
                return sorted[sorted.size() / 2];
        }
    } catch (...) {
        return std::nullopt;
    }
}

bool is_dm_resolution_applicable(
    const printer_resolution& resolution) noexcept {
    return resolution.x_dpi >= 1 && resolution.x_dpi <= 32767 &&
           resolution.y_dpi >= 1 && resolution.y_dpi <= 32767;
}

short to_dm_print_quality_x(const printer_resolution& resolution) noexcept {
    if (!is_dm_resolution_applicable(resolution)) {
        return 0;
    }
    return static_cast<short>(resolution.x_dpi);
}

int to_dm_y_resolution(const printer_resolution& resolution) noexcept {
    if (!is_dm_resolution_applicable(resolution)) {
        return 0;
    }
    return resolution.y_dpi;
}

short to_dm_print_quality_symbolic(print_quality_mode mode) noexcept {
    switch (mode) {
        case print_quality_mode::fast: return k_dm_print_quality_draft;
        case print_quality_mode::detailed: return k_dm_print_quality_high;
        case print_quality_mode::medium:
        default: return k_dm_print_quality_medium;
    }
}

bool is_dm_print_quality_symbolic(short value) noexcept {
    return value >= k_dm_print_quality_high && value <= k_dm_print_quality_draft;
}

bool is_print_quality_enabled(
    const std::vector<printer_resolution>& resolutions,
    bool devmode_quality_supported) noexcept {
    if (is_print_quality_selectable(resolutions)) {
        return true;
    }
    return devmode_quality_supported;
}

bool uses_symbolic_print_quality(
    const std::vector<printer_resolution>& resolutions,
    bool devmode_quality_supported) noexcept {
    return !is_print_quality_selectable(resolutions) &&
           devmode_quality_supported;
}

std::vector<printer_resolution> build_print_quality_choices() noexcept {
    try {
        std::vector<printer_resolution> out;
        out.reserve(3);
        for (const int dpi : k_fallback_print_quality_dpi) {
            out.push_back(printer_resolution{dpi, dpi});
        }
        return out;
    } catch (...) {
        return {};
    }
}

std::wstring format_print_quality_label(
    const printer_resolution& resolution) noexcept {
    try {
        if (resolution.x_dpi <= 0 || resolution.y_dpi <= 0) {
            return {};
        }
        std::wstring label;
        append_uint(label, resolution.x_dpi);
        if (resolution.x_dpi != resolution.y_dpi) {
            label.push_back(L'\u00D7');
            append_uint(label, resolution.y_dpi);
        }
        label += L" dpi";
        return label;
    } catch (...) {
        return {};
    }
}

int find_print_quality_choice_index(
    const std::vector<printer_resolution>& choices,
    const printer_resolution& resolution) noexcept {
    for (std::size_t i = 0; i < choices.size(); ++i) {
        if (choices[i] == resolution) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int nearest_print_quality_choice_index(
    const std::vector<printer_resolution>& choices,
    const printer_resolution& resolution) noexcept {
    if (choices.empty()) {
        return -1;
    }
    int best_index = 0;
    int best_dx = 1 << 30;
    int best_dy = 1 << 30;
    for (std::size_t i = 0; i < choices.size(); ++i) {
        const int dx = std::abs(choices[i].x_dpi - resolution.x_dpi);
        const int dy = std::abs(choices[i].y_dpi - resolution.y_dpi);
        if (dx < best_dx || (dx == best_dx && dy < best_dy)) {
            best_index = static_cast<int>(i);
            best_dx = dx;
            best_dy = dy;
        }
    }
    return best_index;
}

printer_resolution select_print_quality_from_devmode_fields(
    const devmode_option_fields& fields) noexcept {
    const std::vector<printer_resolution> choices =
        build_print_quality_choices();
    if (choices.empty()) {
        return printer_resolution{};
    }
    const printer_resolution middle = choices[choices.size() / 2];
    if (!fields.has_print_quality) {
        return middle;
    }
    const short pq = fields.print_quality;
    if (pq > 0) {
        const bool have_y = fields.has_y_resolution && fields.y_resolution > 0;
        if (have_y) {
            const printer_resolution target{static_cast<int>(pq),
                                            static_cast<int>(fields.y_resolution)};
            const int exact = find_print_quality_choice_index(choices, target);
            if (exact >= 0) {
                return choices[static_cast<std::size_t>(exact)];
            }
        } else {
            for (const auto& choice : choices) {
                if (choice.x_dpi == static_cast<int>(pq)) {
                    return choice;
                }
            }
        }
        const printer_resolution target{
            static_cast<int>(pq),
            have_y ? static_cast<int>(fields.y_resolution)
                   : static_cast<int>(pq)};
        const int nearest = nearest_print_quality_choice_index(choices, target);
        if (nearest >= 0) {
            return choices[static_cast<std::size_t>(nearest)];
        }
        return middle;
    }
    if (is_dm_print_quality_symbolic(pq)) {
        if (pq == k_dm_print_quality_draft || pq == k_dm_print_quality_low) {
            return choices.front();
        }
        if (pq == k_dm_print_quality_high) {
            return choices.back();
        }
        return middle;
    }
    return middle;
}

derived_print_options derive_options_from_devmode_fields(
    const devmode_option_fields& fields,
    const std::vector<printer_resolution>& resolutions,
    bool color_supported, bool duplex_supported,
    bool devmode_quality_supported) noexcept {
    derived_print_options out{};
    out.paper_size = fields.has_paper_size ? fields.paper_size : 0;
    out.quality_resolution =
        select_print_quality_from_devmode_fields(fields);
    out.has_quality_resolution = out.quality_resolution.x_dpi > 0 &&
                                 out.quality_resolution.y_dpi > 0;

    if (fields.has_orientation) {
        if (fields.orientation == k_dm_orient_portrait) {
            out.orientation = print_orientation::portrait;
        } else if (fields.orientation == k_dm_orient_landscape) {
            out.orientation = print_orientation::landscape;
        }
    }

    if (color_supported && fields.has_color) {
        if (fields.color == k_dm_color_color) {
            out.color = print_color_mode::color;
        } else if (fields.color == k_dm_color_monochrome) {
            out.color = print_color_mode::monochrome;
        }
    }
    out.color = resolve_effective_color_mode(out.color, color_supported);

    if (duplex_supported && fields.has_duplex) {
        if (fields.duplex == k_dm_duplex_long_edge ||
            fields.duplex == k_dm_duplex_short_edge) {
            out.duplex = print_duplex_mode::long_edge;
        } else if (fields.duplex == k_dm_duplex_simplex) {
            out.duplex = print_duplex_mode::simplex;
        }
    }
    if (!duplex_supported) {
        out.duplex = print_duplex_mode::printer_default;
    }

    out.quality = k_default_print_quality;
    if (!is_print_quality_enabled(resolutions, devmode_quality_supported)) {
        return out;
    }
    if (is_print_quality_selectable(resolutions)) {
        if (!fields.has_print_quality) {
            return out;
        }
        const short pq = fields.print_quality;
        if (is_dm_print_quality_symbolic(pq)) {
            if (pq == k_dm_print_quality_draft || pq == k_dm_print_quality_low) {
                out.quality = print_quality_mode::fast;
            } else if (pq == k_dm_print_quality_high) {
                out.quality = print_quality_mode::detailed;
            } else {
                out.quality = print_quality_mode::medium;
            }
            return out;
        }
        if (pq <= 0) {
            return out;
        }
        const print_quality_mode modes[3] = {
            print_quality_mode::fast, print_quality_mode::medium,
            print_quality_mode::detailed};
        for (const print_quality_mode mode : modes) {
            const auto res = select_print_resolution(resolutions, mode);
            if (!res.has_value() || res->x_dpi != static_cast<int>(pq)) {
                continue;
            }
            if (fields.has_y_resolution && fields.y_resolution > 0 &&
                res->y_dpi != static_cast<int>(fields.y_resolution)) {
                continue;
            }
            out.quality = mode;
            return out;
        }
        // No exact pair matched: choose the closest reported x DPI.
        int best_diff = 1 << 30;
        print_quality_mode best = k_default_print_quality;
        for (const print_quality_mode mode : modes) {
            const auto res = select_print_resolution(resolutions, mode);
            if (!res.has_value()) {
                continue;
            }
            const int diff = std::abs(res->x_dpi - static_cast<int>(pq));
            if (diff < best_diff) {
                best_diff = diff;
                best = mode;
            }
        }
        out.quality = best;
        return out;
    }
    // Symbolic-only quality control (no numeric resolution list).
    if (fields.has_print_quality) {
        const short pq = fields.print_quality;
        if (pq == k_dm_print_quality_draft || pq == k_dm_print_quality_low) {
            out.quality = print_quality_mode::fast;
        } else if (pq == k_dm_print_quality_high) {
            out.quality = print_quality_mode::detailed;
        }
    }
    return out;
}

print_duplex_mode duplex_mode_from_simple_selection(int selection) noexcept {
    return (selection == k_simple_duplex_both_sides_index)
               ? print_duplex_mode::long_edge
               : print_duplex_mode::simplex;
}

int simple_selection_from_duplex_mode(print_duplex_mode mode) noexcept {
    if (mode == print_duplex_mode::long_edge ||
        mode == print_duplex_mode::short_edge) {
        return k_simple_duplex_both_sides_index;
    }
    return k_simple_duplex_one_sided_index;
}

print_duplex_mode resolve_simple_duplex_mode(
    print_duplex_mode requested, bool duplex_supported) noexcept {
    if (!duplex_supported) {
        return print_duplex_mode::printer_default;
    }
    if (requested == print_duplex_mode::long_edge ||
        requested == print_duplex_mode::short_edge) {
        return print_duplex_mode::long_edge;
    }
    return print_duplex_mode::simplex;
}

preview_render_size preview_thumb_render_size(
    double page_width_pt, double page_height_pt,
    int rotation_quarters) noexcept {
    preview_render_size out{};
    if (page_width_pt <= 0.0 || page_height_pt <= 0.0) {
        return out;
    }
    double w = page_width_pt;
    double h = page_height_pt;
    if ((rotation_quarters & 1) != 0) {
        std::swap(w, h);
    }
    if (w <= 0.0 || h <= 0.0) {
        return out;
    }
    const double scale = std::min(
        static_cast<double>(k_preview_thumb_max_dimension) / w,
        static_cast<double>(k_preview_thumb_max_dimension) / h);
    int rw = std::max(k_preview_thumb_min_dimension,
                      static_cast<int>(std::lround(w * scale)));
    int rh = std::max(k_preview_thumb_min_dimension,
                      static_cast<int>(std::lround(h * scale)));
    rw = std::min(rw, k_preview_thumb_max_dimension);
    rh = std::min(rh, k_preview_thumb_max_dimension);
    out.width = rw;
    out.height = rh;
    return out;
}

std::vector<int> first_sheet_for_preview(
    const std::vector<int>& resolved_pages, int pages_per_sheet) noexcept {
    std::vector<int> first;
    try {
        if (resolved_pages.empty()) {
            return first;
        }
        const int n = validate_pages_per_sheet(pages_per_sheet);
        const std::size_t count =
            std::min(resolved_pages.size(), static_cast<std::size_t>(n));
        first.assign(resolved_pages.begin(), resolved_pages.begin() + count);
    } catch (...) {
        first.clear();
    }
    return first;
}

bool preview_thumb_cache_valid(
    const std::vector<preview_thumb_key>& cached,
    const std::vector<preview_thumb_key>& desired) noexcept {
    try {
        return cached == desired;
    } catch (...) {
        return false;
    }
}

bool is_paper_size_supported(short paper_size,
                             const std::vector<short>& available) noexcept {
    if (paper_size == 0) {
        return true;
    }
    for (const short p : available) {
        if (p == paper_size) {
            return true;
        }
    }
    return false;
}

short resolve_effective_paper_size(
    short selected_paper_size,
    const std::vector<short>& available) noexcept {
    if (selected_paper_size == 0) {
        return 0;
    }
    return is_paper_size_supported(selected_paper_size, available)
               ? selected_paper_size
               : 0;
}

}  // namespace oz::viewer
