# check_print_isolation.cmake - source-scan CTest for the custom Print dialog
# isolation contract: the print path exists only behind the explicit
# interactive Print flow (zero printer/dialog/GDI/worker/source-acquisition
# work in --benchmark and --navigation-benchmark runs), the legacy system
# print dialog and old single-flight controller are gone, the dialog-owned
# worker owns the GDI spool calls, and the worker never reuses the Save
# pipeline or renderer readback.
#
# Usage: cmake -DMAIN_CPP=<src/viewer/main.cpp> -DVIEWER_DIR=<src/viewer>
#        -DSRC_DIR=<src> -P check_print_isolation.cmake

if(NOT EXISTS "${MAIN_CPP}")
    message(FATAL_ERROR "main.cpp not found: ${MAIN_CPP}")
endif()
if(NOT DEFINED VIEWER_DIR)
    message(FATAL_ERROR "VIEWER_DIR not set")
endif()
if(NOT DEFINED SRC_DIR)
    get_filename_component(SRC_DIR "${VIEWER_DIR}/.." ABSOLUTE)
endif()

set(PRINT_WORKER_HPP "${VIEWER_DIR}/print_worker.hpp")
set(PRINT_WORKER_CPP "${VIEWER_DIR}/print_worker.cpp")
set(PRINT_LAYOUT_HPP "${VIEWER_DIR}/print_layout.hpp")
set(PRINT_LAYOUT_CPP "${VIEWER_DIR}/print_layout.cpp")
set(PRINT_DLG_HPP "${VIEWER_DIR}/print_dialog.hpp")
set(PRINT_DLG_CPP "${VIEWER_DIR}/print_dialog.cpp")
set(PRINT_JOB_HPP "${VIEWER_DIR}/print_job.hpp")
set(CMD_STATE_HPP "${VIEWER_DIR}/ui_command_state.hpp")
set(CMD_STATE_CPP "${VIEWER_DIR}/ui_command_state.cpp")
set(VIEWER_CMAKE "${VIEWER_DIR}/CMakeLists.txt")
foreach(f IN ITEMS "${PRINT_WORKER_HPP}" "${PRINT_WORKER_CPP}"
                   "${PRINT_LAYOUT_HPP}" "${PRINT_LAYOUT_CPP}"
                   "${PRINT_DLG_HPP}" "${PRINT_DLG_CPP}" "${PRINT_JOB_HPP}"
                   "${CMD_STATE_HPP}" "${CMD_STATE_CPP}" "${VIEWER_CMAKE}")
    if(NOT EXISTS "${f}")
        message(FATAL_ERROR "required print file not found: ${f}")
    endif()
endforeach()

# The legacy system print dialog + old controller files must be deleted.
foreach(removed IN ITEMS "${VIEWER_DIR}/print_controller.hpp"
                          "${VIEWER_DIR}/print_controller.cpp")
    if(EXISTS "${removed}")
        message(FATAL_ERROR "legacy print controller file still exists: ${removed}")
    endif()
endforeach()

file(READ "${MAIN_CPP}" content)
file(READ "${PRINT_WORKER_CPP}" worker_content)
file(READ "${PRINT_DLG_CPP}" print_dlg_content)
file(READ "${CMD_STATE_HPP}" cmd_hpp_content)
file(READ "${CMD_STATE_CPP}" cmd_cpp_content)
file(READ "${VIEWER_CMAKE}" cmake_content)

# 0. No legacy markers anywhere in src/ (comments included).
file(GLOB_RECURSE SRC_FILES "${SRC_DIR}/*")
foreach(sym IN ITEMS "PrintDlgExW" "print_controller" "pending_print"
                     "kMsgPrintComplete" "print_ctrl")
    foreach(src_file IN LISTS SRC_FILES)
        if(IS_DIRECTORY "${src_file}")
            continue()
        endif()
        file(READ "${src_file}" src_text)
        string(FIND "${src_text}" "${sym}" sym_pos)
        if(NOT sym_pos EQUAL -1)
            message(FATAL_ERROR "Forbidden legacy print marker '${sym}' found in ${src_file}")
        endif()
    endforeach()
endforeach()

# 1. The print entry point exists and refuses both non-interactive modes first.
string(FIND "${content}" "static void start_print(app_state& app) {" start_pos)
if(start_pos EQUAL -1)
    message(FATAL_ERROR "start_print definition not found in main.cpp")
