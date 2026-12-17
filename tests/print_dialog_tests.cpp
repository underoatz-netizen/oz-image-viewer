// tests/print_dialog_tests.cpp - dependency-free unit tests for the custom
// Print dialog contract pieces that are testable without a window or printer:
// the RAII print attempt guard (reentrancy/busy state), the request defaults,
// the outcome classification values, and the file_print command-state gating
// while print_busy is set.

#include "print_common.hpp"
#include "print_dialog.hpp"
#include "ui_command_state.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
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

// Minimal mock state type mirroring app_state for basic_print_attempt_guard.
struct mock_app_state {
    bool print_dialog_in_progress = false;
    int refresh_count = 0;
    bool last_refreshed_flag = false;
};

void test_basic_print_attempt_guard() {
    // Normal scope: sets busy on construction, refreshes once, clears and
    // refreshes again on destruction.
    {
        mock_app_state state;
        CHECK(!state.print_dialog_in_progress);
        {
            basic_print_attempt_guard guard(state, [](mock_app_state& s) {
                s.refresh_count++;
                s.last_refreshed_flag = s.print_dialog_in_progress;
            });
            CHECK(guard.is_active());
            CHECK(state.print_dialog_in_progress);
            CHECK(state.refresh_count == 1);
            CHECK(state.last_refreshed_flag);
        }
        CHECK(!state.print_dialog_in_progress);
        CHECK(state.refresh_count == 2);
        CHECK(!state.last_refreshed_flag);
    }

    // disengage_and_preserve: clears the flag immediately without calling the
    // refresh callback, marks the guard inactive, and the destructor is a
    // no-op (no duplicate refresh).
    {
        mock_app_state state;
        {
            basic_print_attempt_guard guard(state, [](mock_app_state& s) {
                s.refresh_count++;
                s.last_refreshed_flag = s.print_dialog_in_progress;
            });
            CHECK(guard.is_active());
            CHECK(state.print_dialog_in_progress);
            guard.disengage_and_preserve();
            CHECK(!guard.is_active());
            CHECK(!state.print_dialog_in_progress);
            CHECK(state.refresh_count == 1);
        }
        CHECK(state.refresh_count == 1);
        CHECK(!state.print_dialog_in_progress);
    }
}

void test_print_dialog_request_defaults() {
    const print_dialog_request req;
    CHECK(req.preview == nullptr);
    CHECK(req.image_width_px == 0);
    CHECK(req.image_height_px == 0);
    CHECK(req.dpi_x == 96.0);
    CHECK(req.dpi_y == 96.0);

    CHECK(req.source.document_instance_id == 0);
    CHECK(req.source.diagnostic_revision == 0);
    CHECK(req.source.document_generation == 0);
    CHECK(req.source.existing_source == nullptr);
    CHECK(!req.source.needs_source_acquisition);
    CHECK(req.source.source_path.empty());
    CHECK(req.source.expected_file_size == 0);
    CHECK(req.source.expected_last_write_time == 0);
    CHECK(req.source.commands.empty());
    CHECK(req.source.memory_budget == 0);
}

void test_print_dialog_outcome_values() {
    const print_dialog_result res;
    CHECK(res.outcome == print_dialog_outcome::cancelled);
    CHECK(res.detail == nullptr);

    CHECK(print_dialog_outcome::success_print != print_dialog_outcome::cancelled);
    CHECK(print_dialog_outcome::success_print != print_dialog_outcome::dialog_failed);
    CHECK(print_dialog_outcome::cancelled != print_dialog_outcome::dialog_failed);

    print_dialog_result failed;
    failed.outcome = print_dialog_outcome::dialog_failed;
    failed.detail = "dialog could not be presented";
    CHECK(failed.outcome == print_dialog_outcome::dialog_failed);
    CHECK(failed.detail != nullptr);
}

