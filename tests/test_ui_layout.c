#include "tuicon/ui.h"
#include "tuicon/terminal.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

bool test_ui_layout(void);

bool test_ui_layout(void) {
    TuiconLayout layout;
    TuiconUi ui;
    TuiconRenderer renderer = { 0 };
    TuiconTerminalEmulator emulator;
    TuiconRenderer cursor_renderer = { 0 };
    TuiconSerial serial;
    TuiconTabLabel tabs[] = {
        { .title = "Terminal 1", .connected = false, .dirty = false, .kind_marker = 'S' },
        { .title = "Device B", .connected = true, .dirty = false, .kind_marker = 'S' },
        { .title = "Terminal 3", .connected = false, .dirty = false, .kind_marker = 'S' }
    };
    TuiconInputEvent event = { 0 };
    tuicon_ui_calculate_layout(&layout, 120, 40); if (layout.too_small || layout.compact || layout.terminal.width <= 0 || !tuicon_ui_hit(&layout.terminal, layout.terminal.x, layout.terminal.y)) return false;
    tuicon_ui_calculate_layout(&layout, 50, 20); if (layout.too_small || !layout.compact || layout.terminal.width != 48) return false;
    tuicon_ui_calculate_layout(&layout, 31, 10); if (!layout.too_small) return false;
    tuicon_ui_calculate_layout(&layout, 32, 9); if (!layout.too_small) return false;
    tuicon_ui_calculate_layout(&layout, 32, 10); if (layout.too_small || layout.terminal.width <= 0 || layout.tab_bar.y != 0) return false;
    tuicon_ui_init(&ui);
    if (ui.focus != TUICON_FOCUS_TERMINAL || ui.cursor_style != TUICON_CURSOR_BLOCK) return false;
    tuicon_serial_init(&serial);
    if (!tuicon_renderer_resize(&renderer, 120, 40)) return false;
    if (!tuicon_terminal_emulator_init(&emulator, 114, 33)) {
        tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    if (!tuicon_renderer_resize(&cursor_renderer, 2, 2)) {
        tuicon_renderer_destroy(&renderer); return false;
    }
    {
        int output_fd[2];
        char output[128];
        ssize_t read_count;
        tuicon_renderer_clear(&cursor_renderer, 37U, 40U);
        tuicon_renderer_set_cursor(&cursor_renderer, true, 1, 1, TUICON_CURSOR_UNDERLINE);
        if (pipe(output_fd) != 0 || !tuicon_renderer_present(&cursor_renderer, output_fd[1])) {
            tuicon_renderer_destroy(&cursor_renderer); tuicon_renderer_destroy(&renderer); return false;
        }
        (void)close(output_fd[1]);
        read_count = read(output_fd[0], output, sizeof(output) - 1U);
        (void)close(output_fd[0]);
        if (read_count <= 0) { tuicon_renderer_destroy(&cursor_renderer); tuicon_renderer_destroy(&renderer); return false; }
        output[(size_t)read_count] = '\0';
        if (strstr(output, "\033[?25l") == NULL || strstr(output, " q\033[?25h") != NULL) {
            tuicon_renderer_destroy(&cursor_renderer); tuicon_renderer_destroy(&renderer); return false;
        }
    }
    {
        static const uint8_t copied[] = { 0x00U, 0x41U, 0xffU };
        int output_fd[2];
        char output[64];
        ssize_t read_count;
        TuiconTerminal clipboard_terminal = {
            .output_fd = -1, .active = true
        };
        if (pipe(output_fd) != 0) {
            tuicon_renderer_destroy(&cursor_renderer);
            tuicon_renderer_destroy(&renderer);
            return false;
        }
        clipboard_terminal.output_fd = output_fd[1];
        if (!tuicon_terminal_copy_to_clipboard(
                &clipboard_terminal, copied, sizeof(copied))) {
            (void)close(output_fd[0]); (void)close(output_fd[1]);
            tuicon_renderer_destroy(&cursor_renderer);
            tuicon_renderer_destroy(&renderer);
            return false;
        }
        (void)close(output_fd[1]);
        read_count = read(output_fd[0], output, sizeof(output) - 1U);
        (void)close(output_fd[0]);
        if (read_count <= 0) {
            tuicon_renderer_destroy(&cursor_renderer);
            tuicon_renderer_destroy(&renderer);
            return false;
        }
        output[(size_t)read_count] = '\0';
        if (strcmp(output, "\033]52;c;AEH/\a") != 0) {
            tuicon_renderer_destroy(&cursor_renderer);
            tuicon_renderer_destroy(&renderer);
            return false;
        }
    }
    tuicon_renderer_destroy(&cursor_renderer);
    {
        static const uint8_t turkish[] = { 0xc5U, 0x9fU, 0xc4U, 0xb1U, 0xc4U, 0x9fU };
        if (tuicon_buffer_write(&serial.rx, turkish, sizeof(turkish)) != sizeof(turkish)) {
            tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
        }
    }
    tuicon_terminal_emulator_feed(&emulator, (const uint8_t *)"\xc5\x9f\xc4\xb1\xc4\x9f", 6U);
    tuicon_ui_render(&ui, &renderer, &serial, &emulator, tabs, sizeof(tabs) / sizeof(tabs[0]), 1U);
    {
        TuiconTabLabel variable_tabs[] = {
            {
                .title = "A", .connected = false, .dirty = false,
                .kind_marker = 'T'
            },
            {
                .title = "file_browser.h", .connected = false,
                .dirty = false, .kind_marker = 'T'
            },
            {
                .title =
                    "this_is_a_very_long_filename_that_must_be_shortened.hpp",
                .connected = false, .dirty = true, .kind_marker = 'T'
            }
        };
        TuiconRect long_tab;
        tuicon_ui_render_tabs(
            &ui, &renderer, variable_tabs,
            sizeof(variable_tabs) / sizeof(variable_tabs[0]), 2U);
        long_tab = ui.layout.tabs[2];
        if (ui.layout.tabs[0].width != 8 ||
            ui.layout.tabs[1].width != 21 ||
            long_tab.width != 32 ||
            renderer.current[
                (size_t)long_tab.y * 120U +
                (size_t)(long_tab.x + long_tab.width - 6)
            ].glyph != (uint32_t)'.' ||
            renderer.current[
                (size_t)long_tab.y * 120U +
                (size_t)(long_tab.x + long_tab.width - 5)
            ].glyph != (uint32_t)'.' ||
            renderer.current[
                (size_t)long_tab.y * 120U +
                (size_t)(long_tab.x + long_tab.width - 4)
            ].glyph != (uint32_t)'.' ||
            renderer.current[
                (size_t)long_tab.y * 120U +
                (size_t)(long_tab.x + long_tab.width - 2)
            ].glyph != (uint32_t)'x' ||
            renderer.current[
                (size_t)long_tab.y * 120U +
                (size_t)(long_tab.x + long_tab.width - 1)
            ].glyph != (uint32_t)']') {
            tuicon_terminal_emulator_destroy(&emulator);
            tuicon_renderer_destroy(&renderer);
            tuicon_serial_destroy(&serial);
            return false;
        }
        tuicon_ui_render_tabs(
            &ui, &renderer, tabs, sizeof(tabs) / sizeof(tabs[0]), 1U);
    }
    {
        TuiconTabLabel many_tabs[TUICON_UI_TAB_CAPACITY];
        char titles[TUICON_UI_TAB_CAPACITY][16];
        size_t tab_index;
        for (tab_index = 0U; tab_index < TUICON_UI_TAB_CAPACITY;
             tab_index++) {
            (void)snprintf(titles[tab_index], sizeof(titles[tab_index]),
                           "Text %zu", tab_index + 1U);
            many_tabs[tab_index] = (TuiconTabLabel){
                .title = titles[tab_index], .connected = false,
                .dirty = false, .kind_marker = 'T'
            };
        }
        tuicon_ui_render_tabs(
            &ui, &renderer, many_tabs, TUICON_UI_TAB_CAPACITY,
            TUICON_UI_TAB_CAPACITY - 1U);
        if (ui.layout.tabs[TUICON_UI_TAB_CAPACITY - 1U].width <= 0 ||
            renderer.current[
                (size_t)ui.layout.tabs[TUICON_UI_TAB_CAPACITY - 1U].y *
                120U +
                (size_t)ui.layout.tabs[TUICON_UI_TAB_CAPACITY - 1U].x
            ].background != 46U ||
            (renderer.current[
                (size_t)ui.layout.tabs[TUICON_UI_TAB_CAPACITY - 1U].y *
                120U +
                (size_t)ui.layout.tabs[TUICON_UI_TAB_CAPACITY - 1U].x
             ].attributes & TUICON_ATTR_BOLD) == 0U) {
            tuicon_terminal_emulator_destroy(&emulator);
            tuicon_renderer_destroy(&renderer);
            tuicon_serial_destroy(&serial);
            return false;
        }
        tuicon_ui_render_tabs(
            &ui, &renderer, tabs, sizeof(tabs) / sizeof(tabs[0]), 1U);
    }
    if (!renderer.cursor_visible || renderer.cursor_style != TUICON_CURSOR_BLOCK) {
        tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    if (renderer.current[(size_t)(ui.layout.terminal.y + 2) * 120U + (size_t)(ui.layout.terminal.x + 5)].glyph != 0x2588U ||
        renderer.current[(size_t)(ui.layout.terminal.y + 2) * 120U + (size_t)(ui.layout.terminal.x + 5)].foreground != 97U) {
        tuicon_terminal_emulator_destroy(&emulator); tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    if (ui.layout.tabs[1].width <= 0 || ui.layout.terminal.y != 2) { tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false; }
    if (renderer.current[(size_t)ui.layout.tabs[1].y * 120U + (size_t)ui.layout.tabs[1].x + 4U].glyph != 'D' ||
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
    ui.selection_active = true; ui.selection_moved = true;
    ui.selection_anchor_x = ui.layout.terminal.x + 2; ui.selection_anchor_y = ui.layout.terminal.y + 2;
    ui.selection_mouse_x = ui.layout.terminal.x + 4; ui.selection_mouse_y = ui.layout.terminal.y + 2;
    tuicon_ui_render(&ui, &renderer, &serial, &emulator, tabs, sizeof(tabs) / sizeof(tabs[0]), 1U);
    if ((renderer.current[(size_t)(ui.layout.terminal.y + 2) * 120U + (size_t)(ui.layout.terminal.x + 2)].attributes & TUICON_ATTR_REVERSE) == 0U ||
        (renderer.current[(size_t)(ui.layout.terminal.y + 2) * 120U + (size_t)(ui.layout.terminal.x + 4)].attributes & TUICON_ATTR_REVERSE) == 0U) {
        tuicon_terminal_emulator_destroy(&emulator); tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    ui.selection_active = false;
    ui.selection_moved = false;
    ui.hex_open = true; ui.hex_editor_length = 2U; ui.hex_editor[0] = '0'; ui.hex_editor[1] = '1'; ui.hex_editor[2] = '\0';
    ui.cursor_style = TUICON_CURSOR_UNDERLINE;
    tuicon_ui_render(&ui, &renderer, &serial, &emulator, tabs, sizeof(tabs) / sizeof(tabs[0]), 1U);
    if (!renderer.cursor_visible || renderer.cursor_style != TUICON_CURSOR_UNDERLINE) {
        tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    if ((renderer.current[(size_t)(ui.layout.custom_baud_popup.y + 4) * 120U +
                          (size_t)(ui.layout.custom_baud_popup.x + 2 + 5 + 2)].attributes & TUICON_ATTR_UNDERLINE) == 0U) {
        tuicon_terminal_emulator_destroy(&emulator); tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    if (renderer.current[(size_t)(ui.layout.custom_baud_popup.y + 4) * 120U +
                         (size_t)(ui.layout.custom_baud_popup.x + 2 + 5 + 2)].glyph != ' ') {
        tuicon_terminal_emulator_destroy(&emulator); tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    ui.hex_open = false;
    event = (TuiconInputEvent){
        .type = TUICON_INPUT_MOUSE, .mouse_wheel = true,
        .mouse_button = 0, .mouse_x = ui.layout.tab_bar.x,
        .mouse_y = ui.layout.tab_bar.y
    };
    if (tuicon_ui_input_action_for_terminal(&ui, &emulator, &event) !=
        ACTION_SWITCH_TAB_PREVIOUS) {
        tuicon_terminal_emulator_destroy(&emulator);
        tuicon_renderer_destroy(&renderer);
        tuicon_serial_destroy(&serial);
        return false;
    }
    event.mouse_button = 1;
    if (tuicon_ui_input_action_for_terminal(&ui, &emulator, &event) !=
        ACTION_SWITCH_TAB_NEXT) {
        tuicon_terminal_emulator_destroy(&emulator);
        tuicon_renderer_destroy(&renderer);
        tuicon_serial_destroy(&serial);
        return false;
    }
    event.type = TUICON_INPUT_MOUSE; event.mouse_pressed = true;
    event.mouse_wheel = false;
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
    if (tuicon_ui_input_action(&ui, &event) != ACTION_NEW_TAB_MENU) { tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false; }
    ui.new_tab_menu_open = true;
    event.type = TUICON_INPUT_KEY; event.key = TUICON_KEY_PRINTABLE; event.byte = 't';
    if (tuicon_ui_input_action(&ui, &event) != ACTION_NEW_TEXT_TAB ||
        ui.new_tab_menu_open) {
        tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial); return false;
    }
    event = (TuiconInputEvent){ 0 };
    event.type = TUICON_INPUT_KEY; event.key = TUICON_KEY_PRINTABLE; event.byte = 'x';
    if (tuicon_ui_input_action(&ui, &event) != ACTION_TERMINAL_INPUT || ui.terminal_input_length != 1U || ui.terminal_input[0] != 'x') return false;
    emulator.application_cursor_keys = true;
    event.key = TUICON_KEY_UP;
    if (tuicon_ui_input_action_for_terminal(&ui, &emulator, &event) != ACTION_TERMINAL_INPUT ||
        ui.terminal_input_length != 3U || memcmp(ui.terminal_input, "\033OA", 3U) != 0) return false;
    emulator.application_cursor_keys = false;
    event.key = TUICON_KEY_F1;
    if (tuicon_ui_input_action_for_terminal(&ui, &emulator, &event) != ACTION_SHOW_HELP) return false;
    event.key = TUICON_KEY_F3;
    if (tuicon_ui_input_action_for_terminal(&ui, &emulator, &event) != ACTION_TOGGLE_SETTINGS) return false;
    event.key = TUICON_KEY_F10;
    if (tuicon_ui_input_action_for_terminal(&ui, &emulator, &event) != ACTION_TERMINAL_INPUT ||
        ui.terminal_input_length != 5U || memcmp(ui.terminal_input, "\033[21~", 5U) != 0) return false;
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
    ui.terminal_input_length = 0U;
    event.control = 14;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_NEW_TEXT_TAB ||
        ui.terminal_input_length != 0U) {
        return false;
    }
    event.control = 23;
    if (tuicon_ui_input_action(&ui, &event) != ACTION_CLOSE_TAB_REQUEST) return false;
    {
        uint8_t history[8192];
        size_t visible;
        int top_x = ui.layout.terminal.x + 2;
        int top_y = ui.layout.terminal.y + 2;
        memset(history, 'x', sizeof(history));
        memcpy(history, "HISTORY\n", 8U);
        tuicon_buffer_clear(&serial.rx);
        if (tuicon_buffer_write(&serial.rx, history, sizeof(history)) !=
            sizeof(history)) {
            tuicon_terminal_emulator_destroy(&emulator);
            tuicon_renderer_destroy(&renderer);
            tuicon_serial_destroy(&serial);
            return false;
        }
        tuicon_terminal_emulator_reset(&emulator);
        tuicon_terminal_emulator_feed(
            &emulator, (const uint8_t *)"LIVE", 4U);
        ui.scroll_offset = 0U;
        ui.selection_active = false;
        ui.selection_dragging = false;
        ui.selection_moved = false;
        tuicon_ui_render(
            &ui, &renderer, &serial, &emulator, tabs,
            sizeof(tabs) / sizeof(tabs[0]), 1U);
        if (renderer.current[(size_t)top_y * 120U + (size_t)top_x].glyph !=
            (uint32_t)'L') {
            tuicon_terminal_emulator_destroy(&emulator);
            tuicon_renderer_destroy(&renderer);
            tuicon_serial_destroy(&serial);
            return false;
        }
        visible = (size_t)(ui.layout.terminal.width - 3) *
                  (size_t)(ui.layout.terminal.height - 3);
        if (visible > 4096U) visible = 4096U;
        if (visible >= sizeof(history)) {
            tuicon_terminal_emulator_destroy(&emulator);
            tuicon_renderer_destroy(&renderer);
            tuicon_serial_destroy(&serial);
            return false;
        }
        ui.scroll_offset = sizeof(history) - visible;
        tuicon_ui_render(
            &ui, &renderer, &serial, &emulator, tabs,
            sizeof(tabs) / sizeof(tabs[0]), 1U);
        if (renderer.current[(size_t)top_y * 120U + (size_t)top_x].glyph !=
                (uint32_t)'H' || renderer.cursor_visible) {
            tuicon_terminal_emulator_destroy(&emulator);
            tuicon_renderer_destroy(&renderer);
            tuicon_serial_destroy(&serial);
            return false;
        }
    }
    tuicon_terminal_emulator_destroy(&emulator); tuicon_renderer_destroy(&renderer); tuicon_serial_destroy(&serial);
    return true;
}
