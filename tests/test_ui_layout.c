#include "tuicon/ui.h"

#include <stdbool.h>

bool test_ui_layout(void);

bool test_ui_layout(void) {
    TuiconLayout layout;
    TuiconUi ui;
    TuiconInputEvent event = { 0 };
    tuicon_ui_calculate_layout(&layout, 120, 40); if (layout.too_small || layout.compact || layout.terminal.width <= 0 || !tuicon_ui_hit(&layout.terminal, layout.terminal.x, layout.terminal.y)) return false;
    tuicon_ui_calculate_layout(&layout, 50, 20); if (layout.too_small || !layout.compact || layout.terminal.width != 48) return false;
    tuicon_ui_calculate_layout(&layout, 31, 10); if (!layout.too_small) return false;
    tuicon_ui_calculate_layout(&layout, 32, 10); if (layout.too_small || layout.terminal.width <= 0) return false;
    tuicon_ui_init(&ui); ui.focus = TUICON_FOCUS_TERMINAL;
    event.type = TUICON_INPUT_KEY; event.key = TUICON_KEY_PRINTABLE; event.byte = 'x';
    if (tuicon_ui_input_action(&ui, &event) != ACTION_TERMINAL_INPUT || ui.terminal_input_length != 1U || ui.terminal_input[0] != 'x') return false;
    event.key = TUICON_KEY_CONTROL; event.control = 19;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_TOGGLE_BATCH_SEND) return false;
    ui.focus = TUICON_FOCUS_PORTS;
    event.key = TUICON_KEY_ENTER; event.control = 0;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_TOGGLE_PORTS) return false;
    event.key = TUICON_KEY_TAB;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_FOCUS_NEXT) return false;
    ui.settings_open = true; ui.setting_index = 0U;
    event.key = TUICON_KEY_ENTER;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_OPEN_SETTING_CHOICES) return false;
    ui.settings_choice_open = true; ui.setting_choice = 0U;
    event.key = TUICON_KEY_DOWN;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_NONE || ui.setting_choice != 1U) return false;
    event.key = TUICON_KEY_ENTER;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_APPLY_SETTING_CHOICE) return false;
    ui.settings_choice_open = false; ui.settings_open = false; ui.ports_open = false;
    event.key = TUICON_KEY_F5;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_NONE) return false;
    ui.ports_open = true;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_REFRESH_PORTS) return false;
    ui.ports_open = false; ui.custom_baud_open = true; ui.custom_baud_length = 0U;
    event.key = TUICON_KEY_PRINTABLE; event.byte = '2';
    if (tuicon_ui_input_action(&ui, &event) != ACTION_NONE || ui.custom_baud_length != 1U) return false;
    event.key = TUICON_KEY_ENTER;
    return tuicon_ui_input_action(&ui, &event) == ACTION_APPLY_CUSTOM_BAUD;
}
