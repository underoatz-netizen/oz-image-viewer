// src/viewer/print_dialog.cpp - in-app full-option modal Print dialog
// ("PikaPrint"; GDI/winspool only, no COM, no system Print dialog).
#include "print_dialog.hpp"

#include "print_common.hpp"
#include "print_job.hpp"
#include "print_layout.hpp"
#include "print_worker.hpp"
#include "ui_theme.hpp"
#include "viewer_strings.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace oz::viewer {

// ---------------------------------------------------------------------------
namespace {

constexpr int kIdPrinterCombo      = 3001;
constexpr int kIdPrinterProps      = 3002;
constexpr int kIdPagesGroup        = 3003;
constexpr int kIdRadioAll          = 3010;
constexpr int kIdRadioCurrent      = 3011;
constexpr int kIdRadioCustom       = 3012;
constexpr int kIdEditCustom        = 3013;
constexpr int kIdPaperCombo        = 3020;
constexpr int kIdRadioFit          = 3030;
constexpr int kIdRadioActual       = 3031;
constexpr int kIdOrientCombo       = 3040;
constexpr int kIdEditCopies        = 3050;
constexpr int kIdOutputGroup       = 3054;
constexpr int kIdColorCombo        = 3056;
constexpr int kIdQualityCombo      = 3062;
constexpr int kIdPreviewGroup      = 3060;
constexpr int kIdPreviewCanvas     = 3061;
constexpr int kIdProgressBar       = 3070;
constexpr int kIdStatusText        = 3071;

constexpr UINT kMsgPrintProgress    = WM_APP + 20;
constexpr UINT kMsgPrintFinished    = WM_APP + 21;
constexpr UINT kMsgPreviewFinished  = WM_APP + 22;

constexpr UINT_PTR kPollTimerId    = 1;
constexpr UINT kPollIntervalMs     = 50;

constexpr int kDlgWidthDlu  = 440;
constexpr int kDlgHeightDlu = 272;

struct dialog_control_layout {
    HWND hwnd = nullptr;
    RECT dlu{};
};

struct print_dialog_state {
    HWND hwnd = nullptr;
    const print_dialog_request* request = nullptr;
    print_dialog_outcome outcome = print_dialog_outcome::cancelled;

    int image_width_px = 0;
    int image_height_px = 0;
    double dpi_x = 96.0;
    double dpi_y = 96.0;

    std::vector<printer_info> printers;
    std::vector<paper_info> papers;
    std::vector<printer_resolution> resolutions;
    std::vector<printer_resolution> quality_choices;
    printer_capabilities caps{};
    print_devmode current_devmode;
    print_target_metrics metrics{};

    page_selection_mode selection_mode = page_selection_mode::all;
    std::wstring custom_range_text;
    short selected_paper_size = 0;
    print_scale_mode scale_mode = print_scale_mode::fit;
    print_orientation orientation = print_orientation::automatic;
    print_color_mode color_mode = print_color_mode::printer_default;
    printer_resolution quality_resolution{600, 600};
    int copies = 1;

    std::vector<int> resolved_pages;
    bool range_valid = false;
    print_page_placement placement;
    bool preview_will_crop = false;

    bool preview_pending = false;
    bool preview_failed = false;

    bool poll_timer_active = false;
    bool poll_timer_failed = false;
    bool dialog_ended = false;
    std::atomic<bool> preview_cancel{false};
    std::atomic<bool> preview_stop{false};   // aborts preview notify retries
    std::atomic<bool> teardown{false};       // dialog is closing/destroyed
    std::thread preview_thread;
    std::mutex preview_mutex;
    print_bgr24_dib preview_result;
    bool preview_result_ready = false;
    std::int32_t preview_result_width_px = 0;   // post-edit dims (edited)
    std::int32_t preview_result_height_px = 0;
    bool preview_thread_done = false;           // set before posting

    print_bgr24_dib base_thumb;
    print_bgr24_dib display_thumb;
    std::vector<preview_thumb_key> cached_thumb_keys;

    bool running = false;
    int total_sheets = 1;
    std::atomic<bool> cancel_flag{false};
    std::thread print_thread;
    std::mutex print_mutex;
    print_job_progress pending_progress{};
    bool progress_ready = false;
    print_job_result job_result{};
    bool job_finished = false;

    HWND combo_printer = nullptr;
    HWND btn_props = nullptr;
    HWND rb_all = nullptr;
    HWND rb_current = nullptr;
    HWND rb_custom = nullptr;
    HWND edit_custom = nullptr;
    HWND combo_paper = nullptr;
    HWND rb_fit = nullptr;
    HWND rb_actual = nullptr;
    HWND combo_orientation = nullptr;
    HWND lbl_copies = nullptr;
    HWND edit_copies = nullptr;
    HWND lbl_color = nullptr;
    HWND combo_color = nullptr;
    HWND lbl_quality = nullptr;
    HWND combo_quality = nullptr;
    HWND preview_canvas = nullptr;
    HWND progress_bar = nullptr;
    HWND txt_status = nullptr;
    HWND btn_print = nullptr;
    HWND btn_cancel = nullptr;

    // Owner-draw preview back buffer (double buffering, recreated on canvas
    // size change, released in WM_DESTROY).
    HDC preview_back_dc = nullptr;
    HBITMAP preview_back_bitmap = nullptr;
    HGDIOBJ preview_back_old_bitmap = nullptr;
    int preview_back_width = 0;
    int preview_back_height = 0;

    HFONT font = nullptr;
    bool font_owned = false;
    UINT dpi = 96;
    bool high_contrast = false;
    theme_mode theme = theme_mode::light;
    theme_palette palette{};
    COLORREF color_bg = 0;
    COLORREF color_text = 0;
    COLORREF color_text_disabled = 0;
    COLORREF color_edit_bg = 0;
    COLORREF color_edit_text = 0;
    HBRUSH brush_bg = nullptr;
    bool brush_bg_owned = false;
    HBRUSH brush_edit_bg = nullptr;
    bool brush_edit_bg_owned = false;
    bool show_error = false;
    bool in_update = false;

