// oz/viewer/print_layout.hpp - pure print layout / page sequencing / capability
// and DEVMODE value mapping. Ported from PikaPDF fastpdf::core::print with
// PikaView naming (oz::viewer, snake_case). No <windows.h>: DEVMODE literals
// are kept as plain numeric constants so this header stays platform-pure and
// deterministically testable without a printer.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oz::viewer {

enum class print_scale_mode {
    fit,          // Fit proportionally into the printable area (default)
    actual_size   // 100% scale (1 pt = 1/72 inch on device)
};

enum class print_orientation {
    automatic,    // Choose portrait/landscape from content aspect ratio
    portrait,
    landscape
};

enum class page_selection_mode {
    all,
    current,
    custom
};

// PrinterDefault preserves the driver default and is always the safe fallback
// when a capability is unsupported.
enum class print_color_mode {
    printer_default,  // Do not touch DM_COLOR
    color,            // DMCOLOR_COLOR (2)
    monochrome        // DMCOLOR_MONOCHROME (1)
};

enum class print_duplex_mode {
    printer_default,  // Do not touch DM_DUPLEX
    simplex,          // DMDUP_SIMPLEX (1)
    long_edge,        // DMDUP_VERTICAL (2): flip on long edge
    short_edge        // DMDUP_HORIZONTAL (3): flip on short edge
};

enum class print_quality_mode {
    fast,      // Lowest reported resolution (or DMRES_DRAFT)
    medium,    // Middle entry (or DMRES_MEDIUM) - default
    detailed   // Highest reported resolution (or DMRES_HIGH)
};

enum class print_collation_mode {
    by_set,   // Collated: complete sheet sequence repeated per copy
    by_page   // Uncollated: each sheet repeated before advancing
};

enum class print_duplex_ui_mode {
    one_sided,
    both_sides
};

// wingdi.h DEVMODE value literals (kept literal so no <windows.h> here).
inline constexpr short k_dm_color_unset = 0;
inline constexpr short k_dm_color_monochrome = 1;  // DMCOLOR_MONOCHROME
inline constexpr short k_dm_color_color = 2;       // DMCOLOR_COLOR
inline constexpr short k_dm_duplex_unset = 0;
inline constexpr short k_dm_duplex_simplex = 1;   // DMDUP_SIMPLEX
inline constexpr short k_dm_duplex_long_edge = 2;  // DMDUP_VERTICAL
inline constexpr short k_dm_duplex_short_edge = 3; // DMDUP_HORIZONTAL
inline constexpr short k_dm_collate_uncollated = 0; // DMCOLLATE_FALSE
inline constexpr short k_dm_collate_collated = 1;   // DMCOLLATE_TRUE
inline constexpr short k_dm_orient_portrait = 1;    // DMORIENT_PORTRAIT
inline constexpr short k_dm_orient_landscape = 2;   // DMORIENT_LANDSCAPE

inline short to_dm_color(print_color_mode mode) noexcept {
    switch (mode) {
        case print_color_mode::color: return k_dm_color_color;
        case print_color_mode::monochrome: return k_dm_color_monochrome;
        case print_color_mode::printer_default:
        default: return k_dm_color_unset;
    }
}

inline short to_dm_duplex(print_duplex_mode mode) noexcept {
    switch (mode) {
        case print_duplex_mode::simplex: return k_dm_duplex_simplex;
        case print_duplex_mode::long_edge: return k_dm_duplex_long_edge;
        case print_duplex_mode::short_edge: return k_dm_duplex_short_edge;
        case print_duplex_mode::printer_default:
        default: return k_dm_duplex_unset;
    }
}

inline short to_dm_collate(print_collation_mode mode) noexcept {
    return (mode == print_collation_mode::by_page) ? k_dm_collate_uncollated
                                                   : k_dm_collate_collated;
}

inline print_color_mode resolve_effective_color_mode(
    print_color_mode requested, bool color_supported) noexcept {
    if (!color_supported) {
        return print_color_mode::printer_default;
    }
    return requested;
}