endif()
string(SUBSTRING "${content}" ${start_pos} 300 start_window)
string(FIND "${start_window}" "app.benchmark || app.nav_benchmark" start_guard_pos)
if(start_guard_pos EQUAL -1)
    message(FATAL_ERROR "start_print must guard against benchmark and nav_benchmark")
endif()

# Delimit the whole start_print definition for ownership assertions.
string(SUBSTRING "${content}" ${start_pos} -1 start_tail)
string(FIND "${start_tail}" "\n}" start_end_rel)
if(start_end_rel EQUAL -1)
    message(FATAL_ERROR "could not delimit the start_print body")
endif()
string(SUBSTRING "${content}" ${start_pos} ${start_end_rel} start_body)

# 2. Explicit Print dialog helper: the custom modal dialog is invoked with the
#    owner HWND and request; the old system-dialog API is not used.
string(FIND "${start_body}" "show_print_dialog(app.hwnd, request)" dlg_call_pos)
if(dlg_call_pos EQUAL -1)
    message(FATAL_ERROR "start_print must call show_print_dialog(app.hwnd, request)")
endif()
foreach(sym IN ITEMS "PrintDlgEx" "PrintDlgW")
    string(FIND "${print_dlg_content}" "${sym}" dlg_api_pos)
    if(NOT dlg_api_pos EQUAL -1)
        message(FATAL_ERROR "legacy system print dialog API (${sym}) found in print_dialog.cpp")
    endif()
endforeach()
string(FIND "${print_dlg_content}" "DialogBox" dialogbox_pos)
if(dialogbox_pos EQUAL -1)
    message(FATAL_ERROR "print_dialog.cpp must present its own modal dialog")
endif()

# 3. No GDI printing, spooling, or printer discovery in main.cpp. The dialog
#    and its worker own the spool path.
foreach(sym IN ITEMS "StartDocW" "StartPage(" "StretchDIBits" "EndPage(" "EndDoc("
                     "AbortDoc" "CreateDCW" "CreateICW" "OpenPrinterW")
    string(FIND "${content}" "${sym}" sym_pos)
    if(NOT sym_pos EQUAL -1)
        message(FATAL_ERROR "Direct ${sym} in main.cpp; GDI spool work must stay in print_worker.cpp")
    endif()
endforeach()

# 4. The dialog-owned print worker owns the real GDI spool calls plus AbortDoc
#    and DeleteDC, never the Save pipeline and never renderer readback.
foreach(sym IN ITEMS "StartDocW" "StretchDIBits" "AbortDoc" "DeleteDC")
    string(FIND "${worker_content}" "${sym}" sym_pos)
    if(sym_pos EQUAL -1)
        message(FATAL_ERROR "print_worker.cpp does not own ${sym} (worker assumption changed)")
    endif()
endforeach()
foreach(sym IN ITEMS "execute_save" "redraw_retained_plan" "mark_saved" "push_command")
    string(FIND "${worker_content}" "${sym}" sym_pos)
    if(NOT sym_pos EQUAL -1)
        message(FATAL_ERROR "${sym} found in print_worker.cpp; the print worker must not reuse Save or mutate renderer/history/checkpoint state")
    endif()
endforeach()

# 5. The edit-pipeline engine stays gated out of the Editing-OFF print path.
string(FIND "${worker_content}" "#if OZVIEWER_ENABLE_EDITING" print_gate)
if(print_gate EQUAL -1)
    message(FATAL_ERROR "print_worker.cpp has no OZVIEWER_ENABLE_EDITING gate for the materialization branch")
endif()
string(FIND "${worker_content}" "materialize_edits" print_mat)
if(print_mat LESS print_gate)
    message(FATAL_ERROR "print_worker.cpp references materialize_edits before/without the editing gate")
endif()
string(FIND "${worker_content}" "edit commands not supported when editing is disabled" print_off_fallback)
if(print_off_fallback EQUAL -1)
    message(FATAL_ERROR "print_worker.cpp lost its Editing-OFF fail-closed branch")
endif()
string(FIND "${content}" "req.memory_budget = 0;" main_off_budget)
if(main_off_budget EQUAL -1)
    message(FATAL_ERROR "main.cpp print path lost its Editing-OFF zero-budget branch")
endif()

# 6. WM_COMMAND File Print dispatch is guarded by noninteractive_mode and the
#    command state.
string(FIND "${content}" "if (id == kIdFilePrint) {" cmd_pos)
if(cmd_pos EQUAL -1)
    message(FATAL_ERROR "kIdFilePrint handler not found in main.cpp")
