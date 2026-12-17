// print_layout_tests.cpp - dependency-free pure tests for the print layout /
// page sequencing / capability and DEVMODE value-mapping seam
// (src/viewer/print_layout.hpp + print_layout.cpp).
#include "print_layout.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(expr) do { \
    ++g_checks; \
    if (!(expr)) { \
        ++g_failures; \
        std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #expr, __FILE__, __LINE__); \
    } \
} while (0)

using namespace oz::viewer;

bool approx(double a, double b, double eps = 1e-4) {
    return std::fabs(a - b) <= eps;
}

void test_resolve_orientation() {
    CHECK(resolve_orientation(print_orientation::portrait, 1000.0, 100.0) ==
          print_orientation::portrait);
    CHECK(resolve_orientation(print_orientation::landscape, 100.0, 1000.0) ==
          print_orientation::landscape);
    CHECK(resolve_orientation(print_orientation::automatic, 200.0, 100.0) ==
          print_orientation::landscape);
    CHECK(resolve_orientation(print_orientation::automatic, 100.0, 200.0) ==
          print_orientation::portrait);
    CHECK(resolve_orientation(print_orientation::automatic, 100.0, 100.0) ==
          print_orientation::portrait);
    CHECK(resolve_orientation(print_orientation::automatic, 0.0, 0.0) ==
          print_orientation::portrait);
    CHECK(resolve_orientation(print_orientation::automatic, -5.0, 0.0) ==
          print_orientation::portrait);
}

void test_compute_placement_fit_and_actual_size() {
    const print_target_metrics m{};  // 300 DPI, printable 2400x3400

    // Fit: square 300pt page (1250x1250 px) centered on portrait target.
    {
        const auto p = compute_placement(300.0, 300.0, m,
                                         print_scale_mode::fit,
                                         print_orientation::automatic);
        CHECK(p.effective_orientation == print_orientation::portrait);
        CHECK(!p.content_rotated);
        CHECK(!p.will_crop);
        CHECK(approx(p.crop_ratio, 0.0));
        CHECK(approx(p.scale, 1.92));
        CHECK(p.dest_width == 2400);
        CHECK(p.dest_height == 2400);
        CHECK(p.dest_x == 0);
        CHECK(p.dest_y == 500);
    }

    // Fit landscape page with auto orientation rotates onto portrait target.
    {
        const auto p = compute_placement(600.0, 300.0, m,
                                         print_scale_mode::fit,
                                         print_orientation::automatic);
        CHECK(p.effective_orientation == print_orientation::landscape);
        CHECK(p.content_rotated);
        CHECK(!p.will_crop);
        CHECK(approx(p.scale, 1.36));
        CHECK(p.dest_width == 1700);
        CHECK(p.dest_height == 3400);
        CHECK(p.dest_x == 350);
        CHECK(p.dest_y == 0);
    }

    // Explicit portrait orientation on a landscape page: no rotation, fit.
    {
        const auto p = compute_placement(600.0, 300.0, m,
                                         print_scale_mode::fit,
                                         print_orientation::portrait);
        CHECK(p.effective_orientation == print_orientation::portrait);
        CHECK(!p.content_rotated);
        CHECK(approx(p.scale, 0.96));
        CHECK(p.dest_width == 2400);
        CHECK(p.dest_height == 1200);
        CHECK(p.dest_x == 0);
        CHECK(p.dest_y == 1100);
    }

    // Actual size that fits: scale 1 and centered.
    {
        const auto p = compute_placement(300.0, 300.0, m,
                                         print_scale_mode::actual_size,
                                         print_orientation::automatic);
        CHECK(!p.will_crop);
        CHECK(approx(p.crop_ratio, 0.0));
        CHECK(approx(p.scale, 1.0));
        CHECK(p.dest_width == 1250);
        CHECK(p.dest_height == 1250);
        CHECK(p.dest_x == 575);
        CHECK(p.dest_y == 1075);
    }

    // Actual size that exceeds printable area: crop flag/ratio/warning math.
    {
        const auto p = compute_placement(800.0, 600.0, m,
                                         print_scale_mode::actual_size,
                                         print_orientation::automatic);
        CHECK(p.effective_orientation == print_orientation::landscape);
        CHECK(p.content_rotated);
        CHECK(p.will_crop);
        // After rotation natural px = 2500 x 3333.33; 100 px clipped on width.
        CHECK(p.dest_width == 2500);
        CHECK(p.dest_height == 3333);
        CHECK(approx(p.crop_ratio, 0.04));
        CHECK(p.dest_x == -50);
        CHECK(p.dest_y == 33);
    }

    // Invalid inputs fail closed to a zero placement.
    {
        const auto p0 = compute_placement(0.0, 100.0, m,
                                          print_scale_mode::fit,
                                          print_orientation::automatic);
        CHECK(p0.dest_width == 0 && p0.dest_height == 0);
        CHECK(!p0.will_crop);
        const auto p1 = compute_placement(100.0, -1.0, m,
                                          print_scale_mode::fit,
                                          print_orientation::automatic);
        CHECK(p1.dest_width == 0 && p1.dest_height == 0);
        print_target_metrics bad = m;
        bad.printable_width = 0;
        const auto p2 = compute_placement(100.0, 100.0, bad,
                                          print_scale_mode::fit,
                                          print_orientation::automatic);
        CHECK(p2.dest_width == 0 && p2.dest_height == 0);
        bad = m;
        bad.dpi_x = 0;
        const auto p3 = compute_placement(100.0, 100.0, bad,
                                          print_scale_mode::fit,
                                          print_orientation::automatic);
        CHECK(p3.dest_width == 0 && p3.dest_height == 0);
    }
}

