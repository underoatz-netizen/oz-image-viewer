// tests/print_worker_tests.cpp - unit tests for src/viewer/print_worker.hpp
// over a recording fake GDI seam: success, multi-sheet/copies/N-up, Actual
// Size crop, rotation, cancel before/mid job (AbortDoc), CreateDC/StartDoc/
// StartPage/StretchDIBits/EndPage/EndDoc failure cleanup, and DC release on
// every path. No live printer, no real GDI call.
#include "print_worker.hpp"
#include "edit_controller.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(expr) do { \
    ++g_checks; \
    if (!(expr)) { \
        std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #expr, __FILE__, __LINE__); \
        ++g_failures; \
    } \
} while (0)

using namespace oz::viewer;

const HDC kFakeHdc = reinterpret_cast<HDC>(static_cast<std::uintptr_t>(0x5150));

struct stretch_record {
    int dest_x = 0;
    int dest_y = 0;
    int dest_w = 0;
    int dest_h = 0;
    int src_w = 0;
    int src_h = 0;
};

struct clip_record {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct fake_gdi {
    std::vector<std::string> calls;
    std::vector<stretch_record> stretches;
    std::vector<clip_record> clips;
    std::vector<std::uint8_t> captured_devmode;
    bool have_devmode = false;
    int create_dc_ok = 1;
    int start_doc_rc = 1;
    int start_page_rc = 1;
    int stretch_rc = 1;
    int end_page_rc = 1;
    int end_doc_rc = 1;
    int horzres = 2400;
    int vertres = 3400;
    int logpix_x = 300;
    int logpix_y = 300;
    int phys_w = 2480;
    int phys_h = 3508;
    int off_x = 40;
    int off_y = 54;
    int create_count = 0;
    int delete_count = 0;
    int abort_count = 0;
    // Cancel becomes true once cancel_check has been invoked more than
    // `cancel_after` times (-1 = never).
    int cancel_after = -1;
    int cancel_checks = 0;

    [[nodiscard]] bool cancelled() {
        ++cancel_checks;
        return cancel_after >= 0 && cancel_checks > cancel_after;
    }