void test_file_print_command_state_gating() {
    ui_command_context ctx{};
    ctx.have_image = true;
    ctx.has_document = true;
    ctx.has_source = true;
    ctx.has_file_path = true;

    {
        const auto st = derive_command_state(ui_command_id::file_print, ctx);
        CHECK(st.enabled);
        CHECK(st.visible);
    }

    // While the print dialog is in progress (print_busy), both the print
    // command and its siblings are disabled.
    ctx.print_busy = true;
    {
        const auto st = derive_command_state(ui_command_id::file_print, ctx);
        CHECK(!st.enabled);
        CHECK(st.visible);
    }
    CHECK(!derive_command_state(ui_command_id::file_copy_image, ctx).enabled);
    CHECK(!derive_command_state(ui_command_id::file_copy, ctx).enabled);
    CHECK(!derive_command_state(ui_command_id::file_delete, ctx).enabled);
    CHECK(!derive_command_state(ui_command_id::edit_rotate_right, ctx).enabled);

    // Non-interactive (benchmark) mode hides the print command even when idle.
    ctx.print_busy = false;
    ctx.benchmark_mode = true;
    {
        const auto st = derive_command_state(ui_command_id::file_print, ctx);
        CHECK(!st.enabled);
        CHECK(!st.visible);
    }
}

void test_devmode_buffer_validation() {
    // Null / short buffers are rejected.
    CHECK(!is_valid_devmode_buffer(nullptr, sizeof(DEVMODEW)));
    CHECK(!is_valid_devmode_buffer(nullptr, 0));
    const std::vector<std::uint8_t> short_buf(sizeof(DEVMODEW) - 1, 0);
    CHECK(!is_valid_devmode_buffer(short_buf.data(), short_buf.size()));

    // dmSize = 0 is rejected even in a full-size buffer.
    {
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dm = reinterpret_cast<DEVMODEW*>(buf.data());
        dm->dmSize = 0;
        CHECK(!is_valid_devmode_buffer(buf.data(), buf.size()));
    }

    // dmSize not covering dmFields is rejected.
    {
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dm = reinterpret_cast<DEVMODEW*>(buf.data());
        dm->dmSize = static_cast<WORD>(offsetof(DEVMODEW, dmFields));
        dm->dmDriverExtra = 0;
        CHECK(!is_valid_devmode_buffer(buf.data(), buf.size()));
        dm->dmSize = static_cast<WORD>(offsetof(DEVMODEW, dmFields) +
                                       sizeof(DWORD));
        CHECK(is_valid_devmode_buffer(buf.data(), buf.size()));
    }

    // dmSize larger than the buffer is rejected.
    {
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dm = reinterpret_cast<DEVMODEW*>(buf.data());
        dm->dmSize = static_cast<WORD>(sizeof(DEVMODEW) + 4);
        CHECK(!is_valid_devmode_buffer(buf.data(), buf.size()));
    }

    // dmDriverExtra overflowing the buffer is rejected (overflow-safe).
    {
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dm = reinterpret_cast<DEVMODEW*>(buf.data());
        dm->dmSize = static_cast<WORD>(sizeof(DEVMODEW));
        dm->dmDriverExtra = 1;
        CHECK(!is_valid_devmode_buffer(buf.data(), buf.size()));
        dm->dmDriverExtra = 0xFFFF;
        CHECK(!is_valid_devmode_buffer(buf.data(), buf.size()));
        dm->dmDriverExtra = 0;
        CHECK(is_valid_devmode_buffer(buf.data(), buf.size()));
    }

    // A normal DEVMODEW with matching driver-extra tail is valid.
    {
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW) + 16, 0);
        auto* dm = reinterpret_cast<DEVMODEW*>(buf.data());
        dm->dmSize = static_cast<WORD>(sizeof(DEVMODEW));
        dm->dmDriverExtra = 16;
        CHECK(is_valid_devmode_buffer(buf.data(), buf.size()));
    }

    // is_valid_devmode checks the valid flag and the buffer contract.
    {
        print_devmode dm;
        CHECK(!is_valid_devmode(dm));
        dm.valid = true;
        CHECK(!is_valid_devmode(dm));  // empty bytes
        dm.bytes.assign(sizeof(DEVMODEW), 0);
        CHECK(!is_valid_devmode(dm));  // dmSize still 0
        auto* dmw = reinterpret_cast<DEVMODEW*>(dm.bytes.data());
        dmw->dmSize = static_cast<WORD>(sizeof(DEVMODEW));
        dmw->dmDriverExtra = 0;
        CHECK(is_valid_devmode(dm));
        dm.valid = false;
        CHECK(!is_valid_devmode(dm));
    }
}