void test_compute_placement_in_cell() {
    const print_target_metrics m{};
    const std::vector<sheet_cell> cells = compute_sheet_cells(m, 4);
    CHECK(cells.size() == 4);
    if (cells.size() != 4) {
        return;
    }
    // Top-left cell: 1200x1700.
    {
        const auto p = compute_placement_in_cell(300.0, 300.0, m, cells[0],
                                                 print_scale_mode::fit,
                                                 print_orientation::automatic);
        CHECK(p.effective_orientation == print_orientation::portrait);
        CHECK(!p.content_rotated);
        CHECK(approx(p.scale, 0.96));
        CHECK(p.dest_width == 1200);
        CHECK(p.dest_height == 1200);
        CHECK(p.dest_x == 0);
        CHECK(p.dest_y == 250);
    }
    // Top-right cell offset by x=1200.
    {
        const auto p = compute_placement_in_cell(300.0, 300.0, m, cells[1],
                                                 print_scale_mode::fit,
                                                 print_orientation::automatic);
        CHECK(p.dest_x == 1200);
        CHECK(p.dest_y == 250);
    }
    // Bottom-left cell offset by y=1700.
    {
        const auto p = compute_placement_in_cell(300.0, 300.0, m, cells[2],
                                                 print_scale_mode::fit,
                                                 print_orientation::automatic);
        CHECK(p.dest_x == 0);
        CHECK(p.dest_y == 1950);
    }
    // Landscape cell rotates portrait content.
    {
        const sheet_cell wide{0, 0, 1700, 1200};
        const auto p = compute_placement_in_cell(300.0, 300.0, m, wide,
                                                 print_scale_mode::fit,
                                                 print_orientation::automatic);
        CHECK(p.effective_orientation == print_orientation::portrait);
        CHECK(p.content_rotated);
        CHECK(p.dest_width == 1200);
        CHECK(p.dest_height == 1200);
        CHECK(p.dest_x == 250);
        CHECK(p.dest_y == 0);
    }
    // Invalid cell/metrics yield zero placement.
    {
        const sheet_cell zero{0, 0, 0, 100};
        const auto p = compute_placement_in_cell(300.0, 300.0, m, zero,
                                                 print_scale_mode::fit,
                                                 print_orientation::automatic);
        CHECK(p.dest_width == 0 && p.dest_height == 0);
        print_target_metrics bad{};
        bad.dpi_y = 0;
        const auto p2 = compute_placement_in_cell(300.0, 300.0, bad, cells[0],
                                                  print_scale_mode::fit,
                                                  print_orientation::automatic);
        CHECK(p2.dest_width == 0 && p2.dest_height == 0);
    }
}

void test_rotation_quarters() {
    print_page_placement p{};
    p.content_rotated = false;
    CHECK(rotation_quarters_for_placement(p) == 0);
    p.content_rotated = true;
    CHECK(rotation_quarters_for_placement(p) == 1);
}

void test_non_square_dpi_rotation_and_cells() {
    // 2x1 inch image at 600x300 DPI: 1200x300 px -> 144x72 pt natural size.
    const auto natural = image_natural_size_pt(1200, 300, 600.0, 300.0);
    CHECK(approx(natural.width_pt, 144.0));
    CHECK(approx(natural.height_pt, 72.0));

    // Non-square target DPI: 8x10 inch portrait printable (4800x3000 px at
    // 600x300 DPI). Landscape content rotates; physical point extents map
    // through dpiX for width and dpiY for height -> 600x600 px.
    print_target_metrics ns{};
    ns.dpi_x = 600;
    ns.dpi_y = 300;
    ns.physical_width = 5100;   // 8.5 in
    ns.physical_height = 3300;  // 11 in
    ns.printable_width = 4800;  // 8 in
    ns.printable_height = 3000; // 10 in
    {
        const auto p = compute_placement(natural.width_pt, natural.height_pt,
                                         ns, print_scale_mode::fit,
                                         print_orientation::automatic);
        CHECK(p.effective_orientation == print_orientation::landscape);
        CHECK(p.content_rotated);
        CHECK(!p.will_crop);
        // Rotated physical 1x2 in -> 600x600 px; Fit scales by min(8, 5).
        CHECK(p.dest_width == 3000);
        CHECK(p.dest_height == 3000);
        CHECK(p.dest_x == 900);
        CHECK(p.dest_y == 0);
    }
    {
        const auto p = compute_placement(natural.width_pt, natural.height_pt,
                                         ns, print_scale_mode::actual_size,
                                         print_orientation::automatic);
        CHECK(p.content_rotated);
        CHECK(!p.will_crop);
        CHECK(p.dest_width == 600);
        CHECK(p.dest_height == 600);
        CHECK(p.dest_x == 2100);
        CHECK(p.dest_y == 1200);
    }

    // Target orientation is decided by physical size, not device pixels:
    // 3000x2400 px at 600x300 DPI is 5x8 in = portrait, so landscape content
    // rotates even though 3000 > 2400 in pixels.
    {
        print_target_metrics phys_portrait{};
        phys_portrait.dpi_x = 600;
        phys_portrait.dpi_y = 300;
        phys_portrait.printable_width = 3000;   // 5 in
        phys_portrait.printable_height = 2400;  // 8 in
        const auto p = compute_placement(144.0, 72.0, phys_portrait,
                                         print_scale_mode::actual_size,
                                         print_orientation::automatic);
        CHECK(p.effective_orientation == print_orientation::landscape);
        CHECK(p.content_rotated);
        // 1x2 in after rotation at 600x300 target -> 600x600 px.
        CHECK(p.dest_width == 600);
        CHECK(p.dest_height == 600);
    }

    // N-up cell placement with non-square DPI: 2x2 cells are 2400x1500 px
    // (4x5 in) each; rotated 1x2 in content is 600x600 px, centered.
    {
        const auto cells = compute_sheet_cells(ns, 4);
        CHECK(cells.size() == 4);
        if (cells.size() == 4) {
            CHECK(cells[0].x == 0 && cells[0].y == 0);
            CHECK(cells[0].width == 2400 && cells[0].height == 1500);
            const auto pc = compute_placement_in_cell(
                natural.width_pt, natural.height_pt, ns, cells[0],
                print_scale_mode::actual_size, print_orientation::automatic);
            CHECK(pc.effective_orientation == print_orientation::landscape);
            CHECK(pc.content_rotated);
            CHECK(pc.dest_width == 600);
            CHECK(pc.dest_height == 600);
            CHECK(pc.dest_x == 900);
            CHECK(pc.dest_y == 450);
        }
    }
}