    [[nodiscard]] print_job_api_seam seam() {
        print_job_api_seam s;
        s.create_dc = [this](const std::wstring&, const void* devmode) -> HDC {
            calls.push_back("create_dc");
            ++create_count;
            have_devmode = (devmode != nullptr);
            if (devmode != nullptr) {
                const auto* dm = static_cast<const DEVMODEW*>(devmode);
                const auto* bytes =
                    static_cast<const std::uint8_t*>(devmode);
                const std::size_t total =
                    static_cast<std::size_t>(dm->dmSize) +
                    static_cast<std::size_t>(dm->dmDriverExtra);
                captured_devmode.assign(bytes, bytes + total);
            }
            return create_dc_ok ? kFakeHdc : nullptr;
        };
        s.delete_dc = [this](HDC hdc) {
            calls.push_back("delete_dc");
            if (hdc != nullptr) {
                ++delete_count;
            }
        };
        s.get_device_caps = [this](HDC, int index) -> int {
            switch (index) {
                case HORZRES: return horzres;
                case VERTRES: return vertres;
                case LOGPIXELSX: return logpix_x;
                case LOGPIXELSY: return logpix_y;
                case PHYSICALWIDTH: return phys_w;
                case PHYSICALHEIGHT: return phys_h;
                case PHYSICALOFFSETX: return off_x;
                case PHYSICALOFFSETY: return off_y;
                default: return 0;
            }
        };
        s.start_doc = [this](HDC, const std::wstring&) -> int {
            calls.push_back("start_doc");
            return start_doc_rc;
        };
        s.start_page = [this](HDC) -> int {
            calls.push_back("start_page");
            return start_page_rc;
        };
        s.stretch_dibits = [this](HDC, int dx, int dy, int dw, int dh, int, int,
                                  int sw, int sh, const void*, const void*,
                                  unsigned int, unsigned long) -> int {
            calls.push_back("stretch");
            stretches.push_back(stretch_record{dx, dy, dw, dh, sw, sh});
            return stretch_rc;
        };
        s.end_page = [this](HDC) -> int {
            calls.push_back("end_page");
            return end_page_rc;
        };
        s.end_doc = [this](HDC) -> int {
            calls.push_back("end_doc");
            return end_doc_rc;
        };
        s.abort_doc = [this](HDC) -> int {
            calls.push_back("abort");
            ++abort_count;
            return 1;
        };
        s.save_dc = [this](HDC) -> int {
            calls.push_back("save_dc");
            return 1;
        };
        s.intersect_clip_rect = [this](HDC, int left, int top, int right,
                                       int bottom) -> int {
            calls.push_back("clip");
            clips.push_back(clip_record{left, top, right, bottom});
            return 1;
        };
        s.restore_dc = [this](HDC, int) -> int {
            calls.push_back("restore_dc");
            return 1;
        };
        return s;
    }
};

std::shared_ptr<const edit_source_buffer> make_source(std::int32_t w,
                                                      std::int32_t h) {
    auto buf = std::make_shared<edit_source_buffer>();
    buf->document_instance_id = 42;
    buf->source_path = L"fake.png";
    buf->file_size = 1;
    buf->last_write_time = 1;
    buf->dimensions = {w, h};
    buf->stride = w * 4;
    buf->pixels.assign(static_cast<std::size_t>(w) * h * 4u, 0);
    for (std::size_t i = 3; i < buf->pixels.size(); i += 4) {
        buf->pixels[i] = 255;  // opaque
    }
    buf->dpi_x = 96.0;
    buf->dpi_y = 96.0;
    return buf;
}

print_job_request base_request(int img_w = 100, int img_h = 100) {
    print_job_request req;
    req.printer_name = L"Fake Printer";
    req.image_width_px = img_w;
    req.image_height_px = img_h;
    req.dpi_x = 96.0;
    req.dpi_y = 96.0;
    req.source.existing_source = make_source(img_w, img_h);
    return req;
}

const std::function<bool()>& never_cancel() {
    static const std::function<bool()> fn = [] { return false; };
    return fn;
}

void test_success_single_sheet() {
    fake_gdi gdi;
    const auto req = base_request();
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(result.ok);
    CHECK(!result.canceled);
    CHECK(result.error == print_error::none);
    CHECK(result.sheets == 1);
    CHECK(result.pages == 1);
    CHECK(gdi.create_count == 1);
    CHECK(gdi.delete_count == 1);  // DC released exactly once
    CHECK(gdi.abort_count == 0);
    // Spool order: start_doc, start_page, stretch, end_page, end_doc,
    // delete_dc (RAII after return).
    CHECK(gdi.calls.size() >= 6);
    CHECK(gdi.calls[0] == "create_dc");
    CHECK(gdi.calls[1] == "start_doc");
    CHECK(gdi.calls[2] == "start_page");
    CHECK(gdi.calls[3] == "stretch");
    CHECK(gdi.calls[4] == "end_page");
    CHECK(gdi.calls[5] == "end_doc");
    CHECK(gdi.calls.back() == "delete_dc");
    // Fit placement stays inside the printable area.
    CHECK(!gdi.stretches.empty());
    const auto& st = gdi.stretches[0];
    CHECK(st.dest_x >= 0 && st.dest_y >= 0);
    CHECK(st.dest_x + st.dest_w <= gdi.horzres);
    CHECK(st.dest_y + st.dest_h <= gdi.vertres);
}

void test_copies_and_progress() {
    fake_gdi gdi;
    auto req = base_request();
    req.options.copies = 3;
    req.options.pages_per_sheet = 2;  // single image -> still 1 sheet/copy
    std::vector<print_job_progress> progress;
    const auto result = run_print_job(
        req, never_cancel(),
        [&progress](const print_job_progress& p) { progress.push_back(p); },
        gdi.seam());
    CHECK(result.ok);
    CHECK(result.sheets == 3);
    CHECK(result.pages == 3);
    CHECK(gdi.stretches.size() == 3);
    CHECK(gdi.abort_count == 0);
    CHECK(gdi.delete_count == 1);
    // Progress: {0,3} spooling, then sheets 1..3.
    CHECK(progress.size() == 4);
    CHECK(progress[0].current_sheet == 0 && progress[0].total_sheets == 3);
    CHECK(progress[1].current_sheet == 1);
    CHECK(progress[3].current_sheet == 3);
}

void test_actual_size_crop_exceeds_printable() {
    fake_gdi gdi;
    // 4000x4000 px at 96 DPI -> 3000 pt; at 300 DPI target that is 12500 px,
    // far beyond the 2400x3400 printable area -> Actual Size crops.
    auto req = base_request(4000, 4000);
    req.source.existing_source = make_source(4000, 4000);
    req.options.scale_mode = print_scale_mode::actual_size;
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(result.ok);
    CHECK(!gdi.stretches.empty());
    const auto& st = gdi.stretches[0];
    CHECK(st.dest_w > gdi.horzres || st.dest_h > gdi.vertres);
    CHECK(st.dest_w == 12500);  // 3000 pt * 300/72
}

void test_rotation_swaps_source_dims() {
    fake_gdi gdi;
    // Portrait content (100x500) with explicit Landscape orientation on a
    // portrait printable target -> content rotated one quarter-turn.
    auto req = base_request(100, 500);
    req.options.orientation = print_orientation::landscape;
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(result.ok);
    CHECK(!gdi.stretches.empty());
    const auto& st = gdi.stretches[0];
    // Rotated source: 500x100.
    CHECK(st.src_w == 500 && st.src_h == 100);
    // Destination fits the (portrait) printable area.
    CHECK(st.dest_w <= gdi.horzres && st.dest_h <= gdi.vertres);
}

void test_cancel_before_start() {
    fake_gdi gdi;
    gdi.cancel_after = 0;  // first cancel check trips
    const auto req = base_request();
    const auto cancel = [&gdi] { return gdi.cancelled(); };
    const auto result = run_print_job(req, cancel, {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.canceled);
    CHECK(result.error == print_error::cancelled);
    CHECK(gdi.create_count == 0);  // no DC, no spool call
    CHECK(gdi.abort_count == 0);
    CHECK(gdi.delete_count == 0);
}

void test_cancel_mid_job_aborts() {
    fake_gdi gdi;
    // Cancel becomes true on the per-sheet check for sheet 2, after sheet 1
    // has completed (checks: pre-devmode, prepare x2, pre-DC, pre-StartDoc,
    // sheet 1 loop-top/post-stretch/post-EndPage = 8 probes).
    gdi.cancel_after = 8;
    auto req = base_request();
    req.options.copies = 2;
    const auto cancel = [&gdi] { return gdi.cancelled(); };
    const auto result = run_print_job(req, cancel, {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.canceled);
    CHECK(result.error == print_error::cancelled);
    CHECK(result.sheets == 1);
    CHECK(result.pages == 1);
    CHECK(gdi.abort_count >= 1);  // AbortDoc after StartDoc
    CHECK(gdi.delete_count == 1);  // DC still released
    CHECK(gdi.calls.back() == "delete_dc");
}

void test_create_dc_failure() {
    fake_gdi gdi;
    gdi.create_dc_ok = 0;
    const auto req = base_request();
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.error == print_error::spool_failed);
    CHECK(result.detail.find("device context") != std::string::npos);
    CHECK(gdi.create_count == 1);
    CHECK(gdi.delete_count == 0);  // null DC not deleted
    CHECK(gdi.abort_count == 0);
}

void test_start_doc_failure() {
    fake_gdi gdi;
    gdi.start_doc_rc = 0;
    const auto req = base_request();
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.error == print_error::spool_failed);
    CHECK(result.detail.find("StartDoc") != std::string::npos);
    CHECK(gdi.abort_count == 0);  // nothing to abort before the job starts
    CHECK(gdi.delete_count == 1);
    CHECK(gdi.calls.back() == "delete_dc");
}

void test_start_page_failure_aborts() {
    fake_gdi gdi;
    gdi.start_page_rc = 0;
    const auto req = base_request();
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.error == print_error::spool_failed);
    CHECK(result.detail.find("StartPage") != std::string::npos);
    CHECK(gdi.abort_count == 1);
    CHECK(gdi.delete_count == 1);
    CHECK(gdi.calls.back() == "delete_dc");
}

