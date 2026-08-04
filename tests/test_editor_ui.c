#include "tuicon/editor_ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

bool test_editor_ui(void);

#define TUICON_TEST_EDITOR_UI_CHECK(condition) \
    do { \
        if (!(condition)) { \
            (void)fprintf(stderr, "editor UI assertion failed at line %d\n", \
                          __LINE__); \
            goto done; \
        } \
    } while (0)

static const TuiconCell *test_editor_ui_cell(const TuiconRenderer *renderer,
                                             int x, int y) {
    if (renderer == NULL || x < 0 || y < 0 ||
        x >= renderer->columns || y >= renderer->rows) return NULL;
    return &renderer->current[(size_t)y * (size_t)renderer->columns +
                              (size_t)x];
}

static bool test_editor_ui_contains(const TuiconRenderer *renderer,
                                    const char *text) {
    size_t length = strlen(text);
    int x, y;
    if (length == 0U) return true;
    for (y = 0; y < renderer->rows; y++) {
        for (x = 0; x < renderer->columns; x++) {
            size_t index;
            if ((size_t)(renderer->columns - x) < length) break;
            for (index = 0U; index < length; index++) {
                const TuiconCell *cell = test_editor_ui_cell(
                    renderer, x + (int)index, y);
                if (cell == NULL ||
                    cell->glyph != (uint32_t)(uint8_t)text[index]) {
                    break;
                }
            }
            if (index == length) return true;
        }
    }
    return false;
}

static bool test_editor_ui_text_at(const TuiconRenderer *renderer,
                                   int x, int y, const char *text) {
    size_t index, length = strlen(text);
    for (index = 0U; index < length; index++) {
        const TuiconCell *cell = test_editor_ui_cell(
            renderer, x + (int)index, y);
        if (cell == NULL ||
            cell->glyph != (uint32_t)(uint8_t)text[index]) return false;
    }
    return true;
}