void test_image_natural_size_and_dpi() {
    {
        const auto s = image_natural_size_pt(300, 150, 300.0, 300.0);
        CHECK(approx(s.width_pt, 72.0));
        CHECK(approx(s.height_pt, 36.0));
    }
    // Asymmetric DPI.
    {
        const auto s = image_natural_size_pt(300, 300, 300.0, 96.0);
        CHECK(approx(s.width_pt, 72.0));
        CHECK(approx(s.height_pt, 225.0));
    }
    // 96 fallback for 0, invalid, NaN, absurd, below-min DPI.
    CHECK(approx(image_natural_size_pt(300, 300, 96.0, 96.0).width_pt, 225.0));
    CHECK(approx(image_natural_size_pt(300, 300, 0.0, 0.0).width_pt, 225.0));
    CHECK(approx(image_natural_size_pt(300, 300,
                                       std::numeric_limits<double>::quiet_NaN(),
                                       std::numeric_limits<double>::quiet_NaN())
                     .height_pt,
                 225.0));
    CHECK(approx(image_natural_size_pt(300, 300,
                                       std::numeric_limits<double>::infinity(),
                                       std::numeric_limits<double>::infinity())
                     .width_pt,
                 225.0));
    CHECK(approx(image_natural_size_pt(300, 300, -50.0, 20000.0).width_pt,
                 225.0));
    CHECK(approx(image_natural_size_pt(300, 300, 0.5, 0.5).height_pt, 225.0));
    // Clamp to [1, 10000] points.
    {
        const auto big = image_natural_size_pt(200, 200, 1.0, 1.0);
        CHECK(approx(big.width_pt, 10000.0));
        CHECK(approx(big.height_pt, 10000.0));
        const auto tiny = image_natural_size_pt(1, 1, 10000.0, 10000.0);
        CHECK(approx(tiny.width_pt, 1.0));
        CHECK(approx(tiny.height_pt, 1.0));
    }
    // Non-positive pixel dims yield {0, 0}.
    {
        const auto z = image_natural_size_pt(0, 100, 300.0, 300.0);
        CHECK(approx(z.width_pt, 0.0));
        CHECK(approx(z.height_pt, 0.0));
        const auto n = image_natural_size_pt(100, -1, 300.0, 300.0);
        CHECK(approx(n.width_pt, 0.0));
        CHECK(approx(n.height_pt, 0.0));
    }
    // normalize_image_dpi boundary behavior.
    CHECK(approx(normalize_image_dpi(300.0), 300.0));
    CHECK(approx(normalize_image_dpi(1.0), 1.0));
    CHECK(approx(normalize_image_dpi(10000.0), 10000.0));
    CHECK(approx(normalize_image_dpi(0.0), 96.0));
    CHECK(approx(normalize_image_dpi(-5.0), 96.0));
    CHECK(approx(normalize_image_dpi(0.99), 96.0));
    CHECK(approx(normalize_image_dpi(10000.1), 96.0));
    CHECK(approx(normalize_image_dpi(
                     std::numeric_limits<double>::quiet_NaN()),
                 96.0));
    CHECK(approx(normalize_image_dpi(
                     std::numeric_limits<double>::infinity()),
                 96.0));
}

void test_page_ranges() {
    std::vector<int> pages;
    CHECK(parse_print_page_range(L"1-3, 5", 5, pages));
    CHECK((pages == std::vector<int>{0, 1, 2, 4}));
    CHECK(parse_print_page_range(L"3-1", 3, pages));
    CHECK((pages == std::vector<int>{0, 1, 2}));
    CHECK(parse_print_page_range(L"1,1,2", 5, pages));
    CHECK((pages == std::vector<int>{0, 1}));
    CHECK(parse_print_page_range(L" 2 , 4 ", 5, pages));
    CHECK((pages == std::vector<int>{1, 3}));
    CHECK(parse_print_page_range(L"1,6", 5, pages));
    CHECK((pages == std::vector<int>{0}));
    CHECK(parse_print_page_range(L"1,,3", 3, pages));
    CHECK((pages == std::vector<int>{0, 2}));
    // Single-page document (PikaView): Custom accepts only "1" itself.
    CHECK(!parse_print_page_range(L"1-3", 1, pages));
    CHECK(pages.empty());
    CHECK(parse_print_page_range(L" 1 ", 1, pages));
    CHECK((pages == std::vector<int>{0}));
    CHECK(!parse_print_page_range(L"01", 1, pages));
    CHECK(pages.empty());
    CHECK(!parse_print_page_range(L"001", 1, pages));
    CHECK(pages.empty());
    CHECK(!parse_print_page_range(L"+1", 1, pages));
    CHECK(pages.empty());
    CHECK(!parse_print_page_range(L"1,2", 1, pages));
    CHECK(pages.empty());
    CHECK(!parse_print_page_range(L"1,99", 1, pages));
    CHECK(pages.empty());
    CHECK(!parse_print_page_range(L"1,,", 1, pages));
    CHECK(pages.empty());
    CHECK(parse_print_page_range(L"2-4", 3, pages));
    CHECK((pages == std::vector<int>{1, 2}));
    CHECK(!parse_print_page_range(L"6", 5, pages));
    CHECK(pages.empty());
    CHECK(!parse_print_page_range(L"0", 5, pages));
    CHECK(!parse_print_page_range(L"", 5, pages));
    CHECK(!parse_print_page_range(L" , ", 5, pages));
    CHECK(!parse_print_page_range(L"abc", 5, pages));
    CHECK(!parse_print_page_range(L"1-", 5, pages));
    CHECK(!parse_print_page_range(L"-2", 5, pages));
    CHECK(!parse_print_page_range(L"1-abc", 5, pages));
    CHECK(!parse_print_page_range(L"4-6", 2, pages));
    CHECK(!parse_print_page_range(L"1", 0, pages));
    CHECK(!parse_print_page_range(L"999999999", 5, pages));

    CHECK(resolve_pages_to_print(page_selection_mode::all, 0, L"", 1, pages));
    CHECK((pages == std::vector<int>{0}));
    CHECK(resolve_pages_to_print(page_selection_mode::all, 0, L"", 3, pages));
    CHECK((pages == std::vector<int>{0, 1, 2}));
    CHECK(!resolve_pages_to_print(page_selection_mode::all, 0, L"", 0, pages));
    CHECK(resolve_pages_to_print(page_selection_mode::current, 0, L"", 1,
                                 pages));
    CHECK((pages == std::vector<int>{0}));
    CHECK(!resolve_pages_to_print(page_selection_mode::current, 1, L"", 1,
                                  pages));
    CHECK(!resolve_pages_to_print(page_selection_mode::current, -1, L"", 1,
                                  pages));
    CHECK(!resolve_pages_to_print(page_selection_mode::current, 0, L"", 0,
                                  pages));
    CHECK(resolve_pages_to_print(page_selection_mode::custom, 0, L"1", 1,
                                 pages));
    CHECK((pages == std::vector<int>{0}));
    CHECK(!resolve_pages_to_print(page_selection_mode::custom, 0, L"1-2", 1,
                                  pages));
    CHECK(pages.empty());
    CHECK(!resolve_pages_to_print(page_selection_mode::custom, 0, L"2", 1,
                                  pages));
    CHECK(!resolve_pages_to_print(page_selection_mode::custom, 0, L"", 1,
                                  pages));
    CHECK(!resolve_pages_to_print(page_selection_mode::custom, 0, L"1", 0,
                                  pages));
}

