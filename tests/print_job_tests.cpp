// print_job_tests.cpp - focused unit tests for the pure print seams
// (src/viewer/print_job.hpp): Print eligibility <-> File Print command state
// agreement and the PBGRA-over-white BGR24 composition helper.
// Dependency-free; builds in every preset including no-vcpkg and
// Editing-OFF. No printer, no dialog, no GDI spool call, no filesystem
// access. Layout coverage lives in print_layout_tests.cpp and preview
// thumbnail/rotation coverage in print_preview_tests.cpp.
#include "print_job.hpp"
#include "ui_command_state.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstdint>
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

using oz::viewer::print_bgr24_dib;
using oz::viewer::print_command_enabled;
using oz::viewer::print_eligibility_input;
using oz::viewer::print_error;
using oz::viewer::compose_pbgra_over_white_to_bgr24;

print_eligibility_input make_eligible() {
    print_eligibility_input in{};
    in.interactive = true;
    in.have_image = true;
    in.has_document = true;
    in.has_source = true;
    in.has_file_path = true;
    return in;
}

oz::viewer::ui_command_context to_ctx(const print_eligibility_input& in) {
    oz::viewer::ui_command_context ctx{};
    ctx.benchmark_mode = !in.interactive;
    ctx.have_image = in.have_image;
    ctx.has_document = in.has_document;
    ctx.has_source = in.has_source;
    ctx.has_file_path = in.has_file_path;
    ctx.crop_active = in.crop_active;
    ctx.resize_busy = in.resize_busy;
    ctx.save_busy = in.save_busy;
    ctx.copy_busy = in.copy_busy;
    ctx.print_busy = in.print_busy;
    return ctx;
}

void test_eligibility_and_command_state_agree() {
    // Fully eligible interactive document.
    CHECK(print_command_enabled(make_eligible()));
    {
        const auto ctx = to_ctx(make_eligible());
        const auto st =
            oz::viewer::derive_command_state(oz::viewer::ui_command_id::file_print, ctx);
        CHECK(st.enabled);
        CHECK(st.visible);
    }

    // Every single ineligibility dimension disables both seams together.
    for (int dim = 0; dim < 10; ++dim) {
        auto in = make_eligible();
        switch (dim) {
            case 0: in.interactive = false; break;  // benchmark / noninteractive
            case 1: in.have_image = false; break;
            case 2: in.has_document = false; break;
            case 3: in.has_source = false; break;  // missing source
            case 4: in.has_file_path = false; break;  // pathless clipboard document
            case 5: in.crop_active = true; break;
            case 6: in.resize_busy = true; break;
            case 7: in.save_busy = true; break;
            case 8: in.copy_busy = true; break;
            case 9: in.print_busy = true; break;  // single-flight re-entry
        }
        CHECK(!print_command_enabled(in));
        const auto ctx = to_ctx(in);
        const auto st =
            oz::viewer::derive_command_state(oz::viewer::ui_command_id::file_print, ctx);
        if (!st.enabled) {
            continue;
        }
        std::fprintf(stderr, "FAIL: dim %d enabled in derive but not in seam\n", dim);
        ++g_failures;
    }

    // Benchmark mode hides the command (no noninteractive printer work).
    {
        oz::viewer::ui_command_context ctx{};
        ctx.benchmark_mode = true;
        ctx.have_image = true;
        ctx.has_document = true;
        ctx.has_source = true;
        ctx.has_file_path = true;
        const auto st =
            oz::viewer::derive_command_state(oz::viewer::ui_command_id::file_print, ctx);
        CHECK(!st.enabled);
        CHECK(!st.visible);
    }

    // A pending/in-flight print disables every sibling command (menu,
    // context-derived, and shortcut states share the same context).
    {
        oz::viewer::ui_command_context ctx = to_ctx(make_eligible());
        ctx.print_busy = true;
        CHECK(!oz::viewer::derive_command_state(oz::viewer::ui_command_id::file_print, ctx).enabled);
        CHECK(!oz::viewer::derive_command_state(oz::viewer::ui_command_id::file_copy_image, ctx).enabled);
        CHECK(!oz::viewer::derive_command_state(oz::viewer::ui_command_id::file_copy, ctx).enabled);
        CHECK(!oz::viewer::derive_command_state(oz::viewer::ui_command_id::file_delete, ctx).enabled);
        CHECK(!oz::viewer::derive_command_state(oz::viewer::ui_command_id::edit_rotate_right, ctx).enabled);
        CHECK(!oz::viewer::derive_command_state(oz::viewer::ui_command_id::edit_undo, ctx).enabled);
    }
}