inline print_duplex_mode resolve_effective_duplex_mode(
    print_duplex_mode requested, bool duplex_supported) noexcept {
    if (!duplex_supported) {
        return print_duplex_mode::printer_default;
    }
    return requested;
}

// Simplified two-label duplex UI: one-sided -> Simplex, both-sides -> LongEdge.
inline constexpr int k_simple_duplex_one_sided_index = 0;
inline constexpr int k_simple_duplex_both_sides_index = 1;

print_duplex_mode duplex_mode_from_simple_selection(int selection) noexcept;
int simple_selection_from_duplex_mode(print_duplex_mode mode) noexcept;
print_duplex_mode resolve_simple_duplex_mode(
    print_duplex_mode requested, bool duplex_supported) noexcept;

inline bool is_two_sided_offered(bool duplex_supported) noexcept {
    return duplex_supported;
}

inline bool should_apply_color_mode(print_color_mode effective) noexcept {
    return effective != print_color_mode::printer_default;
}

inline bool should_apply_duplex_mode(print_duplex_mode effective) noexcept {
    return effective != print_duplex_mode::printer_default;
}

// Print quality (DPI) selection.
inline constexpr print_quality_mode k_default_print_quality =
    print_quality_mode::medium;

struct printer_resolution {
    int x_dpi = 0;
    int y_dpi = 0;
};

inline bool operator==(const printer_resolution& a,
                       const printer_resolution& b) noexcept {
    return a.x_dpi == b.x_dpi && a.y_dpi == b.y_dpi;
}

inline bool operator!=(const printer_resolution& a,
                       const printer_resolution& b) noexcept {
    return !(a == b);
}

bool is_print_quality_selectable(
    const std::vector<printer_resolution>& resolutions) noexcept;

std::optional<printer_resolution> select_print_resolution(
    const std::vector<printer_resolution>& resolutions,
    print_quality_mode mode) noexcept;

bool is_dm_resolution_applicable(const printer_resolution& resolution) noexcept;
short to_dm_print_quality_x(const printer_resolution& resolution) noexcept;
int to_dm_y_resolution(const printer_resolution& resolution) noexcept;

// Symbolic Windows print-quality modes (wingdi.h DMRES_* values):
// DMRES_DRAFT (-1), DMRES_LOW (-2), DMRES_MEDIUM (-3), DMRES_HIGH (-4).
inline constexpr short k_dm_print_quality_draft = -1;
inline constexpr short k_dm_print_quality_low = -2;
inline constexpr short k_dm_print_quality_medium = -3;
inline constexpr short k_dm_print_quality_high = -4;

short to_dm_print_quality_symbolic(print_quality_mode mode) noexcept;
bool is_dm_print_quality_symbolic(short value) noexcept;
bool is_print_quality_enabled(
    const std::vector<printer_resolution>& resolutions,
    bool devmode_quality_supported) noexcept;
bool uses_symbolic_print_quality(
    const std::vector<printer_resolution>& resolutions,
    bool devmode_quality_supported) noexcept;

// Quality combo choices: fixed 3-level preset set {300, 600, 1200} dpi,
// independent of driver-enumerated resolutions (a driver reporting only one
// resolution still offers all three presets). Sorted ascending. Never empty.
inline constexpr int k_fallback_print_quality_dpi[3] = {300, 600, 1200};
std::vector<printer_resolution> build_print_quality_choices() noexcept;

// Human-readable DPI label without locale separators:
// equal axes -> L"300 dpi"; unequal -> L"300\u00D7600 dpi" (U+00D7).
std::wstring format_print_quality_label(
    const printer_resolution& resolution) noexcept;

// Exact pair index in choices, or -1 when absent.
int find_print_quality_choice_index(
    const std::vector<printer_resolution>& choices,
    const printer_resolution& resolution) noexcept;

// Nearest choice by |dx| then |dy|, or -1 when choices is empty.
int nearest_print_quality_choice_index(
    const std::vector<printer_resolution>& choices,
    const printer_resolution& resolution) noexcept;