void test_pages_per_sheet_and_grids() {
    CHECK(validate_pages_per_sheet(-100) == 1);
    CHECK(validate_pages_per_sheet(0) == 1);
    for (int n = 1; n <= 6; ++n) {
        CHECK(validate_pages_per_sheet(n) == n);
    }
    CHECK(validate_pages_per_sheet(7) == 6);
    CHECK(validate_pages_per_sheet(999) == 6);

    auto grid_is = [](int n, int rows, int cols) {
        const auto g = grid_for_pages_per_sheet(n);
        return g.rows == rows && g.cols == cols;
    };
    CHECK(grid_is(0, 1, 1));
    CHECK(grid_is(1, 1, 1));
    CHECK(grid_is(2, 2, 1));
    CHECK(grid_is(3, 2, 2));
    CHECK(grid_is(4, 2, 2));
    CHECK(grid_is(5, 3, 2));
    CHECK(grid_is(6, 3, 2));
    CHECK(grid_is(99, 3, 2));
    // Explicit rows x cols lock (1 -> 1x1, 2 -> 2x1, 3 -> 2x2, 4 -> 2x2,
    // 5 -> 3x2, 6 -> 3x2).
    const int expected_rows[7] = {1, 1, 2, 2, 2, 3, 3};
    const int expected_cols[7] = {1, 1, 1, 2, 2, 2, 2};
    for (int n = 1; n <= 6; ++n) {
        const auto g = grid_for_pages_per_sheet(n);
        CHECK(g.rows == expected_rows[n]);
        CHECK(g.cols == expected_cols[n]);
    }
}

void test_two_up_cells_and_orientation() {
    // 2 pages/sheet = 2 rows x 1 col: two stacked cells, each 2400x1700 px
    // (8 x 5.67 in = landscape cell at 300 DPI), so automatic portrait
    // content is rotated to land in the cell (content_rotated = true).
    const print_target_metrics m{};
    const auto cells = compute_sheet_cells(m, 2);
    CHECK(cells.size() == 2);
    if (cells.size() != 2) {
        return;
    }
    CHECK(cells[0].x == 0 && cells[0].y == 0 &&
          cells[0].width == 2400 && cells[0].height == 1700);
    CHECK(cells[1].x == 0 && cells[1].y == 1700 &&
          cells[1].width == 2400 && cells[1].height == 1700);
    const auto p0 = compute_placement_in_cell(300.0, 300.0, m, cells[0],
                                              print_scale_mode::fit,
                                              print_orientation::automatic);
    CHECK(p0.effective_orientation == print_orientation::portrait);
    CHECK(p0.content_rotated);
    CHECK(!p0.will_crop);
    CHECK(approx(p0.scale, 1.36));
    CHECK(p0.dest_width == 1700 && p0.dest_height == 1700);
    CHECK(p0.dest_x == 350 && p0.dest_y == 0);
    const auto p1 = compute_placement_in_cell(300.0, 300.0, m, cells[1],
                                              print_scale_mode::fit,
                                              print_orientation::automatic);
    CHECK(p1.content_rotated);
    CHECK(p1.dest_x == 350 && p1.dest_y == 1700);
}

void test_sheet_cells() {
    const print_target_metrics m{};
    {
        const auto cells = compute_sheet_cells(m, 1);
        CHECK(cells.size() == 1);
        if (cells.size() == 1) {
            CHECK(cells[0].x == 0 && cells[0].y == 0);
            CHECK(cells[0].width == 2400 && cells[0].height == 3400);
        }
    }
    {
        const auto cells = compute_sheet_cells(m, 4);
        CHECK(cells.size() == 4);
        if (cells.size() == 4) {
            CHECK(cells[0].x == 0 && cells[0].y == 0 &&
                  cells[0].width == 1200 && cells[0].height == 1700);
            CHECK(cells[1].x == 1200 && cells[1].y == 0 &&
                  cells[1].width == 1200 && cells[1].height == 1700);
            CHECK(cells[2].x == 0 && cells[2].y == 1700 &&
                  cells[2].width == 1200 && cells[2].height == 1700);
            CHECK(cells[3].x == 1200 && cells[3].y == 1700 &&
                  cells[3].width == 1200 && cells[3].height == 1700);
            long long area = 0;
            for (const auto& c : cells) {
                area += static_cast<long long>(c.width) * c.height;
            }
            CHECK(area == 2400LL * 3400LL);
        }
    }
    {
        const auto cells = compute_sheet_cells(m, 3);
        CHECK(cells.size() == 4);
    }
    {
        const auto cells = compute_sheet_cells(m, 5);
        CHECK(cells.size() == 6);
        if (cells.size() == 6) {
            long long area = 0;
            for (const auto& c : cells) {
                area += static_cast<long long>(c.width) * c.height;
            }
            CHECK(area == 2400LL * 3400LL);
        }
    }
    {
        const auto cells = compute_sheet_cells(m, 6);
        CHECK(cells.size() == 6);
    }
    // Non-divisible tiling covers the printable rectangle.
    {
        print_target_metrics odd{};
        odd.printable_width = 2410;
        odd.printable_height = 3401;
        const auto cells = compute_sheet_cells(odd, 4);
        CHECK(cells.size() == 4);
        long long area = 0;
        for (const auto& c : cells) {
            CHECK(c.width > 0 && c.height > 0);
            area += static_cast<long long>(c.width) * c.height;
        }
        CHECK(area == 2410LL * 3401LL);
    }
    // Invalid printable area yields no cells.
    {
        print_target_metrics bad{};
        bad.printable_width = 0;
        CHECK(compute_sheet_cells(bad, 4).empty());
        bad.printable_width = 2400;
        bad.printable_height = -1;
        CHECK(compute_sheet_cells(bad, 4).empty());
    }
}

