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
        "open_custom_baud", "apply_custom_baud", "new_tab", "close_tab_request", "close_tab_confirm",
        "close_tab_cancel", "switch_tab_previous", "switch_tab_next", "select_tab", "rename_tab", "apply_tab_rename"
    };
    if (action < ACTION_NONE || action >= ACTION_COUNT) return "invalid";
    return names[action];
}