// Plucked DEVMODE option fields (presence = dmSize covers field and the
// matching DM_* bit is set in dmFields). Used to re-derive the dialog's
// option controls after the driver Properties prompt returns a DEVMODE.
struct devmode_option_fields {
    bool has_paper_size = false;
    short paper_size = 0;
    bool has_orientation = false;
    short orientation = 0;
    bool has_color = false;
    short color = 0;
    bool has_duplex = false;
    short duplex = 0;
    bool has_print_quality = false;
    short print_quality = 0;
    bool has_y_resolution = false;
    short y_resolution = 0;
};

// Numeric quality choice from driver DEVMODE fields against the fixed preset
// set {300, 600, 1200} dpi. Exact numeric pair wins; a positive non-matching
// dmPrintQuality resolves to the nearest preset; a symbolic DMRES_* value maps
// draft/low -> first (300), high -> last (1200), medium/absent -> middle (600).
// Never returns a zero resolution.
printer_resolution select_print_quality_from_devmode_fields(
    const devmode_option_fields& fields) noexcept;

struct derived_print_options {
    short paper_size = 0;
    print_orientation orientation = print_orientation::automatic;
    print_color_mode color = print_color_mode::printer_default;
    print_duplex_mode duplex = print_duplex_mode::printer_default;
    print_quality_mode quality = k_default_print_quality;
    printer_resolution quality_resolution{};
    bool has_quality_resolution = false;
};

// Reverse mapping of the pure DEVMODE value helpers: driver-returned fields
// -> dialog option values, capability-gated exactly like the forward mapping.
derived_print_options derive_options_from_devmode_fields(
    const devmode_option_fields& fields,
    const std::vector<printer_resolution>& resolutions,
    bool color_supported, bool duplex_supported,
    bool devmode_quality_supported) noexcept;

// Preview thumbnail policy.
inline constexpr int k_preview_thumb_max_dimension = 256;
inline constexpr int k_preview_thumb_min_dimension = 16;

struct preview_render_size {
    int width = 0;
    int height = 0;
};

preview_render_size preview_thumb_render_size(
    double page_width_pt, double page_height_pt,
    int rotation_quarters) noexcept;

std::vector<int> first_sheet_for_preview(
    const std::vector<int>& resolved_pages, int pages_per_sheet) noexcept;

struct preview_thumb_key {
    int page_index = -1;
    int rotation = 0;
};

inline bool operator==(const preview_thumb_key& a,
                       const preview_thumb_key& b) noexcept {
    return a.page_index == b.page_index && a.rotation == b.rotation;
}

inline bool operator!=(const preview_thumb_key& a,
                       const preview_thumb_key& b) noexcept {
    return !(a == b);
}

bool preview_thumb_cache_valid(
    const std::vector<preview_thumb_key>& cached,
    const std::vector<preview_thumb_key>& desired) noexcept;

// Physical dimensions and hardware margins of paper/printer target in device
// pixels. Fallback defaults match the dialog path without a printer DC:
// 300 DPI, A4 physical 2480x3508, printable 2400x3400, margins 40/54.
struct print_target_metrics {
    int dpi_x = 300;
    int dpi_y = 300;
    int physical_width = 2480;
    int physical_height = 3508;
    int printable_width = 2400;
    int printable_height = 3400;
    int hardware_margin_left = 40;
    int hardware_margin_top = 54;
};

struct print_page_placement {
    int dest_x = 0;
    int dest_y = 0;
    int dest_width = 0;
    int dest_height = 0;
    print_orientation effective_orientation = print_orientation::portrait;
    double scale = 1.0;
    bool will_crop = false;
    double crop_ratio = 0.0;
    bool content_rotated = false;
};

inline int rotation_quarters_for_placement(
    const print_page_placement& placement) noexcept {
    return placement.content_rotated ? 1 : 0;
}

