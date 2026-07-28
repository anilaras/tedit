#include "tuicon/action.h"

const char *tuicon_action_name(TuiconAction action) {
    static const char *const names[ACTION_COUNT] = {
        "none", "quit", "show_help", "close_modal", "focus_next", "focus_previous",
        "connect_toggle", "port_select_next", "port_select_previous", "send", "clear_view",
        "scroll_up", "scroll_down", "scroll_home", "scroll_end", "toggle_follow",
        "toggle_view_mode", "force_redraw", "toggle_batch_send", "terminal_input", "copy_selection",
        "paste_selection", "selection_begin", "selection_update", "selection_end",
        "setting_select_previous", "setting_select_next", "setting_decrease", "setting_increase",
        "toggle_ports", "toggle_settings", "refresh_ports", "toggle_hex", "send_hex",
        "toggle_log_menu", "toggle_logging", "toggle_log_format", "open_setting_choices", "apply_setting_choice",
        "open_custom_baud", "apply_custom_baud", "new_tab_menu", "new_tab",
        "new_hex_tab", "close_tab_request", "close_tab_confirm",
        "close_tab_cancel", "switch_tab_previous", "switch_tab_next", "select_tab", "rename_tab", "apply_tab_rename",
        "new_text_tab", "editor_input", "editor_newline", "editor_backspace", "editor_delete",
        "editor_move", "editor_toggle_insert", "editor_undo", "editor_redo", "editor_cut",
        "editor_select_all", "editor_open", "editor_apply_open", "editor_save", "editor_save_as",
        "editor_apply_save_as", "editor_reload", "editor_convert_utf8", "editor_find",
        "editor_find_next", "editor_replace", "editor_replace_current",
        "editor_replace_all", "editor_goto",
        "editor_apply_goto", "editor_settings", "editor_toggle_auto_indent",
        "editor_toggle_wrap", "editor_toggle_folding", "editor_toggle_fold",
        "editor_syntax_select", "editor_apply_syntax",
        "editor_load_syntax_definition", "editor_load_syntax_plugin",
        "editor_apply_syntax_definition", "editor_apply_syntax_plugin",
        "editor_plugin_trust_once", "editor_plugin_trust_always",
        "editor_plugin_cancel",
        "editor_toggle_lines", "editor_toggle_hex_column", "editor_tab",
        "editor_reverse_tab", "editor_set_cursor", "editor_lint", "editor_lint_next",
        "editor_lint_previous", "editor_lint_select", "editor_discard_close",
        "editor_save_close", "editor_overwrite", "file_browser_cancel",
        "file_browser_move", "file_browser_home", "file_browser_end",
        "file_browser_parent", "file_browser_activate",
        "file_browser_toggle_hidden", "file_browser_input",
        "file_browser_backspace", "file_browser_delete",
        "file_browser_cursor_left", "file_browser_cursor_right",
        "file_browser_cursor_home", "file_browser_cursor_end",
        "file_browser_select", "file_browser_focus_list",
        "file_browser_focus_name"
    };
    if (action < ACTION_NONE || action >= ACTION_COUNT) return "invalid";
    return names[action];
}
