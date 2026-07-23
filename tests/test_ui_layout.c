#include "tuicon/ui.h"

#include <stdbool.h>

bool test_ui_layout(void);

bool test_ui_layout(void) {
    TuiconLayout layout;
    TuiconUi ui;
    TuiconRenderer renderer = { 0 };
    TuiconSerial serial;
    TuiconTabLabel tabs[] = { { "Terminal 1", false }, { "Device B", true }, { "Terminal 3", false } };
    TuiconInputEvent event = { 0 };
    tuicon_ui_calculate_layout(&layout, 120, 40); if (layout.too_small || layout.compact || layout.terminal.width <= 0 || !tuicon_ui_hit(&layout.terminal, layout.terminal.x, layout.terminal.y)) return false;
    tuicon_ui_calculate_layout(&layout, 50, 20); if (layout.too_small || !layout.compact || layout.terminal.width != 48) return false;
    tuicon_ui_calculate_layout(&layout, 31, 10); if (!layout.too_small) return false;
    tuicon_ui_calculate_layout(&layout, 32, 9); if (!layout.too_small) return false;
    tuicon_ui_calculate_layout(&layout, 32, 10); if (layout.too_small || layout.terminal.width <= 0 || layout.tab_bar.y != 0) return false;
    tuicon_ui_init(&ui); ui.focus = TUICON_FOCUS_TERMINAL;
    tuicon_serial_init(&serial);
    if (!tuicon_renderer_resize(&renderer, 120, 40)) return false;
    {
        static const uint8_t turkish[] = { 0xc5U, 0x9fU, 0xc4U, 0xb1U, 0xc4U, 0x9fU };
        if (tuicon_buffer_write(&serial.rx, turkish, sizeof(turkish)) != sizeof(turkish)) {
            tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
        }
    }
    tuicon_ui_render(&ui, &renderer, &serial, tabs, sizeof(tabs) / sizeof(tabs[0]), 1U);
    if (ui.layout.tabs[1].width <= 0 || ui.layout.terminal.y != 2) { tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false; }
    if (renderer.current[(size_t)ui.layout.tabs[1].y * 120U + (size_t)ui.layout.tabs[1].x + 3U].glyph != 'D' ||
        renderer.current[(size_t)ui.layout.terminal.y * 120U + (size_t)ui.layout.terminal.x + 3U].glyph != 'D' ||
        ui.layout.tab_new.width != 5 || renderer.current[(size_t)ui.layout.tab_new.y * 120U +
                                                          (size_t)ui.layout.tab_new.x + 2U].glyph != '+') {
        tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    if (renderer.current[(size_t)(ui.layout.terminal.y + 2) * 120U + (size_t)(ui.layout.terminal.x + 2)].glyph != 0x015fU ||
        renderer.current[(size_t)(ui.layout.terminal.y + 2) * 120U + (size_t)(ui.layout.terminal.x + 3)].glyph != 0x0131U ||
        renderer.current[(size_t)(ui.layout.terminal.y + 2) * 120U + (size_t)(ui.layout.terminal.x + 4)].glyph != 0x011fU) {
        tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    {
        size_t start, end;
        if (!tuicon_ui_terminal_selection_range(&ui, &serial.rx, ui.layout.terminal.x + 2, ui.layout.terminal.y + 2, &start, &end) ||
            start != 0U || end != 2U ||
            !tuicon_ui_terminal_selection_range(&ui, &serial.rx, ui.layout.terminal.x + 4, ui.layout.terminal.y + 2, &start, &end) ||
            start != 4U || end != 6U) {
            tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
        }
    }
    ui.selection_active = true; ui.selection_start = 0U; ui.selection_end = 6U;
    tuicon_ui_render(&ui, &renderer, &serial, tabs, sizeof(tabs) / sizeof(tabs[0]), 1U);
    if (renderer.current[(size_t)(ui.layout.terminal.y + 2) * 120U + (size_t)(ui.layout.terminal.x + 3)].attributes != TUICON_ATTR_REVERSE) {
        tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    ui.selection_active = false;
    event.type = TUICON_INPUT_MOUSE; event.mouse_pressed = true;
    event.mouse_x = ui.layout.terminal.x + 2; event.mouse_y = ui.layout.terminal.y + 2;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_SELECTION_BEGIN || !ui.selection_dragging) return false;
    event.mouse_motion = true; event.mouse_x = ui.layout.terminal.x + 4;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_SELECTION_UPDATE) return false;
    event.mouse_motion = false; event.mouse_pressed = false;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_SELECTION_END) return false;
    event.type = TUICON_INPUT_MOUSE; event.mouse_pressed = true;
    event.mouse_x = ui.layout.tabs[1].x; event.mouse_y = ui.layout.tabs[1].y;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_SELECT_TAB || ui.tab_target != 1U) { tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false; }
    event.mouse_x = ui.layout.tabs[1].x + ui.layout.tabs[1].width - 2;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_CLOSE_TAB_REQUEST) { tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false; }
    event.mouse_x = ui.layout.tab_new.x + 2; event.mouse_y = ui.layout.tab_new.y;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_NEW_TAB) { tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false; }
    event = (TuiconInputEvent){ 0 };
    event.type = TUICON_INPUT_KEY; event.key = TUICON_KEY_PRINTABLE; event.byte = 'x';
    if (tuicon_ui_input_action(&ui, &event) != ACTION_TERMINAL_INPUT || ui.terminal_input_length != 1U || ui.terminal_input[0] != 'x') return false;
    event.key = TUICON_KEY_CONTROL; event.control = 12;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_CLEAR_VIEW) return false;
    event.control = 3;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_COPY_SELECTION) return false;
    event.control = 22;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_PASTE_SELECTION) return false;
    event.control = 19;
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
    event.key = TUICON_KEY_F3;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_TOGGLE_SETTINGS) return false;
    ui.ports_open = false; ui.custom_baud_open = true; ui.custom_baud_length = 0U;
    event.key = TUICON_KEY_PRINTABLE; event.byte = '2';
    if (tuicon_ui_input_action(&ui, &event) != ACTION_NONE || ui.custom_baud_length != 1U) return false;
    event.key = TUICON_KEY_ENTER;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_APPLY_CUSTOM_BAUD) return false;
    ui.custom_baud_open = false;
    event.key = TUICON_KEY_F7;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_RENAME_TAB) return false;
    event.key = TUICON_KEY_F8;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_SWITCH_TAB_PREVIOUS) return false;
    event.key = TUICON_KEY_F9;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_SWITCH_TAB_NEXT) return false;
    event.key = TUICON_KEY_CONTROL; event.control = 20;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_NEW_TAB) return false;
    event.control = 23;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_CLOSE_TAB_REQUEST) return false;
    tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial);
    return true;
}