void test_derive_options_from_devmode_fields() {
    const std::vector<printer_resolution> resolutions{
        {150, 150}, {300, 300}, {600, 600}};

    // Full representable field set maps back to the dialog option values.
    {
        devmode_option_fields f{};
        f.has_paper_size = true;
        f.paper_size = 9;  // DMPAPER_A4
        f.has_orientation = true;
        f.orientation = k_dm_orient_landscape;
        f.has_color = true;
        f.color = k_dm_color_monochrome;
        f.has_duplex = true;
        f.duplex = k_dm_duplex_long_edge;
        f.has_print_quality = true;
        f.print_quality = 600;
        f.has_y_resolution = true;
        f.y_resolution = 600;
        const auto d = derive_options_from_devmode_fields(
            f, resolutions, true, true, true);
        CHECK(d.paper_size == 9);
        CHECK(d.orientation == print_orientation::landscape);
        CHECK(d.color == print_color_mode::monochrome);
        CHECK(d.duplex == print_duplex_mode::long_edge);
        CHECK(d.quality == print_quality_mode::detailed);
    }

    // Missing fields fall back to defaults.
    {
        const devmode_option_fields f{};
        const auto d = derive_options_from_devmode_fields(
            f, resolutions, true, true, true);
        CHECK(d.paper_size == 0);
        CHECK(d.orientation == print_orientation::automatic);
        CHECK(d.color == print_color_mode::printer_default);
        CHECK(d.duplex == print_duplex_mode::printer_default);
        CHECK(d.quality == print_quality_mode::medium);
    }

    // Numeric quality maps to fast/medium/detailed by resolution list.
    {
        devmode_option_fields f{};
        f.has_print_quality = true;
        f.print_quality = 150;
        CHECK(derive_options_from_devmode_fields(f, resolutions, false, false,
                                                 false)
                  .quality == print_quality_mode::fast);
        f.print_quality = 300;
        CHECK(derive_options_from_devmode_fields(f, resolutions, false, false,
                                                 false)
                  .quality == print_quality_mode::medium);
        f.print_quality = 600;
        CHECK(derive_options_from_devmode_fields(f, resolutions, false, false,
                                                 false)
                  .quality == print_quality_mode::detailed);

        // Symbolic values under numeric-list printers map as well.
        f.print_quality = k_dm_print_quality_draft;
        CHECK(derive_options_from_devmode_fields(f, resolutions, false, false,
                                                 false)
                  .quality == print_quality_mode::fast);
        f.print_quality = k_dm_print_quality_high;
        CHECK(derive_options_from_devmode_fields(f, resolutions, false, false,
                                                 false)
                  .quality == print_quality_mode::detailed);
    }

    // Symbolic-only quality control (no numeric resolution list).
    {
        devmode_option_fields f{};
        f.has_print_quality = true;
        f.print_quality = k_dm_print_quality_draft;
        CHECK(derive_options_from_devmode_fields(f, {}, false, false, true)
                  .quality == print_quality_mode::fast);
        f.print_quality = k_dm_print_quality_high;
        CHECK(derive_options_from_devmode_fields(f, {}, false, false, true)
                  .quality == print_quality_mode::detailed);
        f.print_quality = k_dm_print_quality_medium;
        CHECK(derive_options_from_devmode_fields(f, {}, false, false, true)
                  .quality == print_quality_mode::medium);
        // Disabled quality control keeps the default medium.
        f.print_quality = k_dm_print_quality_high;
        CHECK(derive_options_from_devmode_fields(f, {}, false, false, false)
                  .quality == print_quality_mode::medium);
    }

    // Capability gating matches the forward option mapping.
    {
        devmode_option_fields f{};
        f.has_color = true;
        f.color = k_dm_color_color;
        f.has_duplex = true;
        f.duplex = k_dm_duplex_simplex;
        f.has_orientation = true;
        f.orientation = k_dm_orient_portrait;
        const auto d = derive_options_from_devmode_fields(
            f, resolutions, false, false, false);
        CHECK(d.color == print_color_mode::printer_default);
        CHECK(d.duplex == print_duplex_mode::printer_default);
        CHECK(d.orientation == print_orientation::portrait);

        f.color = k_dm_color_color;
        f.duplex = k_dm_duplex_short_edge;
        const auto d2 = derive_options_from_devmode_fields(
            f, resolutions, true, true, false);
        CHECK(d2.color == print_color_mode::color);
        CHECK(d2.duplex == print_duplex_mode::long_edge);
    }
}