    // Child DLU rectangles captured at creation so WM_DPICHANGED can relayout
    // every control with the new dialog DPI without re-creating controls.
    static constexpr int kMaxLayoutItems = 48;
    dialog_control_layout control_layout[kMaxLayoutItems]{};
    int control_layout_count = 0;
};

void ensure_poll_timer(print_dialog_state& st) noexcept {
    if (st.hwnd == nullptr || st.poll_timer_active) {
        return;
    }
    if (!st.running && !st.preview_pending) {
        return;
    }
    if (SetTimer(st.hwnd, kPollTimerId, kPollIntervalMs, nullptr) != 0) {
        st.poll_timer_active = true;
        st.poll_timer_failed = false;
    } else {
        // Timer creation failed (extreme resource exhaustion). The dialog
        // proc falls back to draining shared worker state on ordinary
        // WM_PAINT/WM_ACTIVATE/WM_MOUSEMOVE input and on Cancel click.
        st.poll_timer_failed = true;
    }
}

void stop_poll_timer_if_idle(print_dialog_state& st) noexcept {
    if (!st.poll_timer_active || st.running || st.preview_pending) {
        return;
    }
    if (st.hwnd != nullptr) {
        KillTimer(st.hwnd, kPollTimerId);
    }
    st.poll_timer_active = false;
}

// Non-blocking worker notification. Never uses SendMessageW: the UI thread
// may be joining this worker (handle_*_finished / WM_DESTROY), which would
// deadlock a synchronous send. Bounded PostMessage retries cover a
// transiently full queue; if all fail, the dialog's state flags are drained
// by the poll timer (or the timerless WM_PAINT/WM_ACTIVATE/Cancel fallback).
void notify_dialog(HWND hwnd, UINT msg,
                   const std::atomic<bool>* abort = nullptr) noexcept {
    if (hwnd == nullptr) {
        return;
    }
    if (abort != nullptr && abort->load(std::memory_order_relaxed)) {
        return;
    }
    if (PostMessageW(hwnd, msg, 0, 0) != 0) {
        return;
    }
    for (int attempt = 0; attempt < 40 && IsWindow(hwnd); ++attempt) {
        if (abort != nullptr && abort->load(std::memory_order_relaxed)) {
            return;
        }
        Sleep(5);
        if (PostMessageW(hwnd, msg, 0, 0) != 0) {
            return;
        }
    }
}

void end_print_dialog(print_dialog_state& st, int id) noexcept {
    if (st.dialog_ended) {
        return;
    }
    st.dialog_ended = true;
    // Signal cooperative cancel + notify abort BEFORE EndDialog/WM_DESTROY so
    // a running preview/print worker exits promptly instead of the join
    // waiting for a full loop or notify retry.
    st.preview_cancel.store(true, std::memory_order_relaxed);
    st.preview_stop.store(true, std::memory_order_relaxed);
    st.teardown.store(true, std::memory_order_relaxed);
    if (st.hwnd != nullptr) {
        EndDialog(st.hwnd, id);
    }
}

bool request_has_active_edits(const print_dialog_state& st) noexcept {
    return st.request != nullptr && !st.request->source.commands.empty();
}

void enable_ctl(HWND control, bool enabled) noexcept {
    if (control != nullptr) {
        EnableWindow(control, enabled ? TRUE : FALSE);
    }
}

void set_status_text(print_dialog_state& st, std::wstring_view text,
                     bool is_error) noexcept {
    constexpr std::size_t kMaxChars = 140;
    std::wstring bounded(text.substr(0, std::min(text.size(), kMaxChars)));
    for (auto& ch : bounded) {
        if (ch == L'\n' || ch == L'\r' || ch == L'\t') {
            ch = L' ';
        }
    }
    st.show_error = is_error;
    if (st.txt_status != nullptr) {
        SetWindowTextW(st.txt_status, bounded.c_str());
        InvalidateRect(st.txt_status, nullptr, TRUE);
    }
}

std::wstring read_edit_text(HWND edit) noexcept {
    if (edit == nullptr) {
        return {};
    }
    wchar_t buf[256]{};
    const int len = GetWindowTextW(edit, buf, static_cast<int>(std::size(buf)));
    if (len <= 0) {
        return {};
    }
    return std::wstring(buf, static_cast<std::size_t>(len));
}

int parse_copies_text(const wchar_t* text) noexcept {
    if (text == nullptr) {
        return 1;
    }
    unsigned long long value = 0;
    bool any = false;
    for (const wchar_t* p = text; *p != L'\0'; ++p) {
        if (*p >= L'0' && *p <= L'9') {
            any = true;
            value = value * 10ULL + static_cast<unsigned long long>(*p - L'0');
            if (value > 1000000ULL) {
                value = 1000000ULL;
            }
        } else if (*p == L' ' || *p == L'\t') {
            continue;
        } else {
            return 1;
        }
    }
    if (!any) {
        return 1;
    }
    return validate_copies(static_cast<int>(value));
}

std::wstring widen_detail(const std::string& detail) noexcept {
    std::wstring out;
    out.reserve(detail.size());
    for (unsigned char ch : detail) {
        out.push_back(static_cast<wchar_t>(ch));
    }
    return out;
}

std::wstring current_printer_name(const print_dialog_state& st) noexcept {
    if (st.combo_printer == nullptr) {
        return {};
    }
    const LRESULT sel = SendMessageW(st.combo_printer, CB_GETCURSEL, 0, 0);
    if (sel < 0 || static_cast<std::size_t>(sel) >= st.printers.size()) {
        return {};
    }
    return st.printers[static_cast<std::size_t>(sel)].name;
}

image_size_pt current_natural_size_pt(const print_dialog_state& st) noexcept {
    return image_natural_size_pt(st.image_width_px, st.image_height_px,
                                 st.dpi_x, st.dpi_y);
}

// Mirrors print_worker's orientation resolution so the preview target metrics
// reflect the same orientation the worker will request from the printer DC.
void apply_resolved_orientation(const print_dialog_state& st,
                                DEVMODEW* dmw) noexcept {
    if (dmw == nullptr) {
        return;
    }
    const image_size_pt natural = current_natural_size_pt(st);
    if (natural.width_pt <= 0.0 || natural.height_pt <= 0.0) {
        return;
    }
    if (dmw->dmSize <
        offsetof(DEVMODEW, dmOrientation) + sizeof(dmw->dmOrientation)) {
        return;
    }
    const print_orientation effective = resolve_orientation(
        st.orientation, natural.width_pt, natural.height_pt);
    dmw->dmOrientation = (effective == print_orientation::landscape)
                             ? k_dm_orient_landscape
                             : k_dm_orient_portrait;
    dmw->dmFields |= DM_ORIENTATION;
}

bool devmode_field_set(const DEVMODEW* dm, std::size_t field_offset,
                       std::size_t field_size, DWORD field_mask) noexcept {
    if (dm == nullptr) {
        return false;
    }
    if (dm->dmSize < field_offset + field_size) {
        return false;
    }
    return (dm->dmFields & field_mask) != 0;
}

// Reads the representable option fields from a driver-returned DEVMODE.
// Fields outside dmSize or not flagged in dmFields are reported absent.
devmode_option_fields read_devmode_option_fields(const DEVMODEW* dm) noexcept {
    devmode_option_fields f{};
    if (dm == nullptr) {
        return f;
    }
    if (devmode_field_set(dm, offsetof(DEVMODEW, dmPaperSize),
                          sizeof(dm->dmPaperSize), DM_PAPERSIZE)) {
        f.has_paper_size = true;
        f.paper_size = dm->dmPaperSize;
    }
    if (devmode_field_set(dm, offsetof(DEVMODEW, dmOrientation),
                          sizeof(dm->dmOrientation), DM_ORIENTATION)) {
        f.has_orientation = true;
        f.orientation = dm->dmOrientation;
    }
    if (devmode_field_set(dm, offsetof(DEVMODEW, dmColor),
                          sizeof(dm->dmColor), DM_COLOR)) {
        f.has_color = true;
        f.color = dm->dmColor;
    }
    if (devmode_field_set(dm, offsetof(DEVMODEW, dmDuplex),
                          sizeof(dm->dmDuplex), DM_DUPLEX)) {
        f.has_duplex = true;
        f.duplex = dm->dmDuplex;
    }
    if (devmode_field_set(dm, offsetof(DEVMODEW, dmPrintQuality),
                          sizeof(dm->dmPrintQuality), DM_PRINTQUALITY)) {
        f.has_print_quality = true;
        f.print_quality = dm->dmPrintQuality;
    }
    if (devmode_field_set(dm, offsetof(DEVMODEW, dmYResolution),
                          sizeof(dm->dmYResolution), DM_YRESOLUTION)) {
        f.has_y_resolution = true;
        f.y_resolution = dm->dmYResolution;
    }
    return f;
}

void rebuild_quality_choices(print_dialog_state& st) noexcept {
    st.quality_choices = build_print_quality_choices();
}

void select_quality_from_devmode(print_dialog_state& st) noexcept {
    devmode_option_fields fields{};
    if (is_valid_devmode(st.current_devmode)) {
        fields = read_devmode_option_fields(
            reinterpret_cast<const DEVMODEW*>(st.current_devmode.bytes.data()));
    }
    st.quality_resolution =
        select_print_quality_from_devmode_fields(fields);
}

int quality_choice_index_for_state(const print_dialog_state& st) noexcept {
    if (st.quality_choices.empty()) {
        return -1;
    }
    int index =
        find_print_quality_choice_index(st.quality_choices, st.quality_resolution);
    if (index < 0) {
        index = nearest_print_quality_choice_index(st.quality_choices,
                                                    st.quality_resolution);
    }
    return index < 0 ? 0 : index;
}

void apply_quality_selection_to_request(const print_dialog_state& st,
                                        print_devmode_request& dreq) noexcept {
    if (st.quality_resolution.x_dpi > 0 &&
        st.quality_resolution.y_dpi > 0) {
        dreq.quality_dpi_x = st.quality_resolution.x_dpi;
        dreq.quality_dpi_y = st.quality_resolution.y_dpi;
    }
    const std::size_t count = st.quality_choices.size();
    const int index = quality_choice_index_for_state(st);
    if (count > 0 && index >= 0) {
        if (static_cast<std::size_t>(index) == 0) {
            dreq.quality = print_quality_mode::fast;
        } else if (static_cast<std::size_t>(index) + 1 == count) {
            dreq.quality = print_quality_mode::detailed;
        } else {
            dreq.quality = print_quality_mode::medium;
        }
    }
}

void sync_paper_combo_selection(print_dialog_state& st) noexcept {
    if (st.combo_paper == nullptr) {
        return;
    }
    int sel = 0;
    if (st.selected_paper_size != 0) {
        for (std::size_t i = 0; i < st.papers.size(); ++i) {
            if (st.papers[i].paper_size == st.selected_paper_size) {
                sel = static_cast<int>(i) + 1;
                break;
            }
        }
    }
    SendMessageW(st.combo_paper, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
}

void sync_orientation_combo_selection(print_dialog_state& st) noexcept {
    if (st.combo_orientation == nullptr) {
        return;
    }
    int sel = 0;
    if (st.orientation == print_orientation::portrait) {
        sel = 1;
    } else if (st.orientation == print_orientation::landscape) {
        sel = 2;
    }
    SendMessageW(st.combo_orientation, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
}

// Applies the current options to a copy of the printer default DEVMODE and
// queries the target metrics via the same pure mappings used by the print job.
void refresh_metrics(print_dialog_state& st) noexcept {
    const std::wstring printer = current_printer_name(st);
    print_devmode dm = st.current_devmode;
    if (!printer.empty() && is_valid_devmode(dm)) {
        print_devmode_request dreq{};
        dreq.paper_size = st.selected_paper_size;
        dreq.color = st.color_mode;
        dreq.duplex = resolve_effective_duplex_mode(
            print_duplex_mode::simplex, st.caps.duplex_supported);
        apply_quality_selection_to_request(st, dreq);
        dreq.orientation = st.orientation;
        if (!apply_options_to_devmode(printer, dm, dreq, st.caps,
                                      st.resolutions, st.papers) ||
            !is_valid_devmode(dm)) {
            dm.valid = false;
            dm.bytes.clear();
        } else {
            auto* dmw = reinterpret_cast<DEVMODEW*>(dm.bytes.data());
            apply_resolved_orientation(st, dmw);
        }
    }
    st.metrics = query_target_metrics(printer, dm);
}

void populate_papers(print_dialog_state& st) noexcept {
    const std::wstring printer = current_printer_name(st);
    st.papers = enumerate_papers(printer);
    if (st.combo_paper == nullptr) {
        return;
    }
    SendMessageW(st.combo_paper, CB_RESETCONTENT, 0, 0);
    const std::wstring def = viewer_string(IDS_PRINT_PAPER_DEFAULT);
    SendMessageW(st.combo_paper, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(def.c_str()));
    for (const auto& p : st.papers) {
        std::wstring label = p.name;
        if (p.width_mm > 0 && p.height_mm > 0) {
            wchar_t suffix[64]{};
            swprintf_s(suffix, L" (%d x %d mm)", p.width_mm, p.height_mm);
            label += suffix;
        }
        SendMessageW(st.combo_paper, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(label.c_str()));
    }
    std::vector<short> codes;
    codes.reserve(st.papers.size());
    for (const auto& p : st.papers) {
        codes.push_back(p.paper_size);
    }
    short target = resolve_effective_paper_size(st.selected_paper_size, codes);
    if (target == 0) {
        for (const auto& p : st.papers) {
            if (p.paper_size == static_cast<short>(DMPAPER_A4)) {
                target = static_cast<short>(DMPAPER_A4);
                break;
            }
        }
    }
    int sel = 0;
    if (target != 0) {
        for (std::size_t i = 0; i < st.papers.size(); ++i) {
            if (st.papers[i].paper_size == target) {
                sel = static_cast<int>(i) + 1;
                break;
            }
        }
    }
    st.selected_paper_size =
        (sel > 0 && static_cast<std::size_t>(sel - 1) < st.papers.size())
            ? st.papers[static_cast<std::size_t>(sel - 1)].paper_size
            : 0;
    SendMessageW(st.combo_paper, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
}

void populate_output_controls(print_dialog_state& st) noexcept {
    const std::wstring s_default = viewer_string(IDS_PRINT_COLOR_DEFAULT);
    const std::wstring s_color = viewer_string(IDS_PRINT_COLOR_COLOR);
    const std::wstring s_mono = viewer_string(IDS_PRINT_COLOR_MONO);

    if (st.combo_color != nullptr) {
        SendMessageW(st.combo_color, CB_RESETCONTENT, 0, 0);
        SendMessageW(st.combo_color, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(s_default.c_str()));
        if (st.caps.color_supported) {
            SendMessageW(st.combo_color, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(s_color.c_str()));
            SendMessageW(st.combo_color, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(s_mono.c_str()));
            int sel = 0;
            if (st.color_mode == print_color_mode::color) {
                sel = 1;
            } else if (st.color_mode == print_color_mode::monochrome) {
                sel = 2;
            }
            SendMessageW(st.combo_color, CB_SETCURSEL,
                         static_cast<WPARAM>(sel), 0);
        } else {
            st.color_mode =
                resolve_effective_color_mode(st.color_mode, false);
            SendMessageW(st.combo_color, CB_SETCURSEL, 0, 0);
        }
    }

    if (st.combo_quality != nullptr) {
        if (st.quality_choices.empty()) {
            rebuild_quality_choices(st);
        }
        SendMessageW(st.combo_quality, CB_RESETCONTENT, 0, 0);
        for (const auto& choice : st.quality_choices) {
            const std::wstring label = format_print_quality_label(choice);
            SendMessageW(st.combo_quality, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(label.c_str()));
        }
        int sel = quality_choice_index_for_state(st);
        if (sel < 0) {
            sel = 0;
        }
        if (static_cast<std::size_t>(sel) < st.quality_choices.size()) {
            st.quality_resolution = st.quality_choices[static_cast<std::size_t>(sel)];
        }
        SendMessageW(st.combo_quality, CB_SETCURSEL,
                     static_cast<WPARAM>(sel), 0);
    }
}

void on_printer_changed(print_dialog_state& st) noexcept {
    const std::wstring printer = current_printer_name(st);
    st.caps = query_printer_capabilities(printer, &st.resolutions);
    st.current_devmode = query_default_devmode(printer);
    if (!is_valid_devmode(st.current_devmode)) {
        st.current_devmode = print_devmode{};
    }
    rebuild_quality_choices(st);
    select_quality_from_devmode(st);
    populate_papers(st);
    populate_output_controls(st);
    refresh_metrics(st);
}

void refresh_thumb(print_dialog_state& st) noexcept {
    std::vector<preview_thumb_key> desired;
    const bool have_page = !st.resolved_pages.empty();
    if (have_page && st.base_thumb.is_valid() && !st.preview_pending &&
        !st.preview_failed) {
        desired.push_back(preview_thumb_key{
            0, rotation_quarters_for_placement(st.placement)});
    }
    if (preview_thumb_cache_valid(st.cached_thumb_keys, desired) &&
        (desired.empty() || st.display_thumb.is_valid())) {
        return;
    }
    if (desired.empty()) {
        st.display_thumb = print_bgr24_dib{};
        st.cached_thumb_keys.clear();
        return;
    }
    const int rot = desired[0].rotation;
    if (rot == 0) {
        st.display_thumb = st.base_thumb;
    } else {
        const std::function<bool()> cancel_check = [&st]() noexcept {
            return st.preview_cancel.load(std::memory_order_relaxed);
        };
        st.display_thumb =
            rotate_bgr24_quarters(st.base_thumb, rot, 0, cancel_check);
    }
    if (!st.display_thumb.is_valid()) {
        st.display_thumb = print_bgr24_dib{};
        st.cached_thumb_keys.clear();
        return;
    }
    st.cached_thumb_keys = std::move(desired);
}

void update_controls_state(print_dialog_state& st, bool update_status) noexcept {
    const bool idle = !st.running;
    const bool have_printer = !current_printer_name(st).empty();
    const bool custom = (st.selection_mode == page_selection_mode::custom);
    const bool quality_enabled =
        have_printer && !st.quality_choices.empty();

    enable_ctl(st.combo_printer, idle && !st.printers.empty());
    enable_ctl(st.btn_props, idle && have_printer);
    enable_ctl(st.rb_all, idle);
    enable_ctl(st.rb_current, idle);
    enable_ctl(st.rb_custom, idle);
    enable_ctl(st.edit_custom, idle && custom);
    enable_ctl(st.combo_paper, idle && have_printer);
    enable_ctl(st.rb_fit, idle);
    enable_ctl(st.rb_actual, idle);
    enable_ctl(st.combo_orientation, idle);
    enable_ctl(st.lbl_copies, idle);
    enable_ctl(st.edit_copies, idle);
    enable_ctl(st.combo_color, idle && st.caps.color_supported);
    enable_ctl(st.lbl_color, idle && st.caps.color_supported);
    enable_ctl(st.combo_quality, idle && quality_enabled);
    enable_ctl(st.lbl_quality, idle && quality_enabled);
    // Unedited images have request dims immediately (geometry is already
    // known) so Print is allowed while the thumbnail renders. Edited images
    // adopt post-edit materialized dims only when the preview worker finishes,
    // so only they wait on preview_pending.
    const bool edited_source = request_has_active_edits(st);
    const bool geometry_ready = !edited_source || !st.preview_pending;
    const bool can_print = idle && geometry_ready && have_printer &&
                           st.range_valid && !st.resolved_pages.empty();
    enable_ctl(st.btn_print, can_print);
    enable_ctl(st.btn_cancel, true);

    if (update_status && idle) {
        std::wstring text;
        bool is_error = false;
        if (st.printers.empty() || !have_printer) {
            text = viewer_string(IDS_PRINT_ERR_NO_PRINTERS);
            is_error = true;
        } else if (!st.range_valid || st.resolved_pages.empty()) {
            text = viewer_string(IDS_PRINT_ERR_INVALID_RANGE);
            is_error = true;
        } else if (st.preview_pending) {
            text = viewer_string(IDS_PRINT_STATUS_PREPARING_PREVIEW);
        } else if (st.preview_failed) {
            text = viewer_string(IDS_PRINT_ERR_PREVIEW);
            is_error = true;
        } else if (st.preview_will_crop) {
            text = viewer_string(IDS_PRINT_WARN_CROP);
            is_error = true;
        } else {
            text = viewer_string(IDS_PRINT_STATUS_READY);
        }
        set_status_text(st, text, is_error);
    }
}

void recompute_options(print_dialog_state& st, bool metrics_dirty) noexcept {
    if (st.in_update) {
        return;
    }
    st.custom_range_text = read_edit_text(st.edit_custom);
    {
        wchar_t buf[32]{};
        int len = 0;
        if (st.edit_copies != nullptr) {
            len = GetWindowTextW(st.edit_copies, buf,
                                 static_cast<int>(std::size(buf)));
        }
        if (len < 0) {
            len = 0;
        }
        const int effective = parse_copies_text(buf);
        st.copies = effective;
        // Reflect the validated/clamped effective value back into the edit
        // (empty/0 -> 1, >999 -> 999, invalid -> 1) so the displayed number
        // always matches what will print. The in_update guard prevents the
        // resulting EN_CHANGE from re-entering recompute_options.
        if (st.edit_copies != nullptr) {
            wchar_t eff[16]{};
            swprintf_s(eff, L"%d", effective);
            if (std::wstring_view(buf, static_cast<std::size_t>(len)) !=
                std::wstring_view(eff)) {
                const bool prev_in_update = st.in_update;
                st.in_update = true;
                SetWindowTextW(st.edit_copies, eff);
                st.in_update = prev_in_update;
            }
        }
    }
    if (metrics_dirty) {
        refresh_metrics(st);
    }
    st.range_valid = resolve_pages_to_print(
        st.selection_mode, 0, st.custom_range_text, 1, st.resolved_pages);
    if (!st.range_valid) {
        st.resolved_pages.clear();
    }

    const image_size_pt natural = current_natural_size_pt(st);
    st.placement = compute_placement(
        natural.width_pt, natural.height_pt, st.metrics, st.scale_mode,
        st.orientation);
    st.preview_will_crop = st.placement.will_crop;

    if (st.preview_canvas != nullptr) {
        InvalidateRect(st.preview_canvas, nullptr, TRUE);
    }
    refresh_thumb(st);
    update_controls_state(st, true);
}

void start_preview_thumbnail(print_dialog_state& st) noexcept {
    st.preview_pending = false;
    st.preview_failed = false;
    st.cached_thumb_keys.clear();
    st.base_thumb = print_bgr24_dib{};
    st.display_thumb = print_bgr24_dib{};
    if (st.request == nullptr) {
        st.preview_failed = true;
        return;
    }
    const print_dialog_request& req = *st.request;
    const bool edited = !req.source.commands.empty();
    std::shared_ptr<const oz::viewer_core::decoded_image_data> preview_input;
    if (!edited) {
        if (!req.preview || req.preview->pixels.empty() ||
            req.preview->width <= 0 || req.preview->height <= 0 ||
            req.preview->stride < req.preview->width * 4) {
            st.preview_failed = true;
            return;
        }
        preview_input = req.preview;
    }
    // Both edited and unedited documents render the preview thumbnail on the
    // dialog-owned worker thread (never on the UI thread).
    st.preview_pending = true;
    st.preview_cancel.store(false, std::memory_order_relaxed);
    st.preview_stop.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(st.preview_mutex);
        st.preview_result = print_bgr24_dib{};
        st.preview_result_ready = false;
        st.preview_result_width_px = 0;
        st.preview_result_height_px = 0;
        st.preview_thread_done = false;
    }
    HWND hwnd = st.hwnd;
    print_source_spec spec = req.source;
    print_dialog_state* sp = &st;
    try {
        st.preview_thread = std::thread(
            [sp, hwnd, edited, preview_input = std::move(preview_input),
             spec = std::move(spec)]() mutable {
                auto cancel_check = [sp]() noexcept {
                    return sp->preview_cancel.load(std::memory_order_relaxed);
                };
                print_bgr24_dib thumb;
                std::int32_t out_w = 0;
                std::int32_t out_h = 0;
                if (edited) {
                    std::string detail;
                    thumb = make_preview_thumbnail_from_source(
                        spec, k_preview_thumb_max_dimension, cancel_check,
                        detail, &out_w, &out_h);
                } else if (!cancel_check()) {
                    const auto& img = *preview_input;
                    // Unedited dims stay the request dims; report 0 so the
                    // dialog only adopts post-edit materialized dims.
                    thumb = make_print_preview_thumbnail(
                        img.pixels.data(), img.width, img.height, img.stride,
                        k_preview_thumb_max_dimension, 0, cancel_check);
                }
                {
                    std::lock_guard<std::mutex> lock(sp->preview_mutex);
                    sp->preview_result = std::move(thumb);
                    sp->preview_result_width_px = out_w;
                    sp->preview_result_height_px = out_h;
                    sp->preview_result_ready = true;
                    sp->preview_thread_done = true;
                }
                notify_dialog(hwnd, kMsgPreviewFinished, &sp->preview_stop);
            });
        ensure_poll_timer(st);
    } catch (...) {
        st.preview_pending = false;
        st.preview_failed = true;
    }
}

// --- owner-draw preview painting (GDI only) --------------------------------

void fill_rect_color(HDC dc, const RECT& rc, COLORREF color) noexcept {
    HBRUSH brush = CreateSolidBrush(color);
    if (brush != nullptr) {
        FillRect(dc, &rc, brush);
        DeleteObject(brush);
    }
}

int scale_preview_ornament(UINT dpi, int base_96_px, int minimum_px) noexcept {
    const int d = (dpi == 0) ? 96 : static_cast<int>(dpi);
    return std::max(minimum_px, MulDiv(base_96_px, d, 96));
}

void stroke_rect(HDC dc, const RECT& rc, COLORREF color, int style,
                 int width = 1) noexcept {
    HPEN pen = CreatePen(style, std::max(1, width), color);
    if (pen == nullptr) {
        return;
    }
    HGDIOBJ old_pen = SelectObject(dc, pen);
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
    Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

void release_preview_back_buffer(print_dialog_state& st) noexcept {
    if (st.preview_back_dc != nullptr) {
        if (st.preview_back_old_bitmap != nullptr) {
            SelectObject(st.preview_back_dc, st.preview_back_old_bitmap);
            st.preview_back_old_bitmap = nullptr;
        }
        DeleteDC(st.preview_back_dc);
        st.preview_back_dc = nullptr;
    }
    if (st.preview_back_bitmap != nullptr) {
        DeleteObject(st.preview_back_bitmap);
        st.preview_back_bitmap = nullptr;
    }
    st.preview_back_width = 0;
    st.preview_back_height = 0;
}

// Lazily creates the memory DC + compatible bitmap sized to the preview
// canvas; recreates the bitmap when the canvas size changes. Returns nullptr
// on GDI failure so the caller falls back to painting the window DC directly.
HDC ensure_preview_back_buffer(print_dialog_state& st, HDC window_dc,
                               int width, int height) noexcept {
    if (window_dc == nullptr || width <= 0 || height <= 0) {
        return nullptr;
    }
    if (st.preview_back_dc == nullptr) {
        HDC mem = CreateCompatibleDC(window_dc);
        if (mem == nullptr) {
            return nullptr;
        }
        st.preview_back_dc = mem;
    }
    if (st.preview_back_bitmap != nullptr &&
        st.preview_back_width == width && st.preview_back_height == height) {
        return st.preview_back_dc;
    }
    if (st.preview_back_old_bitmap != nullptr) {
        SelectObject(st.preview_back_dc, st.preview_back_old_bitmap);
        st.preview_back_old_bitmap = nullptr;
    }
    if (st.preview_back_bitmap != nullptr) {
        DeleteObject(st.preview_back_bitmap);
        st.preview_back_bitmap = nullptr;
    }
    st.preview_back_width = 0;
    st.preview_back_height = 0;
    HBITMAP bmp = CreateCompatibleBitmap(window_dc, width, height);
    if (bmp == nullptr) {
        return nullptr;
    }
    HGDIOBJ old = SelectObject(st.preview_back_dc, bmp);
    if (old == nullptr || old == HGDI_ERROR) {
        DeleteObject(bmp);
        return nullptr;
    }
    st.preview_back_bitmap = bmp;
    st.preview_back_old_bitmap = old;
    st.preview_back_width = width;
    st.preview_back_height = height;
    return st.preview_back_dc;
}

void paint_preview_content(print_dialog_state& st, HDC hdc,
                           const RECT& rc) noexcept {
    if (hdc == nullptr) {
        return;
    }
    const int canvas_w = rc.right - rc.left;
    const int canvas_h = rc.bottom - rc.top;
    if (canvas_w <= 0 || canvas_h <= 0) {
        return;
    }

    UINT ornament_dpi = static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSX));
    if (ornament_dpi == 0) {
        ornament_dpi = (st.dpi != 0) ? st.dpi : 96u;
    }
    const int margin_px = scale_preview_ornament(ornament_dpi, 10, 4);
    const int shadow_px = scale_preview_ornament(ornament_dpi, 3, 1);
    const int border_px = scale_preview_ornament(ornament_dpi, 1, 1);
    const int label_strip_px = scale_preview_ornament(ornament_dpi, 18, 12);

    const bool hc = st.high_contrast;
    const COLORREF preview_bg =
        hc ? GetSysColor(COLOR_WINDOW) : RGB(240, 240, 240);
    const COLORREF preview_label_text =
        hc ? GetSysColor(COLOR_WINDOWTEXT) : RGB(60, 60, 60);
    const COLORREF paper_border_color =
        hc ? GetSysColor(COLOR_WINDOWTEXT) : RGB(180, 180, 180);
    const COLORREF printable_dot_color =
        hc ? GetSysColor(COLOR_GRAYTEXT) : RGB(210, 210, 210);
    const COLORREF shadow_color =
        hc ? GetSysColor(COLOR_BTNSHADOW) : RGB(200, 200, 200);

    fill_rect_color(hdc, rc, preview_bg);

    const double dpi_x =
        (st.metrics.dpi_x > 0) ? static_cast<double>(st.metrics.dpi_x) : 300.0;
    const double dpi_y =
        (st.metrics.dpi_y > 0) ? static_cast<double>(st.metrics.dpi_y) : 300.0;
    const double physical_w_px = (st.metrics.physical_width > 0)
                                     ? static_cast<double>(st.metrics.physical_width)
                                     : 2480.0;
    const double physical_h_px = (st.metrics.physical_height > 0)
                                     ? static_cast<double>(st.metrics.physical_height)
                                     : 3508.0;
    // Paper aspect in physical points (per-axis DPI) so the preview matches
    // the layout math for non-square printer DPI.
    const double paper_w_pt = physical_w_px * 72.0 / dpi_x;
    const double paper_h_pt = physical_h_px * 72.0 / dpi_y;
    const double margin = static_cast<double>(margin_px);
    const double avail_w = static_cast<double>(canvas_w) - margin * 2.0;
    const double avail_h = static_cast<double>(canvas_h) - margin * 2.0 -
                           static_cast<double>(label_strip_px);
    if (avail_w <= 0.0 || avail_h <= 0.0) {
        return;
    }
    const double scale = std::min(avail_w / paper_w_pt, avail_h / paper_h_pt);
    if (!(scale > 0.0)) {
        return;
    }
    const int draw_paper_w =
        std::max(10, static_cast<int>(paper_w_pt * scale));
    const int draw_paper_h =
        std::max(10, static_cast<int>(paper_h_pt * scale));
    const int paper_left =
        rc.left + margin_px +
        static_cast<int>((avail_w - static_cast<double>(draw_paper_w)) / 2.0);
    const int paper_top =
        rc.top + margin_px +
        static_cast<int>((avail_h - static_cast<double>(draw_paper_h)) / 2.0);

    // Separate device-pixel -> preview-pixel factors per axis (dpiX/dpiY).
    const double sx = static_cast<double>(draw_paper_w) / physical_w_px;
    const double sy = static_cast<double>(draw_paper_h) / physical_h_px;

    RECT shadow{paper_left + shadow_px, paper_top + shadow_px,
                paper_left + draw_paper_w + shadow_px,
                paper_top + draw_paper_h + shadow_px};
    fill_rect_color(hdc, shadow, shadow_color);

    RECT paper{paper_left, paper_top, paper_left + draw_paper_w,
               paper_top + draw_paper_h};
    fill_rect_color(hdc, paper, RGB(255, 255, 255));
    stroke_rect(hdc, paper, paper_border_color, PS_SOLID, border_px);

    const int hw_left = static_cast<int>(st.metrics.hardware_margin_left * sx);
    const int hw_top = static_cast<int>(st.metrics.hardware_margin_top * sy);
    const int hw_print_w = static_cast<int>(st.metrics.printable_width * sx);
    const int hw_print_h = static_cast<int>(st.metrics.printable_height * sy);
    RECT printable{paper_left + hw_left, paper_top + hw_top,
                   paper_left + hw_left + hw_print_w,
                   paper_top + hw_top + hw_print_h};
    stroke_rect(hdc, printable, printable_dot_color, PS_DOT);

    const bool have_page = st.range_valid && !st.resolved_pages.empty();
    if (!have_page) {
        // Invalid Custom range / no valid pages: neutral paper + printable
        // area ornament only (no N-up cells, placement placeholder frame or
        // "(Cropped)" label).
        return;
    }

    const print_page_placement& box = st.placement;
    if (box.dest_width > 0 && box.dest_height > 0) {
        const int page_x =
            paper_left + hw_left + static_cast<int>(box.dest_x * sx);
        const int page_y =
            paper_top + hw_top + static_cast<int>(box.dest_y * sy);
        const int page_w = std::max(1, static_cast<int>(box.dest_width * sx));
        const int page_h = std::max(1, static_cast<int>(box.dest_height * sy));
        RECT page_rect{page_x, page_y, page_x + page_w, page_y + page_h};
        const COLORREF border_color =
            box.will_crop ? RGB(220, 80, 80) : RGB(70, 130, 210);
        const bool have_thumb = st.display_thumb.is_valid() &&
                                !st.preview_pending && !st.preview_failed;

        // Content is clipped exactly like the print worker paints: the worker
        // draws placement coordinates relative to the printable-area origin
        // (hardware margins excluded), so 1-up clips to the printable
        // rectangle, never the full paper.
        RECT content_clip = printable;
        content_clip.left =
            std::max({content_clip.left, printable.left, paper.left});
        content_clip.top =
            std::max({content_clip.top, printable.top, paper.top});
        content_clip.right =
            std::min({content_clip.right, printable.right, paper.right});
        content_clip.bottom =
            std::min({content_clip.bottom, printable.bottom, paper.bottom});

        RECT visible_rect{
            std::max(page_rect.left, content_clip.left),
            std::max(page_rect.top, content_clip.top),
            std::min(page_rect.right, content_clip.right),
            std::min(page_rect.bottom, content_clip.bottom)};
        const bool have_visible =
            content_clip.right > content_clip.left &&
            content_clip.bottom > content_clip.top &&
            visible_rect.right > visible_rect.left &&
            visible_rect.bottom > visible_rect.top;

        const int saved = SaveDC(hdc);
        bool clip_ok = (saved != 0) && have_visible;
        if (clip_ok) {
            if (IntersectClipRect(hdc, content_clip.left, content_clip.top,
                                  content_clip.right, content_clip.bottom) <= 0) {
                clip_ok = false;
            }
        }
        if (clip_ok) {
            if (have_thumb) {
                BITMAPINFO bmi{};
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = st.display_thumb.width;
                bmi.bmiHeader.biHeight = -st.display_thumb.height;
                bmi.bmiHeader.biPlanes = 1;
                bmi.bmiHeader.biBitCount = 24;
                bmi.bmiHeader.biCompression = BI_RGB;
                SetStretchBltMode(hdc, HALFTONE);
                StretchDIBits(hdc, page_rect.left, page_rect.top,
                              page_rect.right - page_rect.left,
                              page_rect.bottom - page_rect.top, 0, 0,
                              st.display_thumb.width, st.display_thumb.height,
                              st.display_thumb.pixels.data(), &bmi,
                              DIB_RGB_COLORS, SRCCOPY);
            } else {
                fill_rect_color(hdc, page_rect,
                                box.will_crop ? RGB(255, 220, 220)
                                              : RGB(225, 235, 250));
            }
        }
        if (saved != 0) {
            RestoreDC(hdc, saved);
        }

        // Border after restoring the clip: a cropped Actual Size page draws
        // its red warning frame on the visible intersection so it stays on
        // screen even when the page rect overflows the printable area.
        if (have_visible) {
            const RECT border_rect = box.will_crop ? visible_rect : page_rect;
            stroke_rect(hdc, border_rect, border_color, PS_SOLID, border_px);
        }
    }

    // "Page 1" / " (Cropped)" lives in a reserved strip below the paper sheet
    // (inside the preview canvas, painted with the preview background and a
    // readable text color) so crop/small boxes never clip or hide it and it
    // never overlays the thumbnail.
    std::wstring label = viewer_string(IDS_PRINT_PREVIEW_PAGE);
    if (box.will_crop) {
        label += viewer_string(IDS_PRINT_PREVIEW_CROPPED);
    }
    if (!label.empty()) {
        RECT label_rect{rc.left, rc.bottom - label_strip_px, rc.right,
                        rc.bottom};
        HGDIOBJ old_font = nullptr;
        if (st.font != nullptr) {
            old_font = SelectObject(hdc, st.font);
        }
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, preview_label_text);
        DrawTextW(hdc, label.c_str(), -1, &label_rect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        if (old_font != nullptr) {
            SelectObject(hdc, old_font);
        }
    }
}

void draw_preview(print_dialog_state& st, HDC hdc, const RECT& rc) noexcept {
    if (hdc == nullptr) {
        return;
    }
    const int canvas_w = rc.right - rc.left;
    const int canvas_h = rc.bottom - rc.top;
    if (canvas_w <= 0 || canvas_h <= 0) {
        return;
    }
    // Double-buffered owner-draw: paint everything into the cached memory DC,
    // then blit once to the window DC so resizing/option changes never flicker.
    HDC back_dc = ensure_preview_back_buffer(st, hdc, canvas_w, canvas_h);
    if (back_dc == nullptr) {
        paint_preview_content(st, hdc, rc);
        return;
    }
    const RECT local_rc{0, 0, canvas_w, canvas_h};
    paint_preview_content(st, back_dc, local_rc);
    BitBlt(hdc, rc.left, rc.top, canvas_w, canvas_h, back_dc, 0, 0, SRCCOPY);
}

// --- dialog lifecycle actions ----------------------------------------------

void on_properties_clicked(print_dialog_state& st) noexcept {
    if (st.running) {
        return;
    }
    const std::wstring printer = current_printer_name(st);
    if (printer.empty()) {
        return;
    }
    // Open the driver prompt with the options currently shown in the dialog:
    // start from the validated current DEVMODE and apply the dialog options
    // through the same pure mappings used for metrics and printing.
    print_devmode input = st.current_devmode;
    if (is_valid_devmode(input)) {
        print_devmode_request dreq{};
        dreq.paper_size = st.selected_paper_size;
        dreq.color =
            resolve_effective_color_mode(st.color_mode, st.caps.color_supported);
        dreq.duplex = resolve_effective_duplex_mode(
            print_duplex_mode::simplex, st.caps.duplex_supported);
        apply_quality_selection_to_request(st, dreq);
        dreq.orientation = st.orientation;
        if (apply_options_to_devmode(printer, input, dreq, st.caps,
                                     st.resolutions, st.papers) &&
            is_valid_devmode(input)) {
            auto* dmw = reinterpret_cast<DEVMODEW*>(input.bytes.data());
            apply_resolved_orientation(st, dmw);
        } else {
            input = st.current_devmode;
        }
    }
    std::vector<std::uint8_t> updated;
    const print_properties_result result = prompt_printer_properties(
        st.hwnd, printer, input, updated);
    if (result != print_properties_result::applied) {
        // Cancelled or driver error keeps the prior DEVMODE untouched.
        return;
    }
    if (!is_valid_devmode_buffer(updated.data(), updated.size())) {
        return;
    }
    st.current_devmode.valid = true;
    st.current_devmode.bytes = std::move(updated);

    st.in_update = true;
    // Driver-returned values win: re-query capabilities/resolutions (quality
    // mapping depends on them), derive the representable options from the
    // adopted DEVMODE, and reflect them back in the combo controls.
    st.caps = query_printer_capabilities(printer, &st.resolutions);
    rebuild_quality_choices(st);
    devmode_option_fields fields{};
    if (is_valid_devmode(st.current_devmode)) {
        fields = read_devmode_option_fields(
            reinterpret_cast<const DEVMODEW*>(st.current_devmode.bytes.data()));
    }
    const derived_print_options derived = derive_options_from_devmode_fields(
        fields, st.resolutions, st.caps.color_supported,
        st.caps.duplex_supported, st.caps.devmode_quality_supported);
    std::vector<short> paper_codes;
    paper_codes.reserve(st.papers.size());
    for (const auto& p : st.papers) {
        paper_codes.push_back(p.paper_size);
    }
    st.selected_paper_size =
        resolve_effective_paper_size(derived.paper_size, paper_codes);
    st.orientation = derived.orientation;
    st.color_mode = derived.color;
    if (derived.has_quality_resolution) {
        st.quality_resolution = derived.quality_resolution;
    } else {
        select_quality_from_devmode(st);
    }

    sync_paper_combo_selection(st);
    sync_orientation_combo_selection(st);
    populate_output_controls(st);
    refresh_metrics(st);
    st.in_update = false;
    recompute_options(st, false);
}

void on_pages_radio_changed(print_dialog_state& st, int id) noexcept {
    if (id == kIdRadioAll) {
        st.selection_mode = page_selection_mode::all;
    } else if (id == kIdRadioCurrent) {
        st.selection_mode = page_selection_mode::current;
    } else {
        st.selection_mode = page_selection_mode::custom;
    }
    recompute_options(st, false);
}

void on_printer_combo_changed(print_dialog_state& st) noexcept {
    st.in_update = true;
    on_printer_changed(st);
    st.in_update = false;
    recompute_options(st, false);
}

void on_paper_combo_changed(print_dialog_state& st) noexcept {
    if (st.combo_paper == nullptr) {
        return;
    }
    const LRESULT sel = SendMessageW(st.combo_paper, CB_GETCURSEL, 0, 0);
    short paper = 0;
    if (sel > 0 && static_cast<std::size_t>(sel - 1) < st.papers.size()) {
        paper = st.papers[static_cast<std::size_t>(sel - 1)].paper_size;
    }
    std::vector<short> codes;
    codes.reserve(st.papers.size());
    for (const auto& p : st.papers) {
        codes.push_back(p.paper_size);
    }
    st.selected_paper_size = resolve_effective_paper_size(paper, codes);
    refresh_metrics(st);
    recompute_options(st, false);
}

void on_orientation_combo_changed(print_dialog_state& st) noexcept {
    if (st.combo_orientation == nullptr) {
        return;
    }
    const LRESULT sel =
        SendMessageW(st.combo_orientation, CB_GETCURSEL, 0, 0);
    if (sel == 1) {
        st.orientation = print_orientation::portrait;
    } else if (sel == 2) {
        st.orientation = print_orientation::landscape;
    } else {
        st.orientation = print_orientation::automatic;
    }
    refresh_metrics(st);
    recompute_options(st, false);
}

void on_color_combo_changed(print_dialog_state& st) noexcept {
    if (st.combo_color == nullptr) {
        return;
    }
    const LRESULT sel = SendMessageW(st.combo_color, CB_GETCURSEL, 0, 0);
    print_color_mode requested = print_color_mode::printer_default;
    if (st.caps.color_supported) {
        if (sel == 1) {
            requested = print_color_mode::color;
        } else if (sel == 2) {
            requested = print_color_mode::monochrome;
        }
    }
    st.color_mode =
        resolve_effective_color_mode(requested, st.caps.color_supported);
    refresh_metrics(st);
    recompute_options(st, false);
}

void on_quality_combo_changed(print_dialog_state& st) noexcept {
    if (st.combo_quality == nullptr) {
        return;
    }
    const LRESULT sel = SendMessageW(st.combo_quality, CB_GETCURSEL, 0, 0);
    if (sel >= 0 &&
        static_cast<std::size_t>(sel) < st.quality_choices.size()) {
        st.quality_resolution = st.quality_choices[static_cast<std::size_t>(sel)];
    }
    refresh_metrics(st);
    recompute_options(st, false);
}

void show_print_error(print_dialog_state& st, std::wstring_view text) noexcept {
    std::wstring message(text);
    if (message.empty()) {
        message = viewer_string(IDS_PRINT_ERR_SPOOL);
    }
    set_status_text(st, message, true);
    const std::wstring title = viewer_string(IDS_PRINT_TITLE);
    MessageBoxW(st.hwnd, message.c_str(), title.c_str(),
                MB_OK | MB_ICONERROR);
}

void on_start_print(print_dialog_state& st) noexcept {
    // Only edited sources need to wait for the preview worker (to know the
    // post-edit materialized dimensions); unedited geometry comes straight
    // from the request dims.
    if (st.running || (request_has_active_edits(st) && st.preview_pending)) {
        return;
    }
    recompute_options(st, false);
    if (!st.range_valid || st.resolved_pages.empty()) {
        return;
    }
    const std::wstring printer = current_printer_name(st);
    if (printer.empty()) {
        return;
    }

    // Actual Size crop confirmation (fail closed when strings are missing).
    if (st.preview_will_crop && st.scale_mode == print_scale_mode::actual_size) {
        const std::wstring title = viewer_string(IDS_PRINT_CROP_CONFIRM_TITLE);
        const std::wstring text = viewer_string(IDS_PRINT_CROP_CONFIRM_TEXT);
        if (title.empty() || text.empty()) {
            return;
        }
        if (MessageBoxW(st.hwnd, text.c_str(), title.c_str(),
                        MB_YESNO | MB_ICONWARNING) != IDYES) {
            return;
        }
    }

    // Prepare the DEVMODE with the pure mappings + driver copies forced to 1.
    if (!is_valid_devmode(st.current_devmode)) {
        show_print_error(st, viewer_string(IDS_PRINT_ERR_INVALID_DEVMODE));
        update_controls_state(st, false);
        return;
    }
    print_devmode dm = st.current_devmode;
    print_devmode_request dreq{};
    dreq.paper_size = st.selected_paper_size;
    dreq.color = resolve_effective_color_mode(st.color_mode,
                                               st.caps.color_supported);
    dreq.duplex = resolve_effective_duplex_mode(
        print_duplex_mode::simplex, st.caps.duplex_supported);
    apply_quality_selection_to_request(st, dreq);
    dreq.orientation = st.orientation;
    if (!apply_options_to_devmode(printer, dm, dreq, st.caps, st.resolutions,
                                  st.papers) ||
        !is_valid_devmode(dm)) {
        show_print_error(st, viewer_string(IDS_PRINT_ERR_INVALID_DEVMODE));
        update_controls_state(st, false);
        return;
    }
    {
        auto* dmw = reinterpret_cast<DEVMODEW*>(dm.bytes.data());
        force_single_driver_copy(dmw);
        apply_resolved_orientation(st, dmw);
    }

    print_job_request jreq;
    jreq.source = st.request != nullptr ? st.request->source : print_source_spec{};
    jreq.printer_name = printer;
    jreq.devmode = std::move(dm.bytes);
    jreq.options.scale_mode = st.scale_mode;
    jreq.options.orientation = st.orientation;
    jreq.options.copies = validate_copies(st.copies);
    jreq.options.pages_per_sheet = k_default_pages_per_sheet;
    jreq.options.color = dreq.color;
    jreq.options.duplex = dreq.duplex;
    jreq.options.quality = dreq.quality;
    jreq.options.quality_dpi_x = dreq.quality_dpi_x;
    jreq.options.quality_dpi_y = dreq.quality_dpi_y;
    jreq.options.collation = k_default_print_collation;
    jreq.image_width_px = st.image_width_px;
    jreq.image_height_px = st.image_height_px;
    jreq.dpi_x = st.dpi_x;
    jreq.dpi_y = st.dpi_y;

    const auto base_sheets = group_pages_into_sheets(
        st.resolved_pages, k_default_pages_per_sheet);
    int total_sheets = static_cast<int>(base_sheets.size()) *
                       validate_copies(st.copies);
    if (total_sheets < 1) {
        total_sheets = 1;
    }
    st.total_sheets = total_sheets;
    if (st.progress_bar != nullptr) {
        SendMessageW(st.progress_bar, PBM_SETRANGE32, 0,
                     static_cast<LPARAM>(total_sheets));
        SendMessageW(st.progress_bar, PBM_SETPOS, 0, 0);
    }

    st.running = true;
    st.cancel_flag.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(st.print_mutex);
        st.pending_progress = {};
        st.progress_ready = false;
        st.job_result = {};
        st.job_finished = false;
    }
    set_status_text(st, viewer_string(IDS_PRINT_STATUS_SPOOLING), false);
    update_controls_state(st, false);

    print_dialog_state* sp = &st;
    HWND hwnd = st.hwnd;
    try {
        st.print_thread = std::thread(
            [sp, hwnd, req = std::move(jreq)]() mutable {
                auto cancel_check = [sp]() noexcept {
                    return sp->cancel_flag.load(std::memory_order_relaxed);
                };
                auto progress_cb = [sp, hwnd](const print_job_progress& p) noexcept {
                    {
                        std::lock_guard<std::mutex> lock(sp->print_mutex);
                        sp->pending_progress = p;
                        sp->progress_ready = true;
                    }
                    notify_dialog(hwnd, kMsgPrintProgress, &sp->teardown);
                };
                print_job_result res =
                    run_print_job(req, cancel_check, progress_cb);
                {
                    std::lock_guard<std::mutex> lock(sp->print_mutex);
                    sp->job_result = std::move(res);
                    sp->job_finished = true;
                }
                notify_dialog(hwnd, kMsgPrintFinished, &sp->teardown);
            });
        ensure_poll_timer(st);
    } catch (...) {
        st.running = false;
        show_print_error(st, viewer_string(IDS_PRINT_ERR_SPOOL));
        update_controls_state(st, false);
        stop_poll_timer_if_idle(st);
    }
}

void poll_worker_state(print_dialog_state& st) noexcept;

void on_cancel_clicked(print_dialog_state& st) noexcept {
    if (st.poll_timer_failed) {
        poll_worker_state(st);
        if (st.dialog_ended) {
            return;
        }
    }
    if (st.running) {
        st.cancel_flag.store(true, std::memory_order_relaxed);
        set_status_text(st, viewer_string(IDS_PRINT_STATUS_CANCELING), false);
        return;
    }
    if (st.preview_pending) {
        st.preview_cancel.store(true, std::memory_order_relaxed);
    }
    st.outcome = print_dialog_outcome::cancelled;
    end_print_dialog(st, IDCANCEL);
}

void handle_print_progress(print_dialog_state& st) noexcept {
    if (!st.running) {
        return;
    }
    print_job_progress p{};
    {
        std::lock_guard<std::mutex> lock(st.print_mutex);
        if (!st.progress_ready) {
            return;
        }
        p = st.pending_progress;
        st.progress_ready = false;
    }
    if (st.cancel_flag.load(std::memory_order_relaxed)) {
        // Keep the "Canceling print job..." status; ignore late progress.
        return;
    }
    if (st.progress_bar != nullptr) {
        const WPARAM pos = (p.current_sheet > 0)
                               ? static_cast<WPARAM>(p.current_sheet)
                               : 0;
        SendMessageW(st.progress_bar, PBM_SETPOS, pos, 0);
    }
    std::wstring text;
    if (p.current_sheet <= 0) {
        text = viewer_string(IDS_PRINT_STATUS_SPOOLING);
    } else if (p.total_sheets > 0) {
        text = format_print_progress(p.current_sheet, p.total_sheets);
    } else {
        text = viewer_string(IDS_PRINT_STATUS_PRINTING_FALLBACK);
    }
    set_status_text(st, text, false);
}

void handle_print_finished(print_dialog_state& st) noexcept {
    if (!st.running) {
        return;
    }
    if (st.print_thread.joinable()) {
        st.print_thread.join();
    }
    st.running = false;
    stop_poll_timer_if_idle(st);
    print_job_result res;
    {
        std::lock_guard<std::mutex> lock(st.print_mutex);
        res = st.job_result;
    }

    const std::wstring title = viewer_string(IDS_PRINT_TITLE);
    if (res.ok && res.error == print_error::none) {
        if (st.progress_bar != nullptr) {
            SendMessageW(st.progress_bar, PBM_SETPOS,
                         static_cast<WPARAM>(st.total_sheets), 0);
        }
        const std::wstring text = viewer_string(IDS_PRINT_STATUS_SUCCESS);
        set_status_text(st, text, false);
        if (!text.empty()) {
            MessageBoxW(st.hwnd, text.c_str(), title.c_str(),
                        MB_OK | MB_ICONINFORMATION);
        }
        st.outcome = print_dialog_outcome::success_print;
        end_print_dialog(st, IDOK);
        return;
    }
    if (res.canceled || res.error == print_error::cancelled) {
        const std::wstring text = viewer_string(IDS_PRINT_STATUS_CANCELED);
        update_controls_state(st, false);
        set_status_text(st, text, false);
        if (!text.empty()) {
            MessageBoxW(st.hwnd, text.c_str(), title.c_str(),
                        MB_OK | MB_ICONINFORMATION);
        }
        return;
    }
    const std::wstring detail = widen_detail(res.detail);
    std::wstring message = print_error_message(res.error, detail);
    if (message.empty()) {
        message = viewer_string(IDS_PRINT_ERR_SPOOL);
    }
    set_status_text(st, message, true);
    if (!message.empty()) {
        MessageBoxW(st.hwnd, message.c_str(), title.c_str(),
                    MB_OK | MB_ICONERROR);
    }
    update_controls_state(st, false);
    set_status_text(st, message, true);
}

void handle_preview_finished(print_dialog_state& st) noexcept {
    if (!st.preview_pending) {
        return;
    }
    // Stop any pending notify retry before joining (the worker already set
    // preview_thread_done/result before posting).
    st.preview_stop.store(true, std::memory_order_relaxed);
    if (st.preview_thread.joinable()) {
        st.preview_thread.join();
    }
    st.preview_pending = false;
    print_bgr24_dib thumb;
    std::int32_t out_w = 0;
    std::int32_t out_h = 0;
    bool ready = false;
    {
        std::lock_guard<std::mutex> lock(st.preview_mutex);
        if (st.preview_result_ready) {
            thumb = std::move(st.preview_result);
            st.preview_result = print_bgr24_dib{};
            st.preview_result_ready = false;
            out_w = st.preview_result_width_px;
            out_h = st.preview_result_height_px;
            ready = true;
        }
        st.preview_result_width_px = 0;
        st.preview_result_height_px = 0;
        st.preview_thread_done = false;
    }
    if (ready && thumb.is_valid()) {
        st.base_thumb = std::move(thumb);
        st.preview_failed = false;
    } else {
        st.base_thumb = print_bgr24_dib{};
        st.preview_failed = true;
    }
    st.display_thumb = print_bgr24_dib{};
    st.cached_thumb_keys.clear();

    // Adopt post-edit materialized dimensions (edited sources only) so the
    // natural size/layout/preview match the worker's print geometry.
    bool dims_changed = false;
    if (out_w > 0 && out_h > 0) {
        if (out_w != st.image_width_px || out_h != st.image_height_px) {
            st.image_width_px = out_w;
            st.image_height_px = out_h;
            dims_changed = true;
        }
    }
    stop_poll_timer_if_idle(st);
    if (!st.in_update) {
        recompute_options(st, dims_changed);
    }
}

// Poll timer safety net: drains shared worker state flags if a posted
// completion/progress message was lost. Handlers are idempotent.
void poll_worker_state(print_dialog_state& st) noexcept {
    if (st.running) {
        bool have_progress = false;
        bool finished = false;
        {
            std::lock_guard<std::mutex> lock(st.print_mutex);
            have_progress = st.progress_ready;
            finished = st.job_finished;
        }
        if (have_progress) {
            handle_print_progress(st);
        }
        if (finished && st.running) {
            handle_print_finished(st);
        }
    }
    if (st.preview_pending) {
        bool done = false;
        {
            std::lock_guard<std::mutex> lock(st.preview_mutex);
            done = st.preview_thread_done || st.preview_result_ready;
        }
        if (done) {
            handle_preview_finished(st);
        }
    }
    stop_poll_timer_if_idle(st);
}

// --- control creation / dialog procedure -----------------------------------

bool high_contrast_enabled() noexcept {
    HIGHCONTRASTW hc{sizeof(HIGHCONTRASTW)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)) {
        return (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    }
    return false;
}

COLORREF mix_rgb(COLORREF a, COLORREF b, int b_percent) noexcept {
    const int p = std::clamp(b_percent, 0, 100);
    const auto mix_channel = [p](int ca, int cb) noexcept {
        return (ca * (100 - p) + cb * p) / 100;
    };
    return RGB(mix_channel(GetRValue(a), GetRValue(b)),
               mix_channel(GetGValue(a), GetGValue(b)),
               mix_channel(GetBValue(a), GetBValue(b)));
}

// Edit/combo field background derived from the active theme palette: in High
// Contrast the system COLOR_WINDOW is mandatory; dark themes lift the chrome
// slightly toward the text color; light themes use the system window color.
COLORREF derive_edit_background(const theme_palette& pal,
                                theme_mode mode) noexcept {
    switch (mode) {
        case theme_mode::high_contrast:
            return GetSysColor(COLOR_WINDOW);
        case theme_mode::dark:
            return mix_rgb(pal.bg_chrome, pal.text_normal, 8);
        case theme_mode::light:
        default:
            return mix_rgb(pal.bg_chrome, GetSysColor(COLOR_WINDOW), 100);
    }
}

COLORREF error_text_color(const print_dialog_state& st) noexcept {
    if (st.high_contrast) {
        return GetSysColor(COLOR_WINDOWTEXT);
    }
    return (st.theme == theme_mode::dark) ? RGB(255, 130, 130)
                                          : RGB(176, 0, 0);
}

UINT current_dialog_dpi(HWND hwnd) noexcept {
    UINT dpi = 0;
    if (hwnd != nullptr) {
        dpi = GetDpiForWindow(hwnd);
    }
    if (dpi == 0) {
        dpi = GetDpiForSystem();
    }
    return (dpi != 0) ? dpi : 96u;
}

// DPI-aware system message font: prefer SystemParametersInfoForDpi (resolved
// dynamically so older systems fall back cleanly), then SystemParametersInfoW.
HFONT create_message_font(UINT dpi) noexcept {
    using SpiForDpiFn = BOOL(WINAPI*)(UINT, UINT, PVOID, UINT, UINT);
    static const SpiForDpiFn spi_for_dpi = []() noexcept -> SpiForDpiFn {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32 == nullptr) {
            return nullptr;
        }
        return reinterpret_cast<SpiForDpiFn>(
            GetProcAddress(user32, "SystemParametersInfoForDpi"));
    }();
    NONCLIENTMETRICSW ncm{sizeof(ncm)};
    BOOL ok = FALSE;
    if (spi_for_dpi != nullptr && dpi != 0) {
        ok = spi_for_dpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
    }
    if (!ok) {
        ok = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm,
                                   0);
    }
    if (!ok) {
        return nullptr;
    }
    return CreateFontIndirectW(&ncm.lfMessageFont);
}