void test_group_and_collate() {
    CHECK(group_pages_into_sheets({}, 4).empty());
    CHECK((group_pages_into_sheets({0}, 4) ==
           std::vector<std::vector<int>>{{0}}));
    CHECK((group_pages_into_sheets({0, 1, 2, 3, 4}, 2) ==
           std::vector<std::vector<int>>{{0, 1}, {2, 3}, {4}}));
    CHECK((group_pages_into_sheets({0, 1, 2}, 0) ==
           std::vector<std::vector<int>>{{0}, {1}, {2}}));
    CHECK((group_pages_into_sheets({0, 1, 2}, 99) ==
           std::vector<std::vector<int>>{{0, 1, 2}}));

    const std::vector<std::vector<int>> sheets{{0, 1}, {2, 3}};
    CHECK((build_collated_sheet_sequence(sheets, 3,
                                         print_collation_mode::by_set) ==
           std::vector<std::vector<int>>{{0, 1}, {2, 3}, {0, 1}, {2, 3},
                                         {0, 1}, {2, 3}}));
    CHECK((build_collated_sheet_sequence(sheets, 3,
                                         print_collation_mode::by_page) ==
           std::vector<std::vector<int>>{{0, 1}, {0, 1}, {0, 1}, {2, 3},
                                         {2, 3}, {2, 3}}));
    CHECK((build_collated_sheet_sequence(sheets, 1,
                                         print_collation_mode::by_set) ==
           sheets));
    CHECK((build_collated_sheet_sequence(sheets, 0,
                                         print_collation_mode::by_page) ==
           sheets));
    CHECK((build_collated_sheet_sequence(sheets, -7,
                                         print_collation_mode::by_set) ==
           sheets));
    {
        const auto clamped =
            build_collated_sheet_sequence(sheets, 10000,
                                          print_collation_mode::by_set);
        CHECK(clamped.size() == 2u * 999u);
        if (clamped.size() == 2u * 999u) {
            CHECK((clamped.front() == std::vector<int>{0, 1}));
            CHECK((clamped.back() == std::vector<int>{2, 3}));
        }
    }
    CHECK(build_collated_sheet_sequence({}, 3, print_collation_mode::by_set)
              .empty());
    CHECK(validate_copies(-5) == 1);
    CHECK(validate_copies(0) == 1);
    CHECK(validate_copies(1) == 1);
    CHECK(validate_copies(999) == 999);
    CHECK(validate_copies(1000) == 999);
}

void test_quality_mapping() {
    CHECK(!is_print_quality_selectable({}));
    CHECK(!is_print_quality_selectable({{300, 300}}));
    CHECK(!is_print_quality_selectable({{300, 300}, {300, 300}}));
    CHECK(is_print_quality_selectable({{300, 300}, {600, 600}}));
    CHECK(!is_print_quality_selectable({{300, 300}, {0, 0}}));
    CHECK(!is_print_quality_selectable({{0, 0}, {600, 600}}));
    CHECK(!is_print_quality_selectable({{300, 300}, {0, 300}, {300, 300}}));
    CHECK(is_print_quality_selectable(
        {{300, 300}, {300, 300}, {600, 600}}));

    const std::vector<printer_resolution> res{
        {600, 600}, {300, 300}, {1200, 1200}};
    const auto fast =
        select_print_resolution(res, print_quality_mode::fast);
    const auto medium =
        select_print_resolution(res, print_quality_mode::medium);
    const auto detailed =
        select_print_resolution(res, print_quality_mode::detailed);
    CHECK(fast.has_value() && fast->x_dpi == 300 && fast->y_dpi == 300);
    CHECK(medium.has_value() && medium->x_dpi == 600 && medium->y_dpi == 600);
    CHECK(detailed.has_value() && detailed->x_dpi == 1200 &&
          detailed->y_dpi == 1200);
    CHECK(!select_print_resolution({}, print_quality_mode::medium).has_value());
    CHECK(!select_print_resolution({{0, 0}, {-1, 300}},
                                   print_quality_mode::fast)
               .has_value());
    {
        const auto m2 = select_print_resolution(
            {{300, 300}, {600, 600}}, print_quality_mode::medium);
        CHECK(m2.has_value() && m2->x_dpi == 600);
    }
    CHECK(k_default_print_quality == print_quality_mode::medium);

    CHECK(is_dm_resolution_applicable({1, 1}));
    CHECK(is_dm_resolution_applicable({32767, 32767}));
    CHECK(!is_dm_resolution_applicable({32768, 300}));
    CHECK(!is_dm_resolution_applicable({300, 32768}));
    CHECK(!is_dm_resolution_applicable({0, 300}));
    CHECK(!is_dm_resolution_applicable({-1, 300}));
    CHECK(to_dm_print_quality_x({300, 600}) == 300);
    CHECK(to_dm_print_quality_x({0, 600}) == 0);
    CHECK(to_dm_print_quality_x({32768, 600}) == 0);
    CHECK(to_dm_y_resolution({300, 600}) == 600);
    CHECK(to_dm_y_resolution({300, 0}) == 0);

    CHECK(to_dm_print_quality_symbolic(print_quality_mode::fast) ==
          k_dm_print_quality_draft);
    CHECK(to_dm_print_quality_symbolic(print_quality_mode::medium) ==
          k_dm_print_quality_medium);
    CHECK(to_dm_print_quality_symbolic(print_quality_mode::detailed) ==
          k_dm_print_quality_high);
    CHECK(is_dm_print_quality_symbolic(-4));
    CHECK(is_dm_print_quality_symbolic(-3));
    CHECK(is_dm_print_quality_symbolic(-2));
    CHECK(is_dm_print_quality_symbolic(-1));
    CHECK(!is_dm_print_quality_symbolic(-5));
    CHECK(!is_dm_print_quality_symbolic(0));
    CHECK(!is_dm_print_quality_symbolic(1));

    CHECK(!uses_symbolic_print_quality({{300, 300}, {600, 600}}, true));
    CHECK(!uses_symbolic_print_quality({{300, 300}, {600, 600}}, false));
    CHECK(uses_symbolic_print_quality({}, true));
    CHECK(uses_symbolic_print_quality({{300, 300}}, true));
    CHECK(!uses_symbolic_print_quality({{300, 300}}, false));

    CHECK(is_print_quality_enabled({{300, 300}, {600, 600}}, false));
    CHECK(is_print_quality_enabled({{300, 300}}, true));
    CHECK(!is_print_quality_enabled({{300, 300}}, false));
    CHECK(!is_print_quality_enabled({}, false));
}