bool test_editor_ui(void) {
    static const uint8_t source[] =
        "int value = 1;\n"
        "wide: \xe4\xbd\xa0 e\xcc\x81\n";
    static const uint8_t wrap_source[] =
        "012345678901234567890123456789012345678901234567890123456789"
        "01234567890123456789";
    static const uint8_t scroll_source[] =
        "line 01\nline 02\nline 03\nline 04\nline 05\n"
        "line 06\nline 07\nline 08\nline 09\nline 10\n"
        "line 11\nline 12\nline 13\nline 14\nline 15\n"
        "line 16\nline 17\nline 18\nline 19\nline 20\n"
        "line 21\nline 22\nline 23\nline 24\nline 25\n";
    static const uint8_t binary[] = { 0x00U, 0x41U, 0xffU, 0x7fU };
    TuiconTabLabel tab = {
        .title = "document.c", .connected = false, .dirty = false,
        .kind_marker = 'T'
    };
    TuiconRenderer renderer = { 0 };
    TuiconEditor editor;
    TuiconUi ui;
    const TuiconCell *cell;
    int left, top;
    size_t underline_count = 0U, index;
    TuiconInputEvent event = { 0 };
    bool ok = false;
    tuicon_ui_init(&ui);
    tuicon_editor_init(&editor, TUICON_EDITOR_TEXT);
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_renderer_resize(&renderer, 120, 40) &&
        tuicon_editor_new_text(&editor, source, sizeof(source) - 1U, false));
    tuicon_syntax_builtin_c(&editor.syntax);
    editor.syntax_enabled = true;
    editor.anchor = 0U; editor.cursor = 3U; editor.selection_active = true;
    ui.cursor_style = TUICON_CURSOR_BLOCK;
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    left = ui.layout.terminal.x + 5;
    top = ui.layout.terminal.y + 2;
    cell = test_editor_ui_cell(&renderer, ui.layout.terminal.x + 2, top);
    TUICON_TEST_EDITOR_UI_CHECK(cell != NULL && cell->glyph == (uint32_t)'1');
    cell = test_editor_ui_cell(&renderer, left, top);
    TUICON_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->utf8_length == 1U &&
        cell->utf8[0] == (uint8_t)'i' &&
        cell->foreground == 96U &&
        (cell->attributes & (TUICON_ATTR_REVERSE | TUICON_ATTR_UNDERLINE)) ==
        (TUICON_ATTR_REVERSE | TUICON_ATTR_UNDERLINE));
    cell = test_editor_ui_cell(&renderer, left + 3, top);
    TUICON_TEST_EDITOR_UI_CHECK(
        renderer.cursor_visible && renderer.cursor_style == TUICON_CURSOR_BLOCK &&
        renderer.cursor_x == left + 3 && renderer.cursor_y == top &&
        cell != NULL && cell->glyph == 0x2588U);

    tuicon_editor_clear_selection(&editor);
    editor.cursor = 21U;
    ui.cursor_style = TUICON_CURSOR_UNDERLINE;
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    cell = test_editor_ui_cell(&renderer, left + 6, top + 1);
    TUICON_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->utf8_length == 3U && cell->display_width == 2U &&
        (cell->attributes & TUICON_ATTR_UNDERLINE) != 0U);
    cell = test_editor_ui_cell(&renderer, left + 7, top + 1);
    TUICON_TEST_EDITOR_UI_CHECK(cell != NULL && cell->display_width == 0U);
    cell = test_editor_ui_cell(&renderer, left + 9, top + 1);
    TUICON_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->utf8_length == 3U && cell->display_width == 1U);
    for (index = 0U; index < renderer.cell_count; index++) {
        if ((renderer.current[index].attributes & TUICON_ATTR_UNDERLINE) != 0U) {
            underline_count++;
        }
    }
    TUICON_TEST_EDITOR_UI_CHECK(underline_count == 1U);

    editor.line_numbers = false;
    editor.cursor = 0U;
    ui.cursor_style = TUICON_CURSOR_BLOCK;
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    left = ui.layout.terminal.x + 2;
    cell = test_editor_ui_cell(&renderer, left, top);
    TUICON_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->utf8_length == 1U &&
        cell->utf8[0] == (uint8_t)'i' &&
        (cell->attributes & TUICON_ATTR_REVERSE) != 0U);

    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_renderer_resize(&renderer, 32, 16) &&
        tuicon_editor_new_text(
            &editor, wrap_source, sizeof(wrap_source) - 1U, false));
    editor.line_numbers = false;
    editor.wrap_text = true;
    editor.cursor = editor.document.length;
    editor.anchor = editor.cursor;
    editor.scroll_column = 10U;
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    left = ui.layout.terminal.x + 2;
    top = ui.layout.terminal.y + 2;
    cell = test_editor_ui_cell(&renderer, left, top + 1);
    TUICON_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->utf8_length == 1U &&
        cell->utf8[0] == (uint8_t)'6' && editor.scroll_column == 0U &&
        renderer.cursor_visible && renderer.cursor_y > top);
    TUICON_TEST_EDITOR_UI_CHECK(tuicon_renderer_resize(&renderer, 120, 40));

    tuicon_document_destroy(&editor.document);
    tuicon_document_init(&editor.document, 1024U, 1024U);
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_document_set(&editor.document, binary, sizeof(binary)));
    editor.kind = TUICON_EDITOR_HEX;
    editor.anchor = 0U; editor.cursor = 2U; editor.selection_active = true;
    editor.hex_ascii_focus = false; editor.hex_high_nibble = true;
    tab.kind_marker = 'H';
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    left = ui.layout.terminal.x + 12;
    top = ui.layout.terminal.y + 2;
    cell = test_editor_ui_cell(&renderer, left, top);
    TUICON_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->glyph == (uint32_t)'0' &&
        (cell->attributes & TUICON_ATTR_REVERSE) != 0U &&
        renderer.cursor_x == left + 6 && renderer.cursor_y == top);

    event = (TuiconInputEvent){
        .type = TUICON_INPUT_MOUSE, .mouse_wheel = true,
        .mouse_button = 0, .mouse_x = ui.layout.tab_bar.x,
        .mouse_y = ui.layout.tab_bar.y
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_SWITCH_TAB_PREVIOUS);
    event.mouse_button = 1;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_SWITCH_TAB_NEXT);

    editor.kind = TUICON_EDITOR_TEXT;
    event = (TuiconInputEvent){
        .type = TUICON_INPUT_KEY, .key = TUICON_KEY_CONTROL,
        .control = 6
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_FIND);
    event = (TuiconInputEvent){
        .type = TUICON_INPUT_KEY, .key = TUICON_KEY_F10
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_SETTINGS);

    editor.modal = TUICON_EDITOR_MODAL_SETTINGS;
    editor.modal_field = 0U;
    event.key = TUICON_KEY_DOWN;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_NONE && editor.modal_field == 1U);
    event.key = TUICON_KEY_ENTER;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_TOGGLE_AUTO_INDENT);
    editor.modal_field = 3U;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_TOGGLE_WRAP);
    editor.modal_field = 4U;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_TOGGLE_FOLDING);
    editor.modal_field = 6U;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_LOAD_SYNTAX_DEFINITION);
    editor.modal_field = 7U;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_LOAD_SYNTAX_PLUGIN);
    editor.modal = TUICON_EDITOR_MODAL_PLUGIN_TRUST;
    event = (TuiconInputEvent){
        .type = TUICON_INPUT_KEY, .key = TUICON_KEY_PRINTABLE,
        .byte = (uint8_t)'o'
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_PLUGIN_TRUST_ONCE);
    event.byte = (uint8_t)'a';
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_PLUGIN_TRUST_ALWAYS);
    event.key = TUICON_KEY_ESCAPE;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_PLUGIN_CANCEL);

    editor.modal = TUICON_EDITOR_MODAL_SETTINGS;
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(&renderer, "Text folding:") &&
        test_editor_ui_contains(&renderer, "[ Cancel ]"));
    event = (TuiconInputEvent){
        .type = TUICON_INPUT_MOUSE, .mouse_pressed = true,
        .mouse_x = renderer.columns / 8 + renderer.columns * 3 / 4 - 12,
        .mouse_y = renderer.rows / 6 + renderer.rows * 2 / 3 - 2
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) == ACTION_NONE &&
        editor.modal == TUICON_EDITOR_MODAL_NONE);

    ui.help_open = true;
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(&renderer, "Ctrl+F find") &&
        test_editor_ui_contains(&renderer, "F10 settings") &&
        test_editor_ui_contains(
            &renderer, "Wheel inspects independently") &&
        test_editor_ui_contains(
            &renderer, "native .so plugins run arbitrary code"));
    ui.help_open = false;

    editor.kind = TUICON_EDITOR_TEXT;
    editor.mouse_selecting = true;
    editor.scroll_line = 1U;
    editor.scroll_column = 1U;
    event = (TuiconInputEvent){
        .type = TUICON_INPUT_MOUSE, .mouse_pressed = true,
        .mouse_motion = true, .mouse_x = ui.layout.terminal.x,
        .mouse_y = ui.layout.terminal.y
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_SET_CURSOR &&
        editor.scroll_line == 0U && editor.scroll_column == 0U);

    editor.mouse_selecting = false;
    TUICON_TEST_EDITOR_UI_CHECK(tuicon_renderer_resize(&renderer, 80, 24));
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(&renderer, "[F10 Setup]") &&
        test_editor_ui_contains(&renderer, "[F1 Help]") &&
        ui.layout.editor_top_open.width == 9 &&
        ui.layout.editor_top_save_as.width == 11 &&
        ui.layout.editor_top_find.width == 9 &&
        ui.layout.editor_top_lines.width == 10 &&
        ui.layout.editor_top_lint.width == 9 &&
        ui.layout.editor_top_settings.width == 11 &&
        ui.layout.editor_top_help.width == 9 &&
        ui.layout.editor_top_help.x + ui.layout.editor_top_help.width <=
        renderer.columns);
    ui.help_open = true;
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(
            &renderer, "Ctrl+G line/offset") &&
        test_editor_ui_contains(
            &renderer, "native .so plugins run arbitrary code"));
    ui.help_open = false;
    event = (TuiconInputEvent){
        .type = TUICON_INPUT_MOUSE, .mouse_pressed = true,
        .mouse_x = ui.layout.editor_top_settings.x, .mouse_y = 1
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_SETTINGS);
    event.mouse_x = ui.layout.editor_top_help.x;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_SHOW_HELP);

    TUICON_TEST_EDITOR_UI_CHECK(tuicon_renderer_resize(&renderer, 50, 24));
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(&renderer, "[F2 Open]") &&
        test_editor_ui_contains(&renderer, "[F3 SaveAs]") &&
        test_editor_ui_contains(&renderer, "[F4 Find]") &&
        test_editor_ui_contains(&renderer, "[F5 Lines]") &&
        !test_editor_ui_contains(&renderer, "[F6") &&
        ui.layout.editor_top_lines.width == 10 &&
        ui.layout.editor_top_lint.width == 0);

    TUICON_TEST_EDITOR_UI_CHECK(tuicon_renderer_resize(&renderer, 32, 24));
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(&renderer, "[F2 Open]") &&
        test_editor_ui_contains(&renderer, "[F3 SaveAs]") &&
        test_editor_ui_contains(&renderer, "[F4 Find]") &&
        !test_editor_ui_contains(&renderer, "[F5") &&
        ui.layout.editor_top_find.width == 9 &&
        ui.layout.editor_top_lines.width == 0);

    TUICON_TEST_EDITOR_UI_CHECK(tuicon_renderer_resize(&renderer, 31, 9));
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(!renderer.cursor_visible);
    event.type = TUICON_INPUT_KEY; event.key = TUICON_KEY_CONTROL;
    event.control = 19;
    event.modifiers = TUICON_MODIFIER_CTRL | TUICON_MODIFIER_SHIFT;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_SAVE_AS);

    editor.modal = TUICON_EDITOR_MODAL_FIND;
    editor.input[0] = (char)0x65;
    editor.input[1] = (char)0xcc;
    editor.input[2] = (char)0x81;
    editor.input[3] = (char)0x61;
    editor.input[4] = '\0';
    editor.input_length = 4U;
    editor.input_cursor = 4U;
    event = (TuiconInputEvent){
        .type = TUICON_INPUT_KEY, .key = TUICON_KEY_LEFT
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) == ACTION_NONE &&
        editor.input_cursor == 3U);
    event.key = TUICON_KEY_BACKSPACE;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) == ACTION_NONE &&
        editor.input_length == 1U && editor.input_cursor == 0U &&
        editor.input[0] == 'a');

    editor.input[0] = (char)0xe4;
    editor.input[1] = (char)0xbd;
    editor.input[2] = (char)0xa0;
    editor.input[3] = (char)0x65;
    editor.input[4] = (char)0xcc;
    editor.input[5] = (char)0x81;
    editor.input[6] = '\0';
    editor.input_length = 6U;
    editor.input_cursor = 6U;
    TUICON_TEST_EDITOR_UI_CHECK(tuicon_renderer_resize(&renderer, 120, 40));
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        renderer.cursor_visible &&
        renderer.cursor_x == renderer.columns / 6 + 2 + 2 + 3 &&
        test_editor_ui_text_at(
            &renderer, renderer.columns / 6 + 2,
            renderer.rows / 4 + renderer.rows / 2 - 2, "[ Apply ]") &&
        test_editor_ui_text_at(
            &renderer, renderer.columns / 6 + 12,
            renderer.rows / 4 + renderer.rows / 2 - 2,
            "Enter: apply  Esc: cancel") &&
        test_editor_ui_text_at(
            &renderer,
            renderer.columns / 6 + renderer.columns * 2 / 3 - 12,
            renderer.rows / 4 + renderer.rows / 2 - 2, "[ Cancel ]"));

    editor.modal = TUICON_EDITOR_MODAL_REPLACE;
    editor.modal_field = 0U;
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        test_editor_ui_text_at(
            &renderer, renderer.columns / 6 + 2,
            renderer.rows / 4 + renderer.rows / 2 - 2, "[ Replace ]") &&
        test_editor_ui_text_at(
            &renderer, renderer.columns / 6 + 14,
            renderer.rows / 4 + renderer.rows / 2 - 2, "[ All ]") &&
        test_editor_ui_text_at(
            &renderer, renderer.columns / 6 + 22,
            renderer.rows / 4 + renderer.rows / 2 - 2,
            "Tab: field  Enter: replace  Ctrl+A: all") &&
        test_editor_ui_text_at(
            &renderer,
            renderer.columns / 6 + renderer.columns * 2 / 3 - 12,
            renderer.rows / 4 + renderer.rows / 2 - 2, "[ Cancel ]"));

    editor.modal = TUICON_EDITOR_MODAL_NONE;
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_renderer_resize(&renderer, 80, 24) &&
        tuicon_editor_new_text(
            &editor, scroll_source, sizeof(scroll_source) - 1U, false));
    editor.cursor = 0U;
    editor.anchor = 0U;
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    event = (TuiconInputEvent){
        .type = TUICON_INPUT_MOUSE,
        .mouse_wheel = true,
        .mouse_button = 1,
        .mouse_x = ui.layout.terminal.x + 2,
        .mouse_y = ui.layout.terminal.y + 3
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) == ACTION_NONE &&
        editor.viewport_detached && editor.scroll_line == 3U &&
        editor.cursor == 0U);
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        editor.scroll_line == 3U && editor.cursor == 0U &&
        !renderer.cursor_visible);

    event = (TuiconInputEvent){
        .type = TUICON_INPUT_KEY, .key = TUICON_KEY_DOWN
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_MOVE && !editor.viewport_detached);
    tuicon_editor_move(
        &editor, (TuiconEditorMove)editor.pending_target_end,
        editor.pending_extend_selection);
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        editor.scroll_line == 1U && renderer.cursor_visible);

    event = (TuiconInputEvent){
        .type = TUICON_INPUT_MOUSE,
        .mouse_wheel = true,
        .mouse_button = 1,
        .mouse_x = ui.layout.terminal.x + 2,
        .mouse_y = ui.layout.terminal.y + 3
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) == ACTION_NONE &&
        editor.viewport_detached);
    event = (TuiconInputEvent){
        .type = TUICON_INPUT_KEY, .key = TUICON_KEY_PRINTABLE,
        .byte = (uint8_t)'X'
    };
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_INPUT && !editor.viewport_detached);
    TUICON_TEST_EDITOR_UI_CHECK(
        tuicon_editor_input_byte(&editor, editor.pending_input[0]));
    tuicon_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TUICON_TEST_EDITOR_UI_CHECK(
        editor.scroll_line == 1U && renderer.cursor_visible);

    ok = true;
done:
    tuicon_renderer_destroy(&renderer);
    tuicon_editor_destroy(&editor);
    return ok;
}