void test_derived_quality_resolution() {
    const std::vector<printer_resolution> resolutions{
        {150, 150}, {300, 300}, {600, 600}};

    // Exact numeric pair from dmPrintQuality + dmYResolution.
    {
        devmode_option_fields f{};
        f.has_print_quality = true;
        f.print_quality = 600;
        f.has_y_resolution = true;
        f.y_resolution = 600;
        const auto d = derive_options_from_devmode_fields(
            f, resolutions, false, false, true);
        CHECK(d.has_quality_resolution);
        CHECK((d.quality_resolution == printer_resolution{600, 600}));
    }

    // Non-matching numeric pair resolves to the nearest choice.
    {
        devmode_option_fields f{};
        f.has_print_quality = true;
        f.print_quality = 560;
        f.has_y_resolution = true;
        f.y_resolution = 550;
        const auto d = derive_options_from_devmode_fields(
            f, resolutions, false, false, true);
        CHECK(d.has_quality_resolution);
        CHECK((d.quality_resolution == printer_resolution{600, 600}));
    }

    // Fixed preset set {300, 600, 1200} dpi regardless of enumerated list.
    {
        const devmode_option_fields f{};
        const auto d = derive_options_from_devmode_fields(
            f, {}, false, false, true);
        CHECK(d.has_quality_resolution);
        CHECK((d.quality_resolution == printer_resolution{600, 600}));
        devmode_option_fields numeric{};
        numeric.has_print_quality = true;
        numeric.print_quality = 1000;
        numeric.has_y_resolution = true;
        numeric.y_resolution = 1000;
        // 1000 is nearest to 1200 (|200| vs |400|).
        const auto d_numeric = derive_options_from_devmode_fields(
            numeric, {}, false, false, true);
        CHECK(d_numeric.has_quality_resolution);
        CHECK((d_numeric.quality_resolution ==
               printer_resolution{1200, 1200}));
        numeric.print_quality = 2400;
        numeric.y_resolution = 2400;
        // 2400 is nearest to the max preset 1200.
        const auto d_high_num = derive_options_from_devmode_fields(
            numeric, resolutions, false, false, true);
        CHECK(d_high_num.has_quality_resolution);
        CHECK((d_high_num.quality_resolution ==
               printer_resolution{1200, 1200}));
    }

    // Symbolic DMRES_* mapping (draft/low -> first 300, high -> last 1200,
    // medium -> middle 600) against the fixed preset set.
    {
        devmode_option_fields f{};
        f.has_print_quality = true;
        f.print_quality = k_dm_print_quality_draft;
        auto d = derive_options_from_devmode_fields(f, resolutions, false,
                                                    false, true);
        CHECK(d.has_quality_resolution);
        CHECK((d.quality_resolution == printer_resolution{300, 300}));
        f.print_quality = k_dm_print_quality_low;
        d = derive_options_from_devmode_fields(f, resolutions, false, false,
                                               true);
        CHECK((d.quality_resolution == printer_resolution{300, 300}));
        f.print_quality = k_dm_print_quality_medium;
        d = derive_options_from_devmode_fields(f, resolutions, false, false,
                                               true);
        CHECK((d.quality_resolution == printer_resolution{600, 600}));
        f.print_quality = k_dm_print_quality_high;
        d = derive_options_from_devmode_fields(f, resolutions, false, false,
                                               true);
        CHECK((d.quality_resolution == printer_resolution{1200, 1200}));

        f.print_quality = k_dm_print_quality_draft;
        d = derive_options_from_devmode_fields(f, {}, false, false, true);
        CHECK((d.quality_resolution == printer_resolution{300, 300}));
        f.print_quality = k_dm_print_quality_high;
        d = derive_options_from_devmode_fields(f, {}, false, false, true);
        CHECK((d.quality_resolution == printer_resolution{1200, 1200}));
        f.print_quality = k_dm_print_quality_medium;
        d = derive_options_from_devmode_fields(f, {}, false, false, true);
        CHECK((d.quality_resolution == printer_resolution{600, 600}));
    }
}

}  // namespace

int main() {
    test_basic_print_attempt_guard();
    test_print_dialog_request_defaults();
    test_print_dialog_outcome_values();
    test_file_print_command_state_gating();
    test_devmode_buffer_validation();
    test_derive_options_from_devmode_fields();
    test_derived_quality_resolution();

    std::printf("print_dialog_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