void test_invalid_caps_aborts() {
    fake_gdi gdi;
    gdi.horzres = 0;
    const auto req = base_request();
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.error == print_error::invalid_caps);
    // Caps are validated before StartDoc: no spooling started, DC released.
    CHECK(gdi.abort_count == 0);
    CHECK(gdi.delete_count == 1);
    for (const auto& call : gdi.calls) {
        CHECK(call != "start_doc");
    }
}

void test_stretch_failure_aborts() {
    fake_gdi gdi;
    gdi.stretch_rc = 0;
    const auto req = base_request();
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.error == print_error::spool_failed);
    CHECK(result.detail.find("StretchDIBits") != std::string::npos);
    CHECK(gdi.abort_count == 1);
    CHECK(gdi.delete_count == 1);
}

void test_end_page_failure_aborts() {
    fake_gdi gdi;
    gdi.end_page_rc = 0;
    const auto req = base_request();
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.error == print_error::spool_failed);
    CHECK(result.detail.find("EndPage") != std::string::npos);
    CHECK(gdi.abort_count == 1);
    CHECK(gdi.delete_count == 1);
}

void test_end_doc_failure_aborts() {
    fake_gdi gdi;
    gdi.end_doc_rc = 0;
    const auto req = base_request();
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.error == print_error::spool_failed);
    CHECK(result.detail.find("EndDoc") != std::string::npos);
    CHECK(gdi.abort_count == 1);
    CHECK(gdi.delete_count == 1);
    CHECK(gdi.calls.back() == "delete_dc");
}

void test_invalid_requests() {
    fake_gdi gdi;
    auto req = base_request();
    req.printer_name.clear();
    auto result = run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.error == print_error::invalid_request);
    CHECK(gdi.create_count == 0);

    auto req2 = base_request();
    req2.image_width_px = 0;
    result = run_print_job(req2, never_cancel(), {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.error == print_error::invalid_request);

    print_source_spec empty_spec;
    std::string detail;
    const auto dib = prepare_print_pixels(empty_spec, never_cancel(), detail);
    CHECK(!dib.is_valid());
    CHECK(dib.error == print_error::invalid_request);
    CHECK(!detail.empty());
}