endif()
string(SUBSTRING "${content}" ${cmd_pos} 600 cmd_window)
string(FIND "${cmd_window}" "noninteractive_mode(*app)" cmd_guard_pos)
if(cmd_guard_pos EQUAL -1)
    message(FATAL_ERROR "kIdFilePrint handler must be guarded by noninteractive_mode(*app)")
endif()
string(FIND "${cmd_window}" "start_print(*app)" cmd_start_pos)
if(cmd_start_pos EQUAL -1)
    message(FATAL_ERROR "kIdFilePrint handler must route to start_print(*app)")
endif()

# 7. Ctrl+P shortcut is guarded by noninteractive_mode, routes through the
#    command state, and defers to the modal Resize dialog in the prefilter.
string(FIND "${content}" "wparam == 'P'" key_pos)
if(key_pos EQUAL -1)
    message(FATAL_ERROR "WM_KEYDOWN Ctrl+P handler not found in main.cpp")
endif()
string(SUBSTRING "${content}" ${key_pos} 700 key_window)
string(FIND "${key_window}" "noninteractive_mode(*app)" key_guard_pos)
if(key_guard_pos EQUAL -1)
    message(FATAL_ERROR "WM_KEYDOWN Ctrl+P dispatch must be guarded by noninteractive_mode(*app)")
endif()
string(FIND "${content}" "msg.wParam == 'P'" prefilter_pos)
if(prefilter_pos EQUAL -1)
    message(FATAL_ERROR "message-loop prefilter does not handle the 'P' key")
endif()
string(SUBSTRING "${content}" ${prefilter_pos} 1200 prefilter_window)
string(FIND "${prefilter_window}" "IsChild(resize_hwnd, focused)" prefilter_dialog_pos)
if(prefilter_dialog_pos EQUAL -1)
    message(FATAL_ERROR "message-loop prefilter must defer Ctrl+P to the modal Resize dialog")
endif()

# 8. The Print item is reachable from the command bar's overflow menu (the
#    Lucide command bar replaced the Win32 File menu in v0.1.2), and that
#    overflow menu only opens in interactive mode.
set(CMD_MENU_HPP "${VIEWER_DIR}/command_menu.hpp")
if(NOT EXISTS "${CMD_MENU_HPP}")
    message(FATAL_ERROR "command_menu.hpp not found: ${CMD_MENU_HPP}")
endif()
file(READ "${CMD_MENU_HPP}" cmd_menu_content)
string(FIND "${cmd_menu_content}"
       "{static_cast<int>(ui_command_id::file_print), L\"&Print...\\tCtrl+P\", false}"
       menu_pos)
if(menu_pos EQUAL -1)
    message(FATAL_ERROR "Overflow menu Print item not found in command_menu.hpp")
endif()
string(FIND "${cmd_menu_content}" "ui_command_id::file_print," req_pos)
if(req_pos EQUAL -1)
    message(FATAL_ERROR "file_print is not listed in the required menu commands")
endif()
string(FIND "${content}" "should_open_overflow_menu_on_syscommand(" sysmenu_pos)
if(sysmenu_pos EQUAL -1)
    message(FATAL_ERROR "overflow menu SysCommand hook not found in main.cpp")
endif()
string(SUBSTRING "${content}" ${sysmenu_pos} 500 sysmenu_window)
string(FIND "${sysmenu_window}" "!noninteractive_mode(*app)" sysmenu_guard_pos)
if(sysmenu_guard_pos EQUAL -1)
    message(FATAL_ERROR "overflow menu open must be guarded by noninteractive_mode")
endif()
string(FIND "${content}" "route_f10_overflow_menu(" f10_pos)
if(f10_pos EQUAL -1)
    message(FATAL_ERROR "F10 overflow menu route not found in main.cpp")
endif()
string(SUBSTRING "${content}" ${f10_pos} 400 f10_window)
string(FIND "${f10_window}" "!noninteractive_mode(*app)" f10_guard_pos)
if(f10_guard_pos EQUAL -1)
    message(FATAL_ERROR "F10 overflow menu open must be guarded by noninteractive_mode")
endif()

# 9. Command-state seam: file_print id, print_busy context, and derivation.
string(FIND "${cmd_hpp_content}" "file_print = 110" id_pos)
if(id_pos EQUAL -1)
    message(FATAL_ERROR "ui_command_id::file_print = 110 not found")