void test_composition() {
    // Opaque pixels pass through exactly.
    {
        const std::uint8_t src[4] = {10, 20, 30, 255};
        const print_bgr24_dib dib = compose_pbgra_over_white_to_bgr24(src, 1, 1, 4, 0);
        CHECK(dib.is_valid());
        CHECK(dib.width == 1 && dib.height == 1);
        CHECK(dib.stride == 4);  // 3 payload bytes, DWORD-aligned
        CHECK(dib.pixels.size() == 4);
        CHECK(dib.pixels[0] == 10 && dib.pixels[1] == 20 && dib.pixels[2] == 30);
    }
    // Fully transparent composites to opaque white.
    {
        const std::uint8_t src[4] = {0, 0, 0, 0};
        const print_bgr24_dib dib = compose_pbgra_over_white_to_bgr24(src, 1, 1, 4, 0);
        CHECK(dib.is_valid());
        CHECK(dib.pixels[0] == 255 && dib.pixels[1] == 255 && dib.pixels[2] == 255);
    }
    // Semi-transparent matte math: out = premul + (255 - alpha).
    {
        // alpha 128, premultiplied channels 64/32/16 -> 191/159/143.
        const std::uint8_t src[8] = {64, 32, 16, 128, 0, 0, 0, 255};
        const print_bgr24_dib dib = compose_pbgra_over_white_to_bgr24(src, 2, 1, 8, 0);
        CHECK(dib.is_valid());
        CHECK(dib.width == 2 && dib.stride == 8);  // 6 payload bytes, aligned to 8
        CHECK(dib.pixels[0] == 191 && dib.pixels[1] == 159 && dib.pixels[2] == 143);
        CHECK(dib.pixels[3] == 0 && dib.pixels[4] == 0 && dib.pixels[5] == 0);
    }
    // Top-down row order with source stride padding ignored.
    {
        std::vector<std::uint8_t> src(2 * 12, 0);  // 2x2, stride 12 (4 pad bytes)
        src[0] = 1; src[1] = 2; src[2] = 3; src[3] = 255;      // row 0, px 0
        src[4] = 4; src[5] = 5; src[6] = 6; src[7] = 255;      // row 0, px 1
        src[12] = 7; src[13] = 8; src[14] = 9; src[15] = 255;  // row 1, px 0
        src[16] = 10; src[17] = 11; src[18] = 12; src[19] = 255;
        const print_bgr24_dib dib =
            compose_pbgra_over_white_to_bgr24(src.data(), 2, 2, 12, 0);
        CHECK(dib.is_valid());
        CHECK(dib.stride == 8);
        CHECK(dib.pixels[0] == 1 && dib.pixels[1] == 2 && dib.pixels[2] == 3);
        CHECK(dib.pixels[3] == 4 && dib.pixels[4] == 5 && dib.pixels[5] == 6);
        CHECK(dib.pixels[8] == 7 && dib.pixels[9] == 8 && dib.pixels[10] == 9);
        CHECK(dib.pixels[11] == 10 && dib.pixels[12] == 11 && dib.pixels[13] == 12);
    }
    // DWORD alignment across widths.
    for (int w = 1; w <= 6; ++w) {
        std::vector<std::uint8_t> src(static_cast<std::size_t>(w) * 4, 255);
        const print_bgr24_dib dib =
            compose_pbgra_over_white_to_bgr24(src.data(), w, 1, w * 4, 0);
        CHECK(dib.is_valid());
        CHECK(dib.stride % 4 == 0);
        CHECK(dib.stride == ((w * 3 + 3) & ~3));
    }
    // Admission budget bounds the composed allocation.
    {
        std::vector<std::uint8_t> src(4 * 4, 255);
        const print_bgr24_dib denied =
            compose_pbgra_over_white_to_bgr24(src.data(), 1, 1, 4, 1);
        CHECK(!denied.is_valid());
        CHECK(denied.error == print_error::admission_denied);
        const print_bgr24_dib exact =
            compose_pbgra_over_white_to_bgr24(src.data(), 1, 1, 4, 4);
        CHECK(exact.is_valid());
    }
    // Invalid inputs fail closed.
    {
        const std::uint8_t src[4] = {0, 0, 0, 255};
        CHECK(compose_pbgra_over_white_to_bgr24(nullptr, 1, 1, 4, 0).error ==
              print_error::invalid_request);
        CHECK(compose_pbgra_over_white_to_bgr24(src, 0, 1, 4, 0).error ==
              print_error::invalid_request);
        CHECK(compose_pbgra_over_white_to_bgr24(src, 1, 1, 3, 0).error ==
              print_error::invalid_request);
        CHECK(compose_pbgra_over_white_to_bgr24(src, 70000, 1, 70000 * 4, 0).error ==
              print_error::invalid_request);
    }
}

}  // namespace

int main() {
    test_eligibility_and_command_state_agree();
    test_composition();

    std::printf("print_job_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