void release_theme_brushes(print_dialog_state& st) noexcept {
    if (st.brush_bg != nullptr && st.brush_bg_owned) {
        DeleteObject(st.brush_bg);
    }
    st.brush_bg = nullptr;
    st.brush_bg_owned = false;
    if (st.brush_edit_bg != nullptr && st.brush_edit_bg_owned) {
        DeleteObject(st.brush_edit_bg);
    }
    st.brush_edit_bg = nullptr;
    st.brush_edit_bg_owned = false;
}

// Resolve theme + High Contrast colors/brushes. High Contrast uses system
// colors and shared system brushes (never deleted); normal themes use the
// ui_theme palette and owned solid brushes.
void apply_theme_colors(print_dialog_state& st) noexcept {
    release_theme_brushes(st);
    st.high_contrast = high_contrast_enabled();
    st.theme = st.high_contrast ? theme_mode::high_contrast
                                : query_system_theme_mode();
    st.palette = get_theme_palette(st.theme);
    if (st.high_contrast) {
        st.color_bg = GetSysColor(COLOR_BTNFACE);
        st.color_text = GetSysColor(COLOR_BTNTEXT);
        st.color_text_disabled = GetSysColor(COLOR_GRAYTEXT);
        st.color_edit_bg = GetSysColor(COLOR_WINDOW);
        st.color_edit_text = GetSysColor(COLOR_WINDOWTEXT);
        st.brush_bg = GetSysColorBrush(COLOR_BTNFACE);
        st.brush_edit_bg = GetSysColorBrush(COLOR_WINDOW);
        st.brush_bg_owned = false;
        st.brush_edit_bg_owned = false;
        return;
    }
    st.color_bg = st.palette.bg_chrome;
    st.color_text = st.palette.text_normal;
    st.color_text_disabled = st.palette.text_disabled;
    st.color_edit_bg = derive_edit_background(st.palette, st.theme);
    st.color_edit_text = st.palette.text_normal;
    st.brush_bg = CreateSolidBrush(st.color_bg);
    st.brush_bg_owned = (st.brush_bg != nullptr);
    st.brush_edit_bg = CreateSolidBrush(st.color_edit_bg);
    st.brush_edit_bg_owned = (st.brush_edit_bg != nullptr);
}