void test_quality_choices_and_devmode_selection() {
    // build_print_quality_choices: fixed 3-level preset set {300, 600, 1200}
    // dpi always, sorted ascending, independent of driver resolution lists.
    {
        const std::vector<printer_resolution> expected{
            {300, 300}, {600, 600}, {1200, 1200}};
        const auto choices = build_print_quality_choices();
        CHECK((choices == expected));
        CHECK((build_print_quality_choices() == expected));
    }

    // Human-readable DPI labels (equal axes collapse to "N dpi").
    CHECK(format_print_quality_label({300, 300}) == L"300 dpi");
    CHECK(format_print_quality_label({600, 600}) == L"600 dpi");
    CHECK(format_print_quality_label({1200, 1200}) == L"1200 dpi");
    CHECK(format_print_quality_label({300, 600}) == L"300\u00D7600 dpi");
    CHECK(format_print_quality_label({0, 300}).empty());
    CHECK(format_print_quality_label({300, 0}).empty());

    const std::vector<printer_resolution> choices =
        build_print_quality_choices();
    CHECK(find_print_quality_choice_index(choices, {300, 300}) == 0);
    CHECK(find_print_quality_choice_index(choices, {600, 600}) == 1);
    CHECK(find_print_quality_choice_index(choices, {1200, 1200}) == 2);
    CHECK(find_print_quality_choice_index(choices, {2400, 2400}) == -1);
    CHECK(find_print_quality_choice_index(choices, {600, 300}) == -1);
    CHECK(find_print_quality_choice_index({}, {300, 300}) == -1);

    CHECK(nearest_print_quality_choice_index(choices, {600, 600}) == 1);
    CHECK(nearest_print_quality_choice_index(choices, {550, 550}) == 1);
    // 1200 is now an exact preset match -> last choice.
    CHECK(nearest_print_quality_choice_index(choices, {1200, 1200}) == 2);
    // 900 is an exact |dx| tie (300 to 600 vs 300 to 1200) -> lower index wins (600).
    CHECK(nearest_print_quality_choice_index(choices, {900, 900}) == 1);
    // 450 is an exact |dx| tie (150 to 300 vs 150 to 600) -> lower index wins (300).
    CHECK(nearest_print_quality_choice_index(choices, {450, 450}) == 0);
    CHECK(nearest_print_quality_choice_index(choices, {1500, 1500}) == 2);
    CHECK(nearest_print_quality_choice_index(choices, {2400, 2400}) == 2);
    CHECK(nearest_print_quality_choice_index(choices, {50, 50}) == 0);
    CHECK(nearest_print_quality_choice_index({}, {300, 300}) == -1);
    // Equal |dx| is resolved by |dy|.
    {
        const std::vector<printer_resolution> same_x{{600, 300}, {600, 600}};
        CHECK(nearest_print_quality_choice_index(same_x, {650, 550}) == 1);
    }

    // select_print_quality_from_devmode_fields: exact pair, nearest, x-only
    // against the fixed preset set.
    {
        devmode_option_fields f{};
        f.has_print_quality = true;
        f.print_quality = 600;
        f.has_y_resolution = true;
        f.y_resolution = 600;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{600, 600}));
        // Non-square pair {600, 300}: x-distance dominates -> 600 preset.
        f.y_resolution = 300;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{600, 600}));
        // Positive non-matching pair resolves to the nearest preset.
        f.print_quality = 1150;
        f.y_resolution = 1150;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{1200, 1200}));
        f.print_quality = 2000;
        f.y_resolution = 2000;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{1200, 1200}));
        // 2400 is beyond the fixed max preset -> nearest is 1200.
        f.print_quality = 2400;
        f.y_resolution = 2400;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{1200, 1200}));
        // 900 tie between 600 and 1200 -> lower preset (600).
        f.print_quality = 900;
        f.y_resolution = 900;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{600, 600}));
        // Positive dmPrintQuality without dmYResolution matches on x.
        f.has_y_resolution = false;
        f.print_quality = 600;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{600, 600}));
    }

    // Symbolic DMRES_* mapping and absent/medium fallback on presets.
    {
        devmode_option_fields f{};
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{600, 600}));
        f.has_print_quality = true;
        f.print_quality = k_dm_print_quality_draft;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{300, 300}));
        f.print_quality = k_dm_print_quality_low;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{300, 300}));
        f.print_quality = k_dm_print_quality_medium;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{600, 600}));
        f.print_quality = k_dm_print_quality_high;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{1200, 1200}));
        f.print_quality = 0;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{600, 600}));
    }

    // Typical driver DEVMODE numeric values against the fixed presets.
    {
        devmode_option_fields f{};
        f.has_print_quality = true;
        f.print_quality = 600;
        f.has_y_resolution = true;
        f.y_resolution = 600;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{600, 600}));
        f.print_quality = 1200;
        f.y_resolution = 1200;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{1200, 1200}));
        f.print_quality = 1000;
        f.y_resolution = 1000;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{1200, 1200}));
        f.print_quality = 2400;
        f.y_resolution = 2400;
        CHECK((select_print_quality_from_devmode_fields(f) ==
               printer_resolution{1200, 1200}));
    }

    // Derived print options carry the numeric quality resolution.
    {
        const std::vector<printer_resolution> res{{300, 300}, {600, 600}};
        devmode_option_fields f{};
        f.has_print_quality = true;
        f.print_quality = 600;
        f.has_y_resolution = true;
        f.y_resolution = 600;
        const auto d = derive_options_from_devmode_fields(f, res, false, false,
                                                          true);
        CHECK(d.has_quality_resolution);
        CHECK((d.quality_resolution == printer_resolution{600, 600}));
        // Nearest for a non-exact numeric pair.
        f.print_quality = 580;
        f.y_resolution = 560;
        const auto d_near = derive_options_from_devmode_fields(
            f, res, false, false, true);
        CHECK(d_near.has_quality_resolution);
        CHECK((d_near.quality_resolution == printer_resolution{600, 600}));
        // No resolutions -> fixed presets; absent selects the middle 600.
        const auto d_fallback = derive_options_from_devmode_fields(
            devmode_option_fields{}, {}, false, false, true);
        CHECK(d_fallback.has_quality_resolution);
        CHECK((d_fallback.quality_resolution == printer_resolution{600, 600}));
        // Symbolic mapping against the fixed preset set.
        devmode_option_fields sym{};
        sym.has_print_quality = true;
        sym.print_quality = k_dm_print_quality_draft;
        const auto d_draft = derive_options_from_devmode_fields(
            sym, {}, false, false, true);
        CHECK(d_draft.has_quality_resolution);
        CHECK((d_draft.quality_resolution == printer_resolution{300, 300}));
        sym.print_quality = k_dm_print_quality_high;
        const auto d_high = derive_options_from_devmode_fields(
            sym, {}, false, false, true);
        CHECK(d_high.has_quality_resolution);
        CHECK((d_high.quality_resolution == printer_resolution{1200, 1200}));
        sym.print_quality = k_dm_print_quality_medium;
        const auto d_medium = derive_options_from_devmode_fields(
            sym, {}, false, false, true);
        CHECK(d_medium.has_quality_resolution);
        CHECK((d_medium.quality_resolution == printer_resolution{600, 600}));
    }
}