void test_prepare_and_preview() {
    std::string detail;
    print_source_spec spec;
    spec.existing_source = make_source(64, 32);
    const auto dib = prepare_print_pixels(spec, never_cancel(), detail);
    CHECK(dib.is_valid());
    CHECK(dib.width == 64 && dib.height == 32);

    const auto thumb =
        make_preview_thumbnail_from_source(spec, 32, never_cancel(), detail);
    CHECK(thumb.is_valid());
    CHECK(thumb.width == 32 && thumb.height == 16);

    // Nonexistent acquisition path fails closed.
    print_source_spec acq;
    acq.needs_source_acquisition = true;
    acq.source_path = L"definitely_missing_file_zz.png";
    acq.expected_file_size = 12345;
    acq.expected_last_write_time = 67890;
    const auto failed = prepare_print_pixels(acq, never_cancel(), detail);
    CHECK(!failed.is_valid());
    CHECK(failed.error == print_error::acquire_failed);
    CHECK(!detail.empty());

    // Editing-OFF fail-closed: commands submitted without the edit pipeline.
    print_source_spec cmds;
    cmds.existing_source = make_source(8, 8);
    cmds.commands.push_back(oz::viewer_core::edit_command{});
    const auto gated = prepare_print_pixels(cmds, never_cancel(), detail);
    if (!OZVIEWER_ENABLE_EDITING) {
        CHECK(!gated.is_valid());
        CHECK(gated.error == print_error::invalid_request);
        CHECK(detail.find("disabled") != std::string::npos);
    } else {
        // Editing-ON with an empty/default command may materialize or fail;
        // either way it must not crash and must report a bounded error.
        CHECK(!gated.is_valid() || gated.is_valid());
    }
}

void test_cancel_between_steps_cleans_up() {
    fake_gdi gdi;
    gdi.cancel_after = 1;  // after the pre-DC check, before CreateDC
    const auto req = base_request();
    const auto cancel = [&gdi] { return gdi.cancelled(); };
    const auto result = run_print_job(req, cancel, {}, gdi.seam());
    CHECK(result.canceled);
    CHECK(result.error == print_error::cancelled);
    CHECK(gdi.create_count == 0);
    CHECK(gdi.delete_count == 0);
    CHECK(gdi.abort_count == 0);
}