BOOL CALLBACK set_child_font_cb(HWND child, LPARAM lparam) {
    SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(lparam), TRUE);
    return TRUE;
}

void apply_font_to_dialog_and_children(print_dialog_state& st, HWND hwnd) noexcept {
    if (st.font == nullptr || hwnd == nullptr) {
        return;
    }
    SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(st.font), FALSE);
    EnumChildWindows(hwnd, set_child_font_cb,
                     reinterpret_cast<LPARAM>(st.font));
}

void recreate_dialog_font(print_dialog_state& st, UINT new_dpi) noexcept {
    if (new_dpi != 0) {
        st.dpi = new_dpi;
    }
    HFONT next_font = create_message_font(st.dpi);
    if (next_font == nullptr) {
        return;
    }
    HFONT old_font = st.font;
    const bool old_owned = st.font_owned;
    st.font = next_font;
    st.font_owned = true;
    apply_font_to_dialog_and_children(st, st.hwnd);
    if (old_owned && old_font != nullptr && old_font != next_font) {
        DeleteObject(old_font);
    }
}

void relayout_dialog_controls(print_dialog_state& st) noexcept {
    if (st.hwnd == nullptr) {
        return;
    }
    for (int i = 0; i < st.control_layout_count; ++i) {
        const dialog_control_layout& item = st.control_layout[i];
        if (item.hwnd == nullptr || !IsWindow(item.hwnd)) {
            continue;
        }
        RECT rc = item.dlu;
        if (!MapDialogRect(st.hwnd, &rc)) {
            continue;
        }
        SetWindowPos(item.hwnd, nullptr, rc.left, rc.top, rc.right - rc.left,
                     rc.bottom - rc.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (st.preview_canvas != nullptr) {
        InvalidateRect(st.preview_canvas, nullptr, TRUE);
    }
}

HWND create_dlg_control(print_dialog_state& st, HWND parent,
                        const wchar_t* cls, const std::wstring& text,
                        DWORD style, int x, int y, int w, int h,
                        int id) noexcept {
    const RECT dlu{x, y, x + w, y + h};
    RECT rc = dlu;
    if (!MapDialogRect(parent, &rc)) {
        return nullptr;
    }
    HWND control = CreateWindowExW(
        0, cls, text.c_str(), style | WS_CHILD | WS_VISIBLE, rc.left, rc.top,
        rc.right - rc.left, rc.bottom - rc.top, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    if (control != nullptr &&
        st.control_layout_count < print_dialog_state::kMaxLayoutItems) {
        dialog_control_layout& item =
            st.control_layout[st.control_layout_count++];
        item.hwnd = control;
        item.dlu = dlu;
    }
    return control;
}

bool init_print_dialog(print_dialog_state& st, HWND hwnd) noexcept {
    st.hwnd = hwnd;
    st.in_update = true;

    if (st.request != nullptr) {
        const print_dialog_request& req = *st.request;
        st.image_width_px = req.image_width_px;
        st.image_height_px = req.image_height_px;
        if ((st.image_width_px <= 0 || st.image_height_px <= 0) &&
            req.preview) {
            st.image_width_px = (req.preview->src_width > 0)
                                    ? req.preview->src_width
                                    : req.preview->width;
            st.image_height_px = (req.preview->src_height > 0)
                                     ? req.preview->src_height
                                     : req.preview->height;
        }
        if ((st.image_width_px <= 0 || st.image_height_px <= 0) &&
            req.source.existing_source &&
            req.source.existing_source->dimensions.is_valid()) {
            st.image_width_px = req.source.existing_source->dimensions.width;
            st.image_height_px = req.source.existing_source->dimensions.height;
        }
        st.dpi_x = normalize_image_dpi(req.dpi_x);
        st.dpi_y = normalize_image_dpi(req.dpi_y);
    }

    // DS_SETFONT is intentionally omitted from the runtime DLGTEMPLATE; the
    // DPI-aware message font is applied manually (dialog + children) before
    // controls are created so MapDialogRect uses the right base units.
    apply_theme_colors(st);
    apply_dwm_caption_theme(hwnd, st.theme);

    st.dpi = current_dialog_dpi(hwnd);
    st.font = create_message_font(st.dpi);
    st.font_owned = (st.font != nullptr);
    if (st.font == nullptr) {
        st.font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        st.font_owned = false;
    }
    if (st.font != nullptr) {
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(st.font),
                     FALSE);
    }

    INITCOMMONCONTROLSEX icex{sizeof(INITCOMMONCONTROLSEX), ICC_BAR_CLASSES};
    InitCommonControlsEx(&icex);

    const std::wstring s_title = viewer_string(IDS_PRINT_DIALOG_TITLE);
    SetWindowTextW(hwnd, s_title.c_str());

    // Group boxes (dialog 440x272 DLU, 7 DLU outer margin; left column
    // 7..273, right column 281..433, bottom bar y=236..265).
    create_dlg_control(st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_GRP_PRINTER),
                       BS_GROUPBOX, 7, 7, 266, 44, 0);
    create_dlg_control(st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_GRP_PAGES),
                       BS_GROUPBOX, 7, 56, 266, 44, kIdPagesGroup);
    create_dlg_control(st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_GRP_PAPER),
                       BS_GROUPBOX, 7, 105, 266, 44, 0);
    create_dlg_control(st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_GRP_SCALE),
                       BS_GROUPBOX, 7, 154, 132, 44, 0);
    create_dlg_control(st, hwnd, L"BUTTON",
                       viewer_string(IDS_PRINT_GRP_ORIENTATION), BS_GROUPBOX,
                       145, 154, 128, 44, 0);
    create_dlg_control(st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_GRP_OUTPUT),
                       BS_GROUPBOX, 281, 7, 152, 52, kIdOutputGroup);
    create_dlg_control(st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_GRP_PREVIEW),
                       BS_GROUPBOX, 281, 65, 152, 164, kIdPreviewGroup);

    // Printer
    create_dlg_control(st, hwnd, L"STATIC", viewer_string(IDS_PRINT_LBL_PRINTER),
                       SS_LEFT, 13, 21, 38, 9, 0);
    st.combo_printer = create_dlg_control(
        st, hwnd, L"COMBOBOX", std::wstring(),
        CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 54, 18, 144, 80,
        kIdPrinterCombo);
    st.btn_props = create_dlg_control(
        st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_BTN_PROPERTIES),
        BS_PUSHBUTTON | WS_TABSTOP, 203, 18, 64, 14, kIdPrinterProps);

    // Pages
    st.rb_all = create_dlg_control(
        st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_PAGES_ALL),
        BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 14, 70, 40, 10,
        kIdRadioAll);
    st.rb_current = create_dlg_control(
        st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_PAGES_CURRENT),
        BS_AUTORADIOBUTTON, 58, 70, 62, 10, kIdRadioCurrent);
    st.rb_custom = create_dlg_control(
        st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_PAGES_CUSTOM),
        BS_AUTORADIOBUTTON, 124, 70, 44, 10, kIdRadioCustom);
    // WS_GROUP closes the pages radio group (arrow keys stay inside the
    // radios) and starts a new group for the custom range edit.
    st.edit_custom = create_dlg_control(
        st, hwnd, L"EDIT", std::wstring(),
        WS_TABSTOP | WS_GROUP | ES_LEFT | ES_AUTOHSCROLL, 172, 68, 95, 13,
        kIdEditCustom);

    // Paper
    // WS_GROUP ends the custom-edit group and starts the paper group.
    st.combo_paper = create_dlg_control(
        st, hwnd, L"COMBOBOX", std::wstring(),
        CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP | WS_GROUP, 14, 118, 253,
        80, kIdPaperCombo);

    // Scale
    st.rb_fit = create_dlg_control(
        st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_SCALE_FIT),
        BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 14, 168, 32, 10,
        kIdRadioFit);
    st.rb_actual = create_dlg_control(
        st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_SCALE_ACTUAL),
        BS_AUTORADIOBUTTON, 50, 168, 82, 10, kIdRadioActual);

    // Orientation
    // WS_GROUP closes the scale radio group (arrow keys stay in Fit/Actual)
    // and starts the orientation group.
    st.combo_orientation = create_dlg_control(
        st, hwnd, L"COMBOBOX", std::wstring(),
        CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP | WS_GROUP, 152, 168, 114,
        80, kIdOrientCombo);

    // Copies
    st.lbl_copies = create_dlg_control(
        st, hwnd, L"STATIC", viewer_string(IDS_PRINT_LBL_COPIES), SS_LEFT, 10,
        207, 36, 9, 0);
    st.edit_copies = create_dlg_control(
        st, hwnd, L"EDIT", L"1",
        WS_TABSTOP | ES_NUMBER | ES_LEFT | ES_AUTOHSCROLL, 48, 204, 34, 13,
        kIdEditCopies);

    // Output (Color + Quality; right column)
    st.lbl_color = create_dlg_control(
        st, hwnd, L"STATIC", viewer_string(IDS_PRINT_LBL_COLOR), SS_LEFT, 287,
        20, 38, 9, 0);
    st.combo_color = create_dlg_control(
        st, hwnd, L"COMBOBOX", std::wstring(),
        CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 328, 17, 99, 80,
        kIdColorCombo);
    st.lbl_quality = create_dlg_control(
        st, hwnd, L"STATIC", viewer_string(IDS_PRINT_LBL_QUALITY), SS_LEFT, 287,
        37, 38, 9, 0);
    st.combo_quality = create_dlg_control(
        st, hwnd, L"COMBOBOX", std::wstring(),
        CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 328, 34, 99, 80,
        kIdQualityCombo);

    // Preview canvas (owner-draw static)
    st.preview_canvas = create_dlg_control(
        st, hwnd, L"STATIC", std::wstring(), SS_OWNERDRAW, 287, 78, 140, 145,
        kIdPreviewCanvas);

    // Progress + status + buttons
    st.progress_bar = create_dlg_control(
        st, hwnd, PROGRESS_CLASSW, std::wstring(), PBS_SMOOTH, 7, 236, 426, 9,
        kIdProgressBar);
    st.txt_status = create_dlg_control(
        st, hwnd, L"STATIC", viewer_string(IDS_PRINT_STATUS_READY), SS_LEFT, 7,
        253, 336, 10, kIdStatusText);
    st.btn_print = create_dlg_control(
        st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_BTN_PRINT),
        BS_DEFPUSHBUTTON | WS_TABSTOP, 348, 251, 40, 14, IDOK);
    if (st.btn_print != nullptr) {
        SendMessageW(hwnd, DM_SETDEFID, IDOK, 0);
    }
    st.btn_cancel = create_dlg_control(
        st, hwnd, L"BUTTON", viewer_string(IDS_PRINT_BTN_CANCEL),
        BS_PUSHBUTTON | WS_TABSTOP, 393, 251, 40, 14, IDCANCEL);

    if (st.font != nullptr) {
        EnumChildWindows(hwnd, set_child_font_cb,
                         reinterpret_cast<LPARAM>(st.font));
    }

    // Initial control state / lists.
    Button_SetCheck(st.rb_all, BST_CHECKED);
    Button_SetCheck(st.rb_current, BST_UNCHECKED);
    Button_SetCheck(st.rb_custom, BST_UNCHECKED);
    Button_SetCheck(st.rb_fit, BST_CHECKED);
    Button_SetCheck(st.rb_actual, BST_UNCHECKED);
    if (st.edit_copies != nullptr) {
        SetWindowTextW(st.edit_copies, L"1");
    }
    if (st.edit_custom != nullptr) {
        SetWindowTextW(st.edit_custom, L"");
    }

    if (st.combo_orientation != nullptr) {
        SendMessageW(st.combo_orientation, CB_RESETCONTENT, 0, 0);
        const std::wstring s_auto = viewer_string(IDS_PRINT_ORIENT_AUTO);
        const std::wstring s_portrait = viewer_string(IDS_PRINT_ORIENT_PORTRAIT);
        const std::wstring s_landscape =
            viewer_string(IDS_PRINT_ORIENT_LANDSCAPE);
        SendMessageW(st.combo_orientation, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(s_auto.c_str()));
        SendMessageW(st.combo_orientation, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(s_portrait.c_str()));
        SendMessageW(st.combo_orientation, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(s_landscape.c_str()));
        SendMessageW(st.combo_orientation, CB_SETCURSEL, 0, 0);
    }

    st.printers = enumerate_printers();
    if (st.combo_printer != nullptr) {
        SendMessageW(st.combo_printer, CB_RESETCONTENT, 0, 0);
        const std::wstring suffix = viewer_string(IDS_PRINT_DEFAULT_SUFFIX);
        for (const auto& p : st.printers) {
            std::wstring label = p.name;
            if (p.is_default) {
                label += suffix;
            }
            SendMessageW(st.combo_printer, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(label.c_str()));
        }
        if (!st.printers.empty()) {
            SendMessageW(st.combo_printer, CB_SETCURSEL, 0, 0);
        }
    }

    if (!st.printers.empty()) {
        on_printer_changed(st);
    } else {
        st.caps = printer_capabilities{};
        st.resolutions.clear();
        st.current_devmode = print_devmode{};
        rebuild_quality_choices(st);
        select_quality_from_devmode(st);
        populate_papers(st);
        populate_output_controls(st);
        refresh_metrics(st);
    }

    start_preview_thumbnail(st);

    st.in_update = false;
    recompute_options(st, false);

    if (st.progress_bar != nullptr) {
        SendMessageW(st.progress_bar, PBM_SETRANGE32, 0, 1);
        SendMessageW(st.progress_bar, PBM_SETPOS, 0, 0);
    }

    if (st.combo_printer != nullptr) {
        SetFocus(st.combo_printer);
    }
    return false;  // focus set explicitly (matches resize_dialog pattern)
}