endif()
string(FIND "${cmd_hpp_content}" "print_busy" busy_pos)
if(busy_pos EQUAL -1)
    message(FATAL_ERROR "ui_command_context lost its print_busy field")
endif()
string(FIND "${cmd_cpp_content}" "ui_command_id::file_print" derive_pos)
if(derive_pos EQUAL -1)
    message(FATAL_ERROR "derive_command_state has no file_print case")
endif()

# 10. The viewer build keeps print_layout/print_common/print_worker/print_dialog
#     unconditional (Editing-OFF prints too) while the edit worker stays behind
#     the editing gate; winspool is linked for printer discovery/spooling.
string(FIND "${cmake_content}" "if(OZVIEWER_ENABLE_EDITING)" gate_pos)
if(gate_pos EQUAL -1)
    message(FATAL_ERROR "src/viewer/CMakeLists.txt editing gate not found")
endif()
string(SUBSTRING "${cmake_content}" 0 ${gate_pos} cmake_before_gate)
foreach(worker_src IN ITEMS "print_worker.cpp" "print_layout.cpp"
                             "print_common.cpp" "print_dialog.cpp")
    string(FIND "${cmake_before_gate}" "${worker_src}" src_unconditional)
    if(src_unconditional EQUAL -1)
        message(FATAL_ERROR "${worker_src} is not in the unconditional viewer sources; Editing-OFF would not link it")
    endif()
endforeach()
string(FIND "${cmake_content}" "winspool" winspool_pos)
if(winspool_pos EQUAL -1)
    message(FATAL_ERROR "src/viewer/CMakeLists.txt must link winspool")
endif()

# 11. Actual command-context integration guard: current_ui_command_context
#     must wire ctx.print_busy directly to is_print_active(app), which is
#     driven by print_dialog_in_progress.
string(FIND "${content}" "static oz::viewer::ui_command_context current_ui_command_context(const app_state& app)" ctx_fn_pos)
if(ctx_fn_pos EQUAL -1)
    message(FATAL_ERROR "current_ui_command_context definition not found in main.cpp")
endif()
string(SUBSTRING "${content}" ${ctx_fn_pos} -1 ctx_tail)
string(FIND "${ctx_tail}" "\n}" ctx_end_rel)
if(ctx_end_rel EQUAL -1)
    message(FATAL_ERROR "could not delimit current_ui_command_context body")
endif()
string(SUBSTRING "${content}" ${ctx_fn_pos} ${ctx_end_rel} ctx_body)
string(FIND "${ctx_body}" "ctx.print_busy = is_print_active(app);" ctx_print_busy_pos)
if(ctx_print_busy_pos EQUAL -1)
    message(FATAL_ERROR "current_ui_command_context must assign ctx.print_busy = is_print_active(app);")
endif()

string(FIND "${content}" "static bool is_print_active(const app_state& app) {" is_print_fn_pos)
if(is_print_fn_pos EQUAL -1)
    message(FATAL_ERROR "is_print_active definition not found in main.cpp")
endif()
string(SUBSTRING "${content}" ${is_print_fn_pos} -1 is_print_tail)
string(FIND "${is_print_tail}" "\n}" is_print_end_rel)
if(is_print_end_rel EQUAL -1)
    message(FATAL_ERROR "could not delimit is_print_active body")
endif()
string(SUBSTRING "${content}" ${is_print_fn_pos} ${is_print_end_rel} is_print_body)
string(FIND "${is_print_body}" "app.print_dialog_in_progress" flag_pos)
if(flag_pos EQUAL -1)
    message(FATAL_ERROR "is_print_active must include app.print_dialog_in_progress")
endif()

# 12. Benchmark isolation intent: the print dialog's printer discovery / SPOOL
#     path stays out of non-interactive startup; the benchmark guard in
#     start_print precedes the dialog call, and the print path lives only
#     behind the interactive File Print entry.
string(FIND "${start_body}" "show_print_dialog(app.hwnd, request)" dlg_call2_pos)
if(dlg_call2_pos EQUAL -1 OR start_guard_pos GREATER dlg_call2_pos)
    message(FATAL_ERROR "start_print benchmark guard must precede show_print_dialog")
endif()

message(STATUS "check_print_isolation: OK (custom Print dialog, dialog-owned GDI worker, legacy markers absent, benchmark isolation, no Save/renderer reuse)")