void test_color_duplex_collation_mapping() {
    CHECK(to_dm_color(print_color_mode::printer_default) ==
          k_dm_color_unset);
    CHECK(to_dm_color(print_color_mode::color) == k_dm_color_color);
    CHECK(to_dm_color(print_color_mode::monochrome) ==
          k_dm_color_monochrome);
    CHECK(to_dm_duplex(print_duplex_mode::printer_default) ==
          k_dm_duplex_unset);
    CHECK(to_dm_duplex(print_duplex_mode::simplex) == k_dm_duplex_simplex);
    CHECK(to_dm_duplex(print_duplex_mode::long_edge) ==
          k_dm_duplex_long_edge);
    CHECK(to_dm_duplex(print_duplex_mode::short_edge) ==
          k_dm_duplex_short_edge);
    CHECK(to_dm_collate(print_collation_mode::by_set) ==
          k_dm_collate_collated);
    CHECK(to_dm_collate(print_collation_mode::by_page) ==
          k_dm_collate_uncollated);
    CHECK(k_default_print_collation == print_collation_mode::by_set);

    CHECK(resolve_effective_color_mode(print_color_mode::color, false) ==
          print_color_mode::printer_default);
    CHECK(resolve_effective_color_mode(print_color_mode::monochrome, false) ==
          print_color_mode::printer_default);
    CHECK(resolve_effective_color_mode(print_color_mode::color, true) ==
          print_color_mode::color);
    CHECK(resolve_effective_color_mode(print_color_mode::printer_default,
                                       true) ==
          print_color_mode::printer_default);
    CHECK(resolve_effective_duplex_mode(print_duplex_mode::long_edge,
                                        false) ==
          print_duplex_mode::printer_default);
    CHECK(resolve_effective_duplex_mode(print_duplex_mode::simplex, true) ==
          print_duplex_mode::simplex);
    CHECK(resolve_effective_duplex_mode(print_duplex_mode::short_edge,
                                        true) ==
          print_duplex_mode::short_edge);
    CHECK(!should_apply_color_mode(print_color_mode::printer_default));
    CHECK(should_apply_color_mode(print_color_mode::color));
    CHECK(should_apply_color_mode(print_color_mode::monochrome));
    CHECK(!should_apply_duplex_mode(print_duplex_mode::printer_default));
    CHECK(should_apply_duplex_mode(print_duplex_mode::simplex));
    CHECK(should_apply_duplex_mode(print_duplex_mode::long_edge));
    CHECK(should_apply_duplex_mode(print_duplex_mode::short_edge));

    CHECK(duplex_mode_from_simple_selection(0) == print_duplex_mode::simplex);
    CHECK(duplex_mode_from_simple_selection(1) ==
          print_duplex_mode::long_edge);
    CHECK(duplex_mode_from_simple_selection(2) == print_duplex_mode::simplex);
    CHECK(duplex_mode_from_simple_selection(-1) ==
          print_duplex_mode::simplex);
    CHECK(simple_selection_from_duplex_mode(print_duplex_mode::printer_default) ==
          k_simple_duplex_one_sided_index);
    CHECK(simple_selection_from_duplex_mode(print_duplex_mode::simplex) ==
          k_simple_duplex_one_sided_index);
    CHECK(simple_selection_from_duplex_mode(print_duplex_mode::long_edge) ==
          k_simple_duplex_both_sides_index);
    CHECK(simple_selection_from_duplex_mode(print_duplex_mode::short_edge) ==
          k_simple_duplex_both_sides_index);
    CHECK(resolve_simple_duplex_mode(print_duplex_mode::long_edge, true) ==
          print_duplex_mode::long_edge);
    CHECK(resolve_simple_duplex_mode(print_duplex_mode::short_edge, true) ==
          print_duplex_mode::long_edge);
    CHECK(resolve_simple_duplex_mode(print_duplex_mode::simplex, true) ==
          print_duplex_mode::simplex);
    CHECK(resolve_simple_duplex_mode(print_duplex_mode::printer_default,
                                     true) ==
          print_duplex_mode::simplex);
    CHECK(resolve_simple_duplex_mode(print_duplex_mode::long_edge, false) ==
          print_duplex_mode::printer_default);
    CHECK(resolve_simple_duplex_mode(print_duplex_mode::simplex, false) ==
          print_duplex_mode::printer_default);
    CHECK(is_two_sided_offered(true));
    CHECK(!is_two_sided_offered(false));
}