INT_PTR CALLBACK print_dialog_proc(HWND hwnd, UINT msg, WPARAM wparam,
                                   LPARAM lparam) {
    auto* st = reinterpret_cast<print_dialog_state*>(
        GetWindowLongPtrW(hwnd, DWLP_USER));

    // Timerless fallback when SetTimer failed: drain worker state flags on
    // ordinary input/paint traffic so completion and preview are not lost.
    if (st != nullptr && st->poll_timer_failed &&
        (st->running || st->preview_pending)) {
        switch (msg) {
            case WM_PAINT:
            case WM_ACTIVATE:
            case WM_MOUSEMOVE:
            case WM_SETCURSOR:
            case WM_KEYDOWN:
            case WM_COMMAND:
                poll_worker_state(*st);
                if (st->dialog_ended) {
                    return TRUE;
                }
                break;
            default:
                break;
        }
    }

    switch (msg) {
        case WM_INITDIALOG: {
            st = reinterpret_cast<print_dialog_state*>(lparam);
            if (st == nullptr) {
                return FALSE;
            }
            st->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, DWLP_USER,
                              reinterpret_cast<LONG_PTR>(st));
            init_print_dialog(*st, hwnd);
            return FALSE;
        }

        case WM_COMMAND: {
            if (st == nullptr) {
                return FALSE;
            }
            const int id = LOWORD(wparam);
            const int code = HIWORD(wparam);
            if (id == IDOK) {
                if (code == BN_CLICKED) {
                    on_start_print(*st);
                }
                return TRUE;
            }
            if (id == IDCANCEL) {
                if (code == BN_CLICKED) {
                    on_cancel_clicked(*st);
                }
                return TRUE;
            }
            if (st->in_update) {
                return TRUE;
            }
            if (id == kIdPrinterProps && code == BN_CLICKED) {
                on_properties_clicked(*st);
                return TRUE;
            }
            if (code == CBN_SELCHANGE) {
                switch (id) {
                    case kIdPrinterCombo:
                        on_printer_combo_changed(*st);
                        return TRUE;
                    case kIdPaperCombo:
                        on_paper_combo_changed(*st);
                        return TRUE;
                    case kIdOrientCombo:
                        on_orientation_combo_changed(*st);
                        return TRUE;
                    case kIdColorCombo:
                        on_color_combo_changed(*st);
                        return TRUE;
                    case kIdQualityCombo:
                        on_quality_combo_changed(*st);
                        return TRUE;
                    default:
                        break;
                }
            }
            if (code == BN_CLICKED) {
                if (id == kIdRadioAll || id == kIdRadioCurrent ||
                    id == kIdRadioCustom) {
                    on_pages_radio_changed(*st, id);
                    return TRUE;
                }
                if (id == kIdRadioFit) {
                    st->scale_mode = print_scale_mode::fit;
                    recompute_options(*st, false);
                    return TRUE;
                }
                if (id == kIdRadioActual) {
                    st->scale_mode = print_scale_mode::actual_size;
                    recompute_options(*st, false);
                    return TRUE;
                }
            }
            if (code == EN_CHANGE &&
                (id == kIdEditCustom || id == kIdEditCopies)) {
                recompute_options(*st, false);
                return TRUE;
            }
            break;
        }

        case WM_DRAWITEM: {
            if (st == nullptr) {
                return FALSE;
            }
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
            if (dis != nullptr && dis->CtlID == kIdPreviewCanvas) {
                draw_preview(*st, dis->hDC, dis->rcItem);
                return TRUE;
            }
            break;
        }

        case kMsgPrintProgress: {
            if (st != nullptr) {
                handle_print_progress(*st);
            }
            return TRUE;
        }

        case kMsgPrintFinished: {
            if (st != nullptr) {
                handle_print_finished(*st);
            }
            return TRUE;
        }

        case kMsgPreviewFinished: {
            if (st != nullptr) {
                handle_preview_finished(*st);
            }
            return TRUE;
        }

        case WM_TIMER: {
            if (st != nullptr && wparam == static_cast<WPARAM>(kPollTimerId)) {
                poll_worker_state(*st);
                return TRUE;
            }
            break;
        }

        case WM_CTLCOLORDLG: {
            if (st != nullptr && st->brush_bg != nullptr) {
                return reinterpret_cast<INT_PTR>(st->brush_bg);
            }
            return FALSE;
        }

        case WM_CTLCOLORSTATIC: {
            if (st != nullptr) {
                HDC dc = reinterpret_cast<HDC>(wparam);
                const HWND ctl = reinterpret_cast<HWND>(lparam);
                const bool enabled =
                    (ctl == nullptr) || (IsWindowEnabled(ctl) != FALSE);
                COLORREF text_color = st->color_text;
                if (!enabled) {
                    text_color = st->color_text_disabled;
                } else if (GetDlgCtrlID(ctl) == kIdStatusText &&
                           st->show_error) {
                    text_color = error_text_color(*st);
                }
                SetTextColor(dc, text_color);
                SetBkColor(dc, st->color_bg);
                return reinterpret_cast<INT_PTR>(st->brush_bg);
            }
            return FALSE;
        }

        case WM_CTLCOLORBTN: {
            if (st != nullptr && st->brush_bg != nullptr) {
                const HDC dc = reinterpret_cast<HDC>(wparam);
                const HWND ctl = reinterpret_cast<HWND>(lparam);
                const bool enabled =
                    (ctl == nullptr) || (IsWindowEnabled(ctl) != FALSE);
                SetTextColor(dc, enabled ? st->color_text
                                         : st->color_text_disabled);
                SetBkColor(dc, st->color_bg);
                return reinterpret_cast<INT_PTR>(st->brush_bg);
            }
            return FALSE;
        }

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            if (st != nullptr && st->brush_edit_bg != nullptr) {
                HDC dc = reinterpret_cast<HDC>(wparam);
                const HWND ctl = reinterpret_cast<HWND>(lparam);
                const bool enabled =
                    (ctl == nullptr) || (IsWindowEnabled(ctl) != FALSE);
                SetTextColor(dc, enabled ? st->color_edit_text
                                         : st->color_text_disabled);
                SetBkColor(dc, st->color_edit_bg);
                return reinterpret_cast<INT_PTR>(st->brush_edit_bg);
            }
            return FALSE;
        }

        case WM_CLOSE: {
            if (st != nullptr) {
                on_cancel_clicked(*st);
                return TRUE;
            }
            return FALSE;
        }

        case WM_DESTROY: {
            if (st != nullptr) {
                if (st->poll_timer_active) {
                    KillTimer(hwnd, kPollTimerId);
                    st->poll_timer_active = false;
                }
                // Signal teardown + abort worker notify retries BEFORE joining
                // so a worker blocked in notify_dialog exits promptly.
                st->teardown.store(true, std::memory_order_relaxed);
                st->preview_stop.store(true, std::memory_order_relaxed);
                st->preview_cancel.store(true, std::memory_order_relaxed);
                st->cancel_flag.store(true, std::memory_order_relaxed);
                if (st->preview_thread.joinable()) {
                    st->preview_thread.join();
                }
                if (st->print_thread.joinable()) {
                    st->print_thread.join();
                }
                release_preview_back_buffer(*st);
                if (st->font_owned && st->font != nullptr) {
                    DeleteObject(st->font);
                }
                st->font = nullptr;
                st->font_owned = false;
                // Only delete brushes the dialog owns; High Contrast uses
                // shared system brushes that must never be deleted.
                release_theme_brushes(*st);
                SetWindowLongPtrW(hwnd, DWLP_USER, 0);
            }
            // Deliberately no PostQuitMessage.
            return TRUE;
        }

        case WM_DPICHANGED: {
            if (st == nullptr) {
                return FALSE;
            }
            // Limitation: dialogs created at runtime via DLGTEMPLATE +
            // DialogBoxIndirectParamW normally do not receive WM_DPICHANGED;
            // this handles it only if the system delivers it (e.g. a DPI
            // change notification while the modal loop runs).
            const UINT new_dpi = static_cast<UINT>(LOWORD(wparam));
            if (new_dpi != 0) {
                st->dpi = new_dpi;
            }
            recreate_dialog_font(*st, new_dpi);
            relayout_dialog_controls(*st);
            if (lparam != 0) {
                const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (st->preview_canvas != nullptr) {
                InvalidateRect(st->preview_canvas, nullptr, TRUE);
            }
            return TRUE;
        }

        default:
            break;
    }
    return FALSE;
}

}  // namespace