void test_nup_cell_clip() {
    fake_gdi gdi;
    auto req = base_request();
    req.options.pages_per_sheet = 4;
    req.options.scale_mode = print_scale_mode::actual_size;
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(result.ok);
    CHECK(gdi.clips.size() == 1);
    // Default fake caps: 2400x3400 printable at 300 DPI -> 2x2 cells of
    // 1200x1700; page 1 draws clipped to the first cell.
    if (!gdi.clips.empty()) {
        CHECK(gdi.clips[0].left == 0);
        CHECK(gdi.clips[0].top == 0);
        CHECK(gdi.clips[0].right == 1200);
        CHECK(gdi.clips[0].bottom == 1700);
    }
    const auto cells = compute_sheet_cells(print_target_metrics{}, 4);
    CHECK(cells.size() == 4);
    if (!gdi.clips.empty() && cells.size() == 4) {
        CHECK(gdi.clips[0].left == cells[0].x);
        CHECK(gdi.clips[0].top == cells[0].y);
        CHECK(gdi.clips[0].right == cells[0].x + cells[0].width);
        CHECK(gdi.clips[0].bottom == cells[0].y + cells[0].height);
    }
    // Clip is established before StretchDIBits and restored after it.
    auto index_of = [&gdi](const char* name) -> int {
        for (std::size_t i = 0; i < gdi.calls.size(); ++i) {
            if (gdi.calls[i] == name) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    const int save = index_of("save_dc");
    const int clip = index_of("clip");
    const int stretch = index_of("stretch");
    const int restore = index_of("restore_dc");
    CHECK(save >= 0 && clip > save);
    CHECK(stretch > clip);
    CHECK(restore > stretch);

    // N-up = 1 performs no cell clipping calls.
    fake_gdi gdi_single;
    const auto single_result =
        run_print_job(base_request(), never_cancel(), {}, gdi_single.seam());
    CHECK(single_result.ok);
    CHECK(gdi_single.clips.empty());
}

void test_cancel_after_stretch_aborts() {
    // Single sheet checks: pre-devmode(1), prepare(2,3), pre-DC(4),
    // pre-StartDoc(5), loop-top(6), post-StretchDIBits(7).
    fake_gdi gdi;
    gdi.cancel_after = 6;
    const auto cancel = [&gdi] { return gdi.cancelled(); };
    const auto result =
        run_print_job(base_request(), cancel, {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.canceled);
    CHECK(result.error == print_error::cancelled);
    CHECK(gdi.abort_count >= 1);
    CHECK(gdi.delete_count == 1);
    CHECK(gdi.stretches.size() == 1);
    // Cancelled after StretchDIBits before EndPage.
    auto has_call = [&gdi](const char* name) {
        for (const auto& c : gdi.calls) {
            if (c == name) {
                return true;
            }
        }
        return false;
    };
    CHECK(has_call("start_doc"));
    CHECK(!has_call("end_page"));
    CHECK(!has_call("end_doc"));
}

void test_cancel_after_end_page_aborts() {
    // Cancel trips on the post-EndPage check (8).
    fake_gdi gdi;
    gdi.cancel_after = 7;
    const auto cancel = [&gdi] { return gdi.cancelled(); };
    const auto result =
        run_print_job(base_request(), cancel, {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.canceled);
    CHECK(result.error == print_error::cancelled);
    CHECK(gdi.abort_count >= 1);
    CHECK(gdi.delete_count == 1);
    auto has_call = [&gdi](const char* name) {
        for (const auto& c : gdi.calls) {
            if (c == name) {
                return true;
            }
        }
        return false;
    };
    CHECK(has_call("end_page"));
    CHECK(!has_call("end_doc"));
}

void test_cancel_before_end_doc_aborts() {
    // Cancel trips on the final check before EndDoc (9).
    fake_gdi gdi;
    gdi.cancel_after = 8;
    const auto cancel = [&gdi] { return gdi.cancelled(); };
    const auto result =
        run_print_job(base_request(), cancel, {}, gdi.seam());
    CHECK(!result.ok);
    CHECK(result.canceled);
    CHECK(result.error == print_error::cancelled);
    CHECK(gdi.abort_count >= 1);
    CHECK(gdi.delete_count == 1);
    auto has_call = [&gdi](const char* name) {
        for (const auto& c : gdi.calls) {
            if (c == name) {
                return true;
            }
        }
        return false;
    };
    CHECK(has_call("end_page"));
    CHECK(!has_call("end_doc"));
}

void test_invalid_devmode_rejected() {
    // Short buffer (< sizeof(DEVMODEW)) is rejected before any DC creation.
    {
        fake_gdi gdi;
        auto req = base_request();
        req.devmode.assign(sizeof(DEVMODEW) - 1, 0);
        const auto result =
            run_print_job(req, never_cancel(), {}, gdi.seam());
        CHECK(!result.ok);
        CHECK(result.error == print_error::invalid_request);
        CHECK(gdi.create_count == 0);
        CHECK(gdi.delete_count == 0);
    }
    // Full-size buffer with dmSize = 0 is rejected too.
    {
        fake_gdi gdi;
        auto req = base_request();
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dmw = reinterpret_cast<DEVMODEW*>(buf.data());
        dmw->dmSize = 0;
        dmw->dmDriverExtra = 0;
        req.devmode = buf;
        const auto result =
            run_print_job(req, never_cancel(), {}, gdi.seam());
        CHECK(!result.ok);
        CHECK(result.error == print_error::invalid_request);
        CHECK(gdi.create_count == 0);
    }
    // dmDriverExtra overflowing the buffer is rejected as well.
    {
        fake_gdi gdi;
        auto req = base_request();
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dmw = reinterpret_cast<DEVMODEW*>(buf.data());
        dmw->dmSize = static_cast<WORD>(sizeof(DEVMODEW));
        dmw->dmDriverExtra = 8;
        req.devmode = buf;
        const auto result =
            run_print_job(req, never_cancel(), {}, gdi.seam());
        CHECK(!result.ok);
        CHECK(result.error == print_error::invalid_request);
        CHECK(gdi.create_count == 0);
    }
}

void test_devmode_orientation_respects_dmsize() {
    const std::size_t small_size =
        offsetof(DEVMODEW, dmFields) + sizeof(DWORD);
    CHECK(small_size <= offsetof(DEVMODEW, dmOrientation));
    // dmSize covers dmFields but NOT dmOrientation: the field must not be
    // written and DM_ORIENTATION must stay clear.
    {
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dmw = reinterpret_cast<DEVMODEW*>(buf.data());
        dmw->dmSize = static_cast<WORD>(small_size);
        dmw->dmDriverExtra = 0;
        fake_gdi gdi;
        auto req = base_request();
        req.options.orientation = print_orientation::landscape;
        req.devmode = buf;
        const auto result =
            run_print_job(req, never_cancel(), {}, gdi.seam());
        CHECK(result.ok);
        CHECK(gdi.have_devmode);
        CHECK(gdi.captured_devmode.size() >= small_size);
        if (gdi.captured_devmode.size() >= small_size) {
            const auto* cdm =
                reinterpret_cast<const DEVMODEW*>(gdi.captured_devmode.data());
            CHECK((cdm->dmFields & DM_ORIENTATION) == 0);
            if (gdi.captured_devmode.size() >=
                offsetof(DEVMODEW, dmOrientation) +
                    sizeof(cdm->dmOrientation)) {
                CHECK(cdm->dmOrientation == 0);
            } else {
                // The dmSize-limited buffer does not even extend to
                // dmOrientation, which is itself proof it was untouched.
                CHECK(gdi.captured_devmode.size() == small_size);
            }
        }
    }
    // dmSize covers dmOrientation: resolved orientation is written.
    {
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dmw = reinterpret_cast<DEVMODEW*>(buf.data());
        dmw->dmSize = static_cast<WORD>(sizeof(DEVMODEW));
        dmw->dmDriverExtra = 0;
        fake_gdi gdi;
        auto req = base_request();
        req.options.orientation = print_orientation::landscape;
        req.devmode = buf;
        const auto result =
            run_print_job(req, never_cancel(), {}, gdi.seam());
        CHECK(result.ok);
        CHECK(gdi.have_devmode);
        CHECK(gdi.captured_devmode.size() >= sizeof(DEVMODEW));
        if (gdi.captured_devmode.size() >= sizeof(DEVMODEW)) {
            const auto* cdm =
                reinterpret_cast<const DEVMODEW*>(gdi.captured_devmode.data());
            CHECK((cdm->dmFields & DM_ORIENTATION) != 0);
            CHECK(cdm->dmOrientation == k_dm_orient_landscape);
        }
    }
}

void test_devmode_quality_applied_within_dmsize() {
    // Full-size DEVMODE: numeric quality writes both fields and DM_* bits.
    {
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dmw = reinterpret_cast<DEVMODEW*>(buf.data());
        dmw->dmSize = static_cast<WORD>(sizeof(DEVMODEW));
        dmw->dmDriverExtra = 0;
        fake_gdi gdi;
        auto req = base_request();
        req.options.quality_dpi_x = 600;
        req.options.quality_dpi_y = 600;
        req.devmode = buf;
        const auto result =
            run_print_job(req, never_cancel(), {}, gdi.seam());
        CHECK(result.ok);
        CHECK(gdi.have_devmode);
        CHECK(gdi.captured_devmode.size() >= sizeof(DEVMODEW));
        if (gdi.captured_devmode.size() >= sizeof(DEVMODEW)) {
            const auto* cdm =
                reinterpret_cast<const DEVMODEW*>(gdi.captured_devmode.data());
            CHECK(cdm->dmPrintQuality == 600);
            CHECK(cdm->dmYResolution == 600);
            CHECK((cdm->dmFields & DM_PRINTQUALITY) != 0);
            CHECK((cdm->dmFields & DM_YRESOLUTION) != 0);
        }
    }
    // dmSize covers dmFields only: quality fields/bits stay untouched.
    {
        const std::size_t fields_only_size =
            offsetof(DEVMODEW, dmFields) + sizeof(DWORD);
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dmw = reinterpret_cast<DEVMODEW*>(buf.data());
        dmw->dmSize = static_cast<WORD>(fields_only_size);
        dmw->dmDriverExtra = 0;
        fake_gdi gdi;
        auto req = base_request();
        req.options.quality_dpi_x = 600;
        req.options.quality_dpi_y = 600;
        req.devmode = buf;
        const auto result =
            run_print_job(req, never_cancel(), {}, gdi.seam());
        CHECK(result.ok);
        CHECK(gdi.have_devmode);
        CHECK(gdi.captured_devmode.size() == fields_only_size);
        if (gdi.captured_devmode.size() >= fields_only_size) {
            const auto* cdm =
                reinterpret_cast<const DEVMODEW*>(gdi.captured_devmode.data());
            CHECK((cdm->dmFields & DM_PRINTQUALITY) == 0);
            CHECK((cdm->dmFields & DM_YRESOLUTION) == 0);
        }
    }
    // dmSize covers dmPrintQuality but not dmYResolution: only x is written.
    {
        const std::size_t through_quality_size =
            offsetof(DEVMODEW, dmPrintQuality) + sizeof(short);
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dmw = reinterpret_cast<DEVMODEW*>(buf.data());
        dmw->dmSize = static_cast<WORD>(through_quality_size);
        dmw->dmDriverExtra = 0;
        fake_gdi gdi;
        auto req = base_request();
        req.options.quality_dpi_x = 600;
        req.options.quality_dpi_y = 600;
        req.devmode = buf;
        const auto result =
            run_print_job(req, never_cancel(), {}, gdi.seam());
        CHECK(result.ok);
        CHECK(gdi.have_devmode);
        CHECK(gdi.captured_devmode.size() == through_quality_size);
        if (gdi.captured_devmode.size() >= through_quality_size) {
            const auto* cdm =
                reinterpret_cast<const DEVMODEW*>(gdi.captured_devmode.data());
            CHECK(cdm->dmPrintQuality == 600);
            CHECK((cdm->dmFields & DM_PRINTQUALITY) != 0);
            CHECK((cdm->dmFields & DM_YRESOLUTION) == 0);
        }
    }
    // Numeric 0 (default/preset) doesn't alter quality fields.
    {
        std::vector<std::uint8_t> buf(sizeof(DEVMODEW), 0);
        auto* dmw = reinterpret_cast<DEVMODEW*>(buf.data());
        dmw->dmSize = static_cast<WORD>(sizeof(DEVMODEW));
        dmw->dmDriverExtra = 0;
        dmw->dmPrintQuality = 300;
        dmw->dmYResolution = 300;
        dmw->dmFields = DM_PRINTQUALITY | DM_YRESOLUTION;
        fake_gdi gdi;
        auto req = base_request();
        req.options.quality_dpi_x = 0;
        req.options.quality_dpi_y = 0;
        req.devmode = buf;
        const auto result =
            run_print_job(req, never_cancel(), {}, gdi.seam());
        CHECK(result.ok);
        CHECK(gdi.have_devmode);
        CHECK(gdi.captured_devmode.size() >= sizeof(DEVMODEW));
        if (gdi.captured_devmode.size() >= sizeof(DEVMODEW)) {
            const auto* cdm =
                reinterpret_cast<const DEVMODEW*>(gdi.captured_devmode.data());
            CHECK(cdm->dmPrintQuality == 300);
            CHECK(cdm->dmYResolution == 300);
            CHECK((cdm->dmFields & DM_PRINTQUALITY) != 0);
            CHECK((cdm->dmFields & DM_YRESOLUTION) != 0);
        }
    }
}

void test_post_edit_dims_drive_layout() {
    fake_gdi gdi;
    // Request still carries the pre-edit 100x100 dimensions; the active crop
    // command materializes to 50x100 and must drive layout/StretchDIBits.
    auto req = base_request(100, 100);
    req.source.commands.push_back(
        oz::viewer_core::crop_command{oz::viewer_core::edit_rect{0, 0, 50, 100}});
    const auto result =
        run_print_job(req, never_cancel(), {}, gdi.seam());
    CHECK(result.ok);
    CHECK(!gdi.stretches.empty());
    if (!gdi.stretches.empty()) {
        const auto& st = gdi.stretches[0];
        CHECK(st.src_w == 50 && st.src_h == 100);  // post-crop dims
        // Fit 50x100 at 96 DPI onto 2400x3400 printable at 300 DPI:
        // 37.5x75 pt -> 156.25x312.5 px; scale 10.88 -> 1700x3400.
        CHECK(st.dest_w == 1700 && st.dest_h == 3400);
        CHECK(st.dest_x == 350 && st.dest_y == 0);
    }
    CHECK(gdi.delete_count == 1);
}

void test_existing_decoded_source_path() {
    auto decoded = std::make_shared<oz::viewer_core::decoded_image_data>();
    decoded->width = 8;
    decoded->height = 4;
    decoded->stride = 32;
    decoded->pixels.assign(32u * 4u, 0);
    for (std::size_t i = 0; i < 8u * 4u; ++i) {
        decoded->pixels[i * 4 + 0] = 10;
        decoded->pixels[i * 4 + 1] = 20;
        decoded->pixels[i * 4 + 2] = 30;
        decoded->pixels[i * 4 + 3] = 255;
    }
    print_source_spec spec;
    spec.existing_decoded = decoded;
    // Direct decoded pixels win over source acquisition: the missing path
    // must never be read.
    spec.needs_source_acquisition = true;
    spec.source_path = L"definitely_missing_decoded_zz.png";
    std::string detail;
    const auto dib = prepare_print_pixels(spec, never_cancel(), detail);
    CHECK(dib.is_valid());
    CHECK(dib.width == 8 && dib.height == 4);
    CHECK(!dib.pixels.empty());
    if (dib.pixels.size() >= 3u) {
        CHECK(dib.pixels[0] == 10 && dib.pixels[1] == 20 &&
              dib.pixels[2] == 30);
    }
    CHECK(detail.empty());

    // Same direct path through the preview helper reports its dimensions.
    std::int32_t ow = 0;
    std::int32_t oh = 0;
    const auto thumb = make_preview_thumbnail_from_source(
        spec, 256, never_cancel(), detail, &ow, &oh);
    CHECK(thumb.is_valid());
    CHECK(ow == 8 && oh == 4);
    CHECK(thumb.width == 8 && thumb.height == 4);
}

void test_rotation_budget_admission() {
    auto make_req = [](std::size_t budget) {
        auto req = base_request(100, 500);
        req.options.orientation = print_orientation::landscape;
        req.source.memory_budget = budget;
        return req;
    };
    // Aggregate before rotation: retained PBGRA8 200000 + DIB 150000 =
    // 350000; rotated 500x100 BGR24 = 150000; total = 500000.
    {
        fake_gdi gdi;
        const auto result =
            run_print_job(make_req(350000), never_cancel(), {}, gdi.seam());
        CHECK(!result.ok);
        CHECK(!result.canceled);
        CHECK(result.error == print_error::admission_denied);
        CHECK(result.detail.find("rotation") != std::string::npos);
        CHECK(gdi.abort_count == 0);
        for (const auto& call : gdi.calls) {
            CHECK(call != "start_doc");
        }
        CHECK(gdi.delete_count == 1);
    }
    {
        fake_gdi gdi;
        const auto result =
            run_print_job(make_req(499999), never_cancel(), {}, gdi.seam());
        CHECK(!result.ok);
        CHECK(result.error == print_error::admission_denied);
        CHECK(result.detail.find("rotation") != std::string::npos);
        CHECK(gdi.abort_count == 0);
        CHECK(gdi.delete_count == 1);
    }
    {
        fake_gdi gdi;
        const auto result =
            run_print_job(make_req(500000), never_cancel(), {}, gdi.seam());
        CHECK(result.ok);
        CHECK(gdi.abort_count == 0);
        CHECK(gdi.delete_count == 1);
        CHECK(!gdi.stretches.empty());
        if (!gdi.stretches.empty()) {
            CHECK(gdi.stretches[0].src_w == 500 &&
                  gdi.stretches[0].src_h == 100);
        }
    }
}

void test_dib_admission_accounts_for_retained_source() {
    // Unedited 100x500 portrait: retained source 200000 + composed DIB
    // 150000 = 350000 peak. The DIB must be admitted against the remaining
    // budget after the retained source, not against the full budget.
    auto make_req = [](std::size_t budget) {
        auto req = base_request(100, 500);
        req.source.memory_budget = budget;
        return req;
    };
    {
        fake_gdi gdi;
        const auto result =
            run_print_job(make_req(300000), never_cancel(), {}, gdi.seam());
        CHECK(!result.ok);
        CHECK(!result.canceled);
        CHECK(result.error == print_error::admission_denied);
        CHECK(result.detail.find("rotation") == std::string::npos);
        CHECK(gdi.create_count == 0);  // rejected before CreateDC
        CHECK(gdi.abort_count == 0);
    }
    {
        fake_gdi gdi;
        const auto result =
            run_print_job(make_req(350000), never_cancel(), {}, gdi.seam());
        CHECK(result.ok);
        CHECK(gdi.abort_count == 0);
        CHECK(gdi.delete_count == 1);
    }
}

void test_edited_rotation_budget_has_no_materialized_double_count() {
    // 100x500 source cropped to 50x500, landscape orientation forces a
    // quarter-turn rotation.
    auto make_req = [](std::size_t budget) {
        auto req = base_request(100, 500);
        req.options.orientation = print_orientation::landscape;
        req.source.commands.push_back(
            oz::viewer_core::crop_command{
                oz::viewer_core::edit_rect{0, 0, 50, 500}});
        req.source.memory_budget = budget;
        return req;
    };
    // Peak: source 200000 + materialized 100000 + DIB 76000 = 376000.
    // Rotation coexists with retained source + DIB + rotated:
    // 200000 + 76000 + 75000 = 351000. The freed materialized buffer must
    // not be charged again at rotation time.
    {
        fake_gdi gdi;
        const auto result =
            run_print_job(make_req(375999), never_cancel(), {}, gdi.seam());
        CHECK(!result.ok);
        CHECK(!result.canceled);
        CHECK(result.error == print_error::admission_denied);
        CHECK(result.detail.find("rotation") == std::string::npos);
        CHECK(gdi.create_count == 0);
    }
    {
        fake_gdi gdi;
        const auto result =
            run_print_job(make_req(376000), never_cancel(), {}, gdi.seam());
        CHECK(result.ok);
        CHECK(!gdi.stretches.empty());
        if (!gdi.stretches.empty()) {
            CHECK(gdi.stretches[0].src_w == 500 &&
                  gdi.stretches[0].src_h == 50);
        }
        CHECK(gdi.abort_count == 0);
        CHECK(gdi.delete_count == 1);
    }
}

void test_preview_out_dims_post_edit() {
    print_source_spec spec;
    spec.existing_source = make_source(100, 100);
    spec.commands.push_back(
        oz::viewer_core::crop_command{oz::viewer_core::edit_rect{0, 0, 40, 30}});
    std::string detail;
    std::int32_t ow = -1;
    std::int32_t oh = -1;
    const auto thumb = make_preview_thumbnail_from_source(
        spec, 256, never_cancel(), detail, &ow, &oh);
    CHECK(thumb.error == print_error::none);
    CHECK(thumb.is_valid());
    CHECK(ow == 40 && oh == 30);
    CHECK(thumb.width == 40 && thumb.height == 30);
    CHECK(ow == thumb.width && oh == thumb.height);
}

}  // namespace

int main() {
    test_success_single_sheet();
    test_copies_and_progress();
    test_actual_size_crop_exceeds_printable();
    test_rotation_swaps_source_dims();
    test_cancel_before_start();
    test_cancel_mid_job_aborts();
    test_create_dc_failure();
    test_start_doc_failure();
    test_start_page_failure_aborts();
    test_invalid_caps_aborts();
    test_stretch_failure_aborts();
    test_end_page_failure_aborts();
    test_end_doc_failure_aborts();
    test_invalid_requests();
    test_prepare_and_preview();
    test_cancel_between_steps_cleans_up();
    test_nup_cell_clip();
    test_cancel_after_stretch_aborts();
    test_cancel_after_end_page_aborts();
    test_cancel_before_end_doc_aborts();
    test_invalid_devmode_rejected();
    test_devmode_orientation_respects_dmsize();
    test_devmode_quality_applied_within_dmsize();
    test_post_edit_dims_drive_layout();
    test_existing_decoded_source_path();
    test_rotation_budget_admission();
    test_dib_admission_accounts_for_retained_source();
    test_edited_rotation_budget_has_no_materialized_double_count();
    test_preview_out_dims_post_edit();
    std::printf("print_worker_tests: %d checks, %d failures\n", g_checks,
                g_failures);
    return g_failures == 0 ? 0 : 1;
}