void test_paper_guards() {
    const std::vector<short> avail{1, 5, 9};
    CHECK(is_paper_size_supported(0, {}));
    CHECK(is_paper_size_supported(0, avail));
    CHECK(is_paper_size_supported(9, avail));
    CHECK(is_paper_size_supported(5, avail));
    CHECK(!is_paper_size_supported(8, avail));
    CHECK(!is_paper_size_supported(9, {}));
    CHECK(resolve_effective_paper_size(0, avail) == 0);
    CHECK(resolve_effective_paper_size(0, {}) == 0);
    CHECK(resolve_effective_paper_size(9, avail) == 9);
    CHECK(resolve_effective_paper_size(8, avail) == 0);
    CHECK(resolve_effective_paper_size(5, {}) == 0);
}

void test_preview_helpers() {
    {
        const auto r0 = preview_thumb_render_size(400.0, 800.0, 0);
        CHECK(r0.width == 128 && r0.height == 256);
        const auto r1 = preview_thumb_render_size(400.0, 800.0, 1);
        CHECK(r1.width == 256 && r1.height == 128);
        const auto r2 = preview_thumb_render_size(400.0, 800.0, 2);
        CHECK(r2.width == 128 && r2.height == 256);
        const auto r3 = preview_thumb_render_size(400.0, 800.0, 3);
        CHECK(r3.width == 256 && r3.height == 128);
    }
    {
        const auto thin = preview_thumb_render_size(10000.0, 1.0, 0);
        CHECK(thin.width == 256 && thin.height == 16);
        const auto thin_rot = preview_thumb_render_size(10000.0, 1.0, 1);
        CHECK(thin_rot.width == 16 && thin_rot.height == 256);
    }
    {
        const auto sq = preview_thumb_render_size(1.0, 1.0, 0);
        CHECK(sq.width >= 16 && sq.width <= 256);
        CHECK(sq.height >= 16 && sq.height <= 256);
        const auto bad1 = preview_thumb_render_size(0.0, 800.0, 0);
        CHECK(bad1.width == 0 && bad1.height == 0);
        const auto bad2 = preview_thumb_render_size(400.0, -1.0, 1);
        CHECK(bad2.width == 0 && bad2.height == 0);
        const auto bad3 = preview_thumb_render_size(-400.0, 800.0, 0);
        CHECK(bad3.width == 0 && bad3.height == 0);
    }

    CHECK((first_sheet_for_preview({0, 1, 2, 3}, 1) ==
           std::vector<int>{0}));
    CHECK((first_sheet_for_preview({0, 1, 2, 3}, 2) ==
           std::vector<int>{0, 1}));
    CHECK((first_sheet_for_preview({0, 1, 2, 3}, 4) ==
           std::vector<int>{0, 1, 2, 3}));
    CHECK((first_sheet_for_preview({0, 1, 2, 3}, 10) ==
           std::vector<int>{0, 1, 2, 3}));
    CHECK((first_sheet_for_preview({0, 1, 2, 3}, 0) ==
           std::vector<int>{0}));
    CHECK((first_sheet_for_preview({0, 1, 2, 3}, -3) ==
           std::vector<int>{0}));
    CHECK(first_sheet_for_preview({}, 4).empty());

    const std::vector<preview_thumb_key> empty_keys;
    const std::vector<preview_thumb_key> key_a{{0, 0}};
    const std::vector<preview_thumb_key> key_a_dup{{0, 0}};
    const std::vector<preview_thumb_key> key_b{{0, 1}};
    const std::vector<preview_thumb_key> key_two{{0, 0}, {1, 0}};
    const std::vector<preview_thumb_key> key_two_swapped{{1, 0}, {0, 0}};
    CHECK(preview_thumb_cache_valid(empty_keys, empty_keys));
    CHECK(preview_thumb_cache_valid(key_a, key_a_dup));
    CHECK(!preview_thumb_cache_valid(key_a, key_b));
    CHECK(!preview_thumb_cache_valid(key_a, key_two));
    CHECK(!preview_thumb_cache_valid(key_two, key_two_swapped));
    CHECK(!preview_thumb_cache_valid(key_two, empty_keys));
    CHECK((preview_thumb_key{0, 0} == preview_thumb_key{0, 0}));
    CHECK((preview_thumb_key{0, 0} != preview_thumb_key{0, 1}));
}

}  // namespace

int main() {
    test_resolve_orientation();
    test_compute_placement_fit_and_actual_size();
    test_compute_placement_in_cell();
    test_rotation_quarters();
    test_non_square_dpi_rotation_and_cells();
    test_image_natural_size_and_dpi();
    test_page_ranges();
    test_pages_per_sheet_and_grids();
    test_two_up_cells_and_orientation();
    test_sheet_cells();
    test_group_and_collate();
    test_quality_mapping();
    test_quality_choices_and_devmode_selection();
    test_color_duplex_collation_mapping();
    test_paper_guards();
    test_preview_helpers();

    std::printf("print_layout_tests: %d checks, %d failures\n", g_checks,
                g_failures);
    return g_failures == 0 ? 0 : 1;
}