print_dialog_result show_print_dialog(
    HWND hwnd_owner,
    const print_dialog_request& request) noexcept {
    print_dialog_result result;
    result.outcome = print_dialog_outcome::cancelled;
    try {
        print_dialog_state st;
        st.request = &request;

        struct {
            DLGTEMPLATE dlg;
            WORD menu;
            WORD window_class;
            WCHAR title[64];
        } tmpl{};
        tmpl.dlg.style = DS_MODALFRAME | DS_CENTER | WS_POPUP | WS_CAPTION |
                         WS_SYSMENU;
        tmpl.dlg.dwExtendedStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
        tmpl.dlg.cdit = 0;
        tmpl.dlg.x = 0;
        tmpl.dlg.y = 0;
        tmpl.dlg.cx = static_cast<short>(kDlgWidthDlu);
        tmpl.dlg.cy = static_cast<short>(kDlgHeightDlu);
        tmpl.menu = 0;
        tmpl.window_class = 0;
        const std::wstring title = viewer_string(IDS_PRINT_DIALOG_TITLE);
        wcsncpy_s(tmpl.title, title.c_str(), _TRUNCATE);

        const INT_PTR rc = DialogBoxIndirectParamW(
            GetModuleHandleW(nullptr),
            reinterpret_cast<LPCDLGTEMPLATEW>(&tmpl), hwnd_owner,
            print_dialog_proc, reinterpret_cast<LPARAM>(&st));
        if (rc == -1) {
            result.outcome = print_dialog_outcome::dialog_failed;
            result.detail = "print dialog could not be presented";
            return result;
        }
        result.outcome = st.outcome;
        return result;
    } catch (...) {
        result.outcome = print_dialog_outcome::dialog_failed;
        result.detail = "print dialog failed";
        return result;
    }
}

}  // namespace oz::viewer