inline constexpr int k_min_pages_per_sheet = 1;
inline constexpr int k_max_pages_per_sheet = 6;
inline constexpr int k_default_pages_per_sheet = 1;

inline int validate_pages_per_sheet(int pages_per_sheet) noexcept {
    if (pages_per_sheet < k_min_pages_per_sheet) {
        return k_min_pages_per_sheet;
    }
    if (pages_per_sheet > k_max_pages_per_sheet) {
        return k_max_pages_per_sheet;
    }
    return pages_per_sheet;
}

struct sheet_grid {
    int rows = 1;
    int cols = 1;
};

struct sheet_cell {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

print_orientation resolve_orientation(
    print_orientation requested, double page_width_pt,
    double page_height_pt) noexcept;

print_page_placement compute_placement(
    double page_width_pt, double page_height_pt,
    const print_target_metrics& metrics, print_scale_mode scale_mode,
    print_orientation orientation) noexcept;

print_page_placement compute_placement_in_cell(
    double page_width_pt, double page_height_pt,
    const print_target_metrics& metrics, const sheet_cell& cell,
    print_scale_mode scale_mode, print_orientation orientation) noexcept;

// Page range helpers: 1-based range text "1-3, 5" -> sorted deduplicated
// 0-based indices. ResolvePagesToPrint supports All/Current/Custom.
bool parse_print_page_range(std::wstring_view text, int total_pages,
                            std::vector<int>& out_page_indices) noexcept;

bool resolve_pages_to_print(page_selection_mode mode, int current_page,
                            std::wstring_view custom_range_text,
                            int total_pages,
                            std::vector<int>& out_page_indices) noexcept;

inline constexpr print_collation_mode k_default_print_collation =
    print_collation_mode::by_set;

inline int validate_copies(int copies) noexcept {
    if (copies < 1) {
        return 1;
    }
    if (copies > 999) {
        return 999;
    }
    return copies;
}

std::vector<std::vector<int>> group_pages_into_sheets(
    const std::vector<int>& page_indices, int pages_per_sheet) noexcept;

std::vector<std::vector<int>> build_collated_sheet_sequence(
    const std::vector<std::vector<int>>& sheets, int copies,
    print_collation_mode mode) noexcept;

// Grid mapping (rows x cols), locked by print_layout_tests:
// pages_per_sheet 1 -> 1x1, 2 -> 2x1, 3 -> 2x2, 4 -> 2x2, 5 -> 3x2, 6 -> 3x2.
// Out-of-range values clamp to 1 or 6 first.
sheet_grid grid_for_pages_per_sheet(int pages_per_sheet) noexcept;

std::vector<sheet_cell> compute_sheet_cells(
    const print_target_metrics& metrics, int pages_per_sheet) noexcept;

// Pure paper guard: 0 means printer default and is always valid.
bool is_paper_size_supported(short paper_size,
                             const std::vector<short>& available) noexcept;
short resolve_effective_paper_size(
    short selected_paper_size,
    const std::vector<short>& available) noexcept;

// Natural image size in points (1 pt = 1/72 inch) from pixel dimensions and
// embedded DPI. Absent/invalid/absurd DPI falls back to 96 DPI; each resulting
// dimension is clamped to [1, 10000] points. Non-positive pixels yield {0, 0}.
struct image_size_pt {
    double width_pt = 0.0;
    double height_pt = 0.0;
};

image_size_pt image_natural_size_pt(int px_width, int px_height,
                                    double dpi_x, double dpi_y) noexcept;

inline constexpr double k_default_image_dpi = 96.0;
inline constexpr double k_min_image_dpi = 1.0;
inline constexpr double k_max_image_dpi = 10000.0;
inline constexpr double k_min_natural_size_pt = 1.0;
inline constexpr double k_max_natural_size_pt = 10000.0;

// Normalizes an extracted DPI value: non-finite, non-positive, or outside
// [k_min_image_dpi, k_max_image_dpi] yields the 96 DPI fallback.
double normalize_image_dpi(double dpi) noexcept;

}  // namespace oz::viewer
