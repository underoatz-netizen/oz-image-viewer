// oz/viewer/print_dialog.hpp - in-app full-option modal Print dialog
// (GDI/winspool only, no COM STA, no system common print dialog). The dialog owns
// printer/paper/capability discovery, live first-sheet layout preview, the
// preview thumbnail thread (only when active edit commands exist) and the
// print worker thread (run_print_job with progress/cancel posts). All GDI
// resources, printer handles and threads are released before return on every
// path.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "print_worker.hpp"
#include "oz/viewer_core/cache.hpp"

#include <memory>

namespace oz::viewer {

// Explicit outcome classification of a print dialog invocation.
enum class print_dialog_outcome {
    success_print,  // A job completed and was spooled successfully
    cancelled,      // User dismissed the dialog or cancelled the job (quiet)
    dialog_failed,  // The dialog could not be presented
};

struct print_dialog_result {
    print_dialog_outcome outcome = print_dialog_outcome::cancelled;
    const char* detail = nullptr;  // Non-allocating static description
};

// Request for the in-app modal Print dialog (PikaPrint).
// `source` carries the immutable print source specification (existing retained
// source or stable-identity file acquisition, active edit commands, memory
// budget). `preview` is the currently presented decoded image (top-down
// premultiplied BGRA8); the dialog-owned preview worker thread builds the
// preview thumbnail from it when no active edit commands exist (and reports
// post-edit dims for edited sources). `image_width_px`/`image_height_px`/
// `dpi_x`/`dpi_y` describe the natural image geometry/DPI (embedded DPI or 96
// fallback) shared with the print worker layout math.
struct print_dialog_request {
    print_source_spec source;
    std::shared_ptr<const oz::viewer_core::decoded_image_data> preview;
    int image_width_px = 0;
    int image_height_px = 0;
    double dpi_x = 96.0;
    double dpi_y = 96.0;
};

// Production entry point to present the Print dialog on the given owner window.
print_dialog_result show_print_dialog(
    HWND hwnd_owner,
    const print_dialog_request& request) noexcept;

// RAII Print Attempt Guard for tracking in-progress dialog and gating reentrancy.
template <typename StateType, typename RefreshFn>
class basic_print_attempt_guard {
public:
    basic_print_attempt_guard(StateType& state, RefreshFn refresh)
        : state_(state), refresh_(refresh) {
        state_.print_dialog_in_progress = true;
        refresh_(state_);
    }

    ~basic_print_attempt_guard() {
        if (active_) {
            state_.print_dialog_in_progress = false;
            refresh_(state_);
        }
    }

    basic_print_attempt_guard(const basic_print_attempt_guard&) = delete;
    basic_print_attempt_guard& operator=(const basic_print_attempt_guard&) = delete;

    void disengage_and_preserve() noexcept {
        state_.print_dialog_in_progress = false;
        active_ = false;
    }

    [[nodiscard]] bool is_active() const noexcept {
        return active_;
    }

private:
    StateType& state_;
    RefreshFn refresh_;
    bool active_ = true;
};

}  // namespace oz::viewer
