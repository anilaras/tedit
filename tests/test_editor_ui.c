#include "tedit/editor_ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

bool test_editor_ui(void);

#define TEDIT_TEST_EDITOR_UI_CHECK(condition) \
    do { \
        if (!(condition)) { \
            (void)fprintf(stderr, "editor UI assertion failed at line %d\n", \
                          __LINE__); \
            goto done; \
        } \
    } while (0)

static const TeditCell *test_editor_ui_cell(const TeditRenderer *renderer,
                                             int x, int y) {
    if (renderer == NULL || x < 0 || y < 0 ||
        x >= renderer->columns || y >= renderer->rows) return NULL;
    return &renderer->current[(size_t)y * (size_t)renderer->columns +
                              (size_t)x];
}

static bool test_editor_ui_contains(const TeditRenderer *renderer,
                                    const char *text) {
    size_t length = strlen(text);
    int x, y;
    if (length == 0U) return true;
    for (y = 0; y < renderer->rows; y++) {
        for (x = 0; x < renderer->columns; x++) {
            size_t index;
            if ((size_t)(renderer->columns - x) < length) break;
            for (index = 0U; index < length; index++) {
                const TeditCell *cell = test_editor_ui_cell(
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

static bool test_editor_ui_text_at(const TeditRenderer *renderer,
                                   int x, int y, const char *text) {
    size_t index, length = strlen(text);
    for (index = 0U; index < length; index++) {
        const TeditCell *cell = test_editor_ui_cell(
            renderer, x + (int)index, y);
        if (cell == NULL ||
            cell->glyph != (uint32_t)(uint8_t)text[index]) return false;
    }
    return true;
}

static TeditAction test_editor_ui_key(TeditUi *ui, TeditEditor *editor,
                                      TeditKey key, uint8_t byte) {
    TeditInputEvent event = {
        .type = TEDIT_INPUT_KEY, .key = key, .byte = byte
    };
    return tedit_editor_ui_input_action(ui, editor, &event);
}

/*
 * Dialogs that belong to a save started by closing a tab or quitting must
 * cancel that close when dismissed, and the tab bar must not switch tabs
 * underneath them.  The conflict dialog's Enter must not destroy data.
 */
static bool test_editor_ui_dialogs(void) {
    TeditRenderer renderer = { 0 };
    TeditEditor editor;
    TeditUi ui;
    TeditTabLabel tab = { .title = "a.txt", .kind_marker = 'T' };
    TeditInputEvent wheel;
    bool ok = false;
    tedit_ui_init(&ui);
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    TEDIT_TEST_EDITOR_UI_CHECK(tedit_renderer_resize(&renderer, 120, 40));
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    wheel = (TeditInputEvent){
        .type = TEDIT_INPUT_MOUSE, .mouse_wheel = true, .mouse_button = 1,
        .mouse_x = ui.layout.tab_bar.x, .mouse_y = ui.layout.tab_bar.y
    };
    editor.modal = TEDIT_EDITOR_MODAL_CLOSE_DIRTY;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &wheel) == ACTION_NONE &&
        editor.modal == TEDIT_EDITOR_MODAL_CLOSE_DIRTY);
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_key(&ui, &editor, TEDIT_KEY_ESCAPE, 0U) ==
        ACTION_CLOSE_TAB_CANCEL);

    editor.modal = TEDIT_EDITOR_MODAL_FILE_CONFLICT;
    editor.has_pending_file = true;
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_key(&ui, &editor, TEDIT_KEY_ENTER, 0U) ==
        ACTION_EDITOR_SAVE_AS &&
        test_editor_ui_key(&ui, &editor, TEDIT_KEY_PRINTABLE, 'o') ==
        ACTION_EDITOR_OVERWRITE &&
        test_editor_ui_key(&ui, &editor, TEDIT_KEY_PRINTABLE, 'r') ==
        ACTION_EDITOR_RELOAD);
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_key(&ui, &editor, TEDIT_KEY_ESCAPE, 0U) ==
        ACTION_CLOSE_TAB_CANCEL &&
        editor.modal == TEDIT_EDITOR_MODAL_NONE && !editor.has_pending_file);

    editor.modal = TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR;
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_key(&ui, &editor, TEDIT_KEY_ESCAPE, 0U) ==
        ACTION_CLOSE_TAB_CANCEL && editor.modal == TEDIT_EDITOR_MODAL_NONE);

    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &wheel) ==
        ACTION_SWITCH_TAB_NEXT);
    ok = true;
done:
    tedit_renderer_destroy(&renderer);
    tedit_editor_destroy(&editor);
    return ok;
}

/* Like test_editor_ui_text_at, but also accepts text stored as UTF-8. */
static bool test_editor_ui_chars_at(const TeditRenderer *renderer,
                                    int x, int y, const char *text) {
    size_t index, length = strlen(text);
    for (index = 0U; index < length; index++) {
        const TeditCell *cell = test_editor_ui_cell(renderer, x + (int)index, y);
        uint8_t wanted = (uint8_t)text[index];
        if (cell == NULL ||
            (cell->utf8_length == 0U ? cell->glyph != (uint32_t)wanted :
             cell->utf8_length != 1U || cell->utf8[0] != wanted)) return false;
    }
    return true;
}

static bool test_editor_ui_cell_is_safe(const TeditCell *cell) {
    size_t index;
    if (cell->utf8_length == 0U) {
        return cell->glyph == 0U ||
               (cell->glyph >= 0x20U && cell->glyph != 0x7fU &&
                (cell->glyph < 0x80U || cell->glyph > 0x9fU));
    }
    for (index = 0U; index < cell->utf8_length; index++) {
        uint8_t byte = cell->utf8[index];
        if (byte < 0x20U || byte == 0x7fU) return false;
        if (byte == 0xc2U && index + 1U < cell->utf8_length &&
            cell->utf8[index + 1U] >= 0x80U && cell->utf8[index + 1U] <= 0x9fU) return false;
    }
    return true;
}

/*
 * Control characters from file text are drawn as visible placeholders with
 * their real width, and a horizontally scrolled line draws only the visible
 * part of a tab or wide character at the left edge.
 */
static bool test_editor_ui_controls_and_scroll(void) {
    static const uint8_t hostile[] = "a\x1b]0;X\x07" "b\xc2\x9b" "c\x7f";
    static const uint8_t scrolled[] = "\tX\n\xe4\xbd\xa0Y";
    TeditRenderer renderer = { 0 };
    TeditEditor editor;
    TeditUi ui;
    TeditTabLabel tab = { .title = "a.txt", .kind_marker = 'T' };
    TeditInputEvent click;
    const TeditCell *cell;
    size_t index;
    int left, top;
    bool ok = false;
    tedit_ui_init(&ui);
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_renderer_resize(&renderer, 80, 24) &&
        tedit_editor_new_text(&editor, hostile, sizeof(hostile) - 1U, false));
    editor.line_numbers = false;
    editor.cursor = editor.anchor = 7U;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    left = ui.layout.terminal.x + 2;
    top = ui.layout.terminal.y + 2;
    for (index = 0U; index < renderer.cell_count; index++) {
        TEDIT_TEST_EDITOR_UI_CHECK(test_editor_ui_cell_is_safe(&renderer.current[index]));
    }
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_chars_at(&renderer, left, top, "a^[]0;X^Gb<9b>c^?") &&
        renderer.cursor_x == left + 9 && renderer.cursor_y == top &&
        tedit_editor_line_visual_column(&editor, 0U, 7U) == 9U &&
        tedit_editor_offset_for_column(&editor, 0U, 2U) == 1U &&
        tedit_editor_offset_for_column(&editor, 0U, 11U) == 8U);

    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_new_text(&editor, scrolled, sizeof(scrolled) - 1U, false));
    editor.wrap_text = false;
    editor.line_numbers = false;
    editor.cursor = editor.anchor = 1U;
    editor.scroll_column = 2U;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    cell = test_editor_ui_cell(&renderer, left, top + 1);
    TEDIT_TEST_EDITOR_UI_CHECK(
        editor.scroll_column == 2U &&
        test_editor_ui_chars_at(&renderer, left, top, "  X") &&
        renderer.cursor_x == left + 2 && cell != NULL &&
        test_editor_ui_chars_at(&renderer, left, top + 1, "Y"));
    editor.scroll_column = 1U;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_chars_at(&renderer, left, top, "   X") &&
        test_editor_ui_chars_at(&renderer, left, top + 1, "<Y"));
    click = (TeditInputEvent){
        .type = TEDIT_INPUT_MOUSE, .mouse_pressed = true,
        .mouse_x = left + 1, .mouse_y = top + 1
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &click) == ACTION_EDITOR_SET_CURSOR &&
        editor.pending_target == 6U);
    click.mouse_x = left;
    editor.click_count = 0U; editor.last_click_x = -1;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &click) == ACTION_EDITOR_SET_CURSOR &&
        editor.pending_target == 3U);
    ok = true;
done:
    tedit_renderer_destroy(&renderer);
    tedit_editor_destroy(&editor);
    return ok;
}

static bool test_editor_ui_main(void) {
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
    TeditTabLabel tab = {
        .title = "document.c", .connected = false, .dirty = false,
        .kind_marker = 'T'
    };
    TeditRenderer renderer = { 0 };
    TeditEditor editor;
    TeditUi ui;
    const TeditCell *cell;
    int left, top;
    size_t underline_count = 0U, index;
    TeditInputEvent event = { 0 };
    bool ok = false;
    tedit_ui_init(&ui);
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_renderer_resize(&renderer, 120, 40) &&
        tedit_editor_new_text(&editor, source, sizeof(source) - 1U, false));
    tedit_syntax_builtin_c(&editor.syntax);
    editor.syntax_enabled = true;
    editor.anchor = 0U; editor.cursor = 3U; editor.selection_active = true;
    ui.cursor_style = TEDIT_CURSOR_BLOCK;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    left = ui.layout.terminal.x + 5;
    top = ui.layout.terminal.y + 2;
    cell = test_editor_ui_cell(&renderer, ui.layout.terminal.x + 2, top);
    TEDIT_TEST_EDITOR_UI_CHECK(cell != NULL && cell->glyph == (uint32_t)'1');
    cell = test_editor_ui_cell(&renderer, left, top);
    TEDIT_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->utf8_length == 1U &&
        cell->utf8[0] == (uint8_t)'i' &&
        cell->foreground == 96U &&
        (cell->attributes & (TEDIT_ATTR_REVERSE | TEDIT_ATTR_UNDERLINE)) ==
        (TEDIT_ATTR_REVERSE | TEDIT_ATTR_UNDERLINE));
    cell = test_editor_ui_cell(&renderer, left + 3, top);
    TEDIT_TEST_EDITOR_UI_CHECK(
        renderer.cursor_visible && renderer.cursor_style == TEDIT_CURSOR_BLOCK &&
        renderer.cursor_x == left + 3 && renderer.cursor_y == top &&
        cell != NULL && cell->glyph == 0x2588U);

    tedit_editor_clear_selection(&editor);
    editor.cursor = 21U;
    ui.cursor_style = TEDIT_CURSOR_UNDERLINE;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    cell = test_editor_ui_cell(&renderer, left + 6, top + 1);
    TEDIT_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->utf8_length == 3U && cell->display_width == 2U &&
        (cell->attributes & TEDIT_ATTR_UNDERLINE) != 0U);
    cell = test_editor_ui_cell(&renderer, left + 7, top + 1);
    TEDIT_TEST_EDITOR_UI_CHECK(cell != NULL && cell->display_width == 0U);
    cell = test_editor_ui_cell(&renderer, left + 9, top + 1);
    TEDIT_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->utf8_length == 3U && cell->display_width == 1U);
    for (index = 0U; index < renderer.cell_count; index++) {
        if ((renderer.current[index].attributes & TEDIT_ATTR_UNDERLINE) != 0U) {
            underline_count++;
        }
    }
    TEDIT_TEST_EDITOR_UI_CHECK(underline_count == 1U);

    editor.line_numbers = false;
    editor.cursor = 0U;
    ui.cursor_style = TEDIT_CURSOR_BLOCK;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    left = ui.layout.terminal.x + 2;
    cell = test_editor_ui_cell(&renderer, left, top);
    TEDIT_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->utf8_length == 1U &&
        cell->utf8[0] == (uint8_t)'i' &&
        (cell->attributes & TEDIT_ATTR_REVERSE) != 0U);

    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_renderer_resize(&renderer, 32, 16) &&
        tedit_editor_new_text(
            &editor, wrap_source, sizeof(wrap_source) - 1U, false));
    editor.line_numbers = false;
    editor.wrap_text = true;
    editor.cursor = editor.document.length;
    editor.anchor = editor.cursor;
    editor.scroll_column = 10U;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    left = ui.layout.terminal.x + 2;
    top = ui.layout.terminal.y + 2;
    cell = test_editor_ui_cell(&renderer, left, top + 1);
    TEDIT_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->utf8_length == 1U &&
        cell->utf8[0] == (uint8_t)'6' && editor.scroll_column == 0U &&
        renderer.cursor_visible && renderer.cursor_y > top);
    TEDIT_TEST_EDITOR_UI_CHECK(tedit_renderer_resize(&renderer, 120, 40));

    tedit_document_destroy(&editor.document);
    tedit_document_init(&editor.document, 1024U, 1024U);
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_document_set(&editor.document, binary, sizeof(binary)));
    editor.kind = TEDIT_EDITOR_HEX;
    editor.anchor = 0U; editor.cursor = 2U; editor.selection_active = true;
    editor.hex_ascii_focus = false; editor.hex_high_nibble = true;
    tab.kind_marker = 'H';
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    left = ui.layout.terminal.x + 12;
    top = ui.layout.terminal.y + 2;
    cell = test_editor_ui_cell(&renderer, left, top);
    TEDIT_TEST_EDITOR_UI_CHECK(
        cell != NULL && cell->glyph == (uint32_t)'0' &&
        (cell->attributes & TEDIT_ATTR_REVERSE) != 0U &&
        renderer.cursor_x == left + 6 && renderer.cursor_y == top);

    event = (TeditInputEvent){
        .type = TEDIT_INPUT_MOUSE, .mouse_wheel = true,
        .mouse_button = 0, .mouse_x = ui.layout.tab_bar.x,
        .mouse_y = ui.layout.tab_bar.y
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_SWITCH_TAB_PREVIOUS);
    event.mouse_button = 1;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_SWITCH_TAB_NEXT);

    editor.kind = TEDIT_EDITOR_TEXT;
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_CONTROL,
        .control = 6
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_FIND);
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_F10
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_SETTINGS);

    editor.modal = TEDIT_EDITOR_MODAL_SETTINGS;
    editor.modal_field = 0U;
    event.key = TEDIT_KEY_DOWN;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_NONE && editor.modal_field == 1U);
    event.key = TEDIT_KEY_ENTER;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_TOGGLE_AUTO_INDENT);
    editor.modal_field = 3U;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_TOGGLE_WRAP);
    editor.modal_field = 4U;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_TOGGLE_FOLDING);
    editor.modal_field = 6U;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_LOAD_SYNTAX_DEFINITION);
    editor.modal_field = 7U;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_LOAD_SYNTAX_PLUGIN);
    editor.modal = TEDIT_EDITOR_MODAL_PLUGIN_TRUST;
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_PRINTABLE,
        .byte = (uint8_t)'o'
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_PLUGIN_TRUST_ONCE);
    event.byte = (uint8_t)'a';
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_PLUGIN_TRUST_ALWAYS);
    event.key = TEDIT_KEY_ESCAPE;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_PLUGIN_CANCEL);

    editor.modal = TEDIT_EDITOR_MODAL_SETTINGS;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(&renderer, "Text folding:") &&
        test_editor_ui_contains(&renderer, "[ Cancel ]"));
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_MOUSE, .mouse_pressed = true,
        .mouse_x = renderer.columns / 8 + renderer.columns * 3 / 4 - 12,
        .mouse_y = renderer.rows / 6 + renderer.rows * 2 / 3 - 2
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) == ACTION_NONE &&
        editor.modal == TEDIT_EDITOR_MODAL_NONE);

    ui.help_open = true;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(&renderer, "Ctrl+F find") &&
        test_editor_ui_contains(&renderer, "F10 settings") &&
        test_editor_ui_contains(
            &renderer, "Wheel inspects independently") &&
        test_editor_ui_contains(
            &renderer, "native .so plugins run arbitrary code"));
    ui.help_open = false;

    editor.kind = TEDIT_EDITOR_TEXT;
    editor.mouse_selecting = true;
    editor.scroll_line = 1U;
    editor.scroll_column = 1U;
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_MOUSE, .mouse_pressed = true,
        .mouse_motion = true, .mouse_x = ui.layout.terminal.x,
        .mouse_y = ui.layout.terminal.y
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_SET_CURSOR &&
        editor.scroll_line == 0U && editor.scroll_column == 0U);

    editor.mouse_selecting = false;
    TEDIT_TEST_EDITOR_UI_CHECK(tedit_renderer_resize(&renderer, 80, 24));
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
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
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(
            &renderer, "Ctrl+G line/offset") &&
        test_editor_ui_contains(
            &renderer, "native .so plugins run arbitrary code"));
    ui.help_open = false;
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_MOUSE, .mouse_pressed = true,
        .mouse_x = ui.layout.editor_top_settings.x, .mouse_y = 1
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_SETTINGS);
    event.mouse_x = ui.layout.editor_top_help.x;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_SHOW_HELP);

    TEDIT_TEST_EDITOR_UI_CHECK(tedit_renderer_resize(&renderer, 50, 24));
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(&renderer, "[F2 Open]") &&
        test_editor_ui_contains(&renderer, "[F3 SaveAs]") &&
        test_editor_ui_contains(&renderer, "[F4 Find]") &&
        test_editor_ui_contains(&renderer, "[F5 Lines]") &&
        !test_editor_ui_contains(&renderer, "[F6") &&
        ui.layout.editor_top_lines.width == 10 &&
        ui.layout.editor_top_lint.width == 0);

    TEDIT_TEST_EDITOR_UI_CHECK(tedit_renderer_resize(&renderer, 32, 24));
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
        test_editor_ui_contains(&renderer, "[F2 Open]") &&
        test_editor_ui_contains(&renderer, "[F3 SaveAs]") &&
        test_editor_ui_contains(&renderer, "[F4 Find]") &&
        !test_editor_ui_contains(&renderer, "[F5") &&
        ui.layout.editor_top_find.width == 9 &&
        ui.layout.editor_top_lines.width == 0);

    TEDIT_TEST_EDITOR_UI_CHECK(tedit_renderer_resize(&renderer, 31, 9));
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(!renderer.cursor_visible);
    event.type = TEDIT_INPUT_KEY; event.key = TEDIT_KEY_CONTROL;
    event.control = 19;
    event.modifiers = TEDIT_MODIFIER_CTRL | TEDIT_MODIFIER_SHIFT;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_SAVE_AS);

    editor.modal = TEDIT_EDITOR_MODAL_FIND;
    editor.input[0] = (char)0x65;
    editor.input[1] = (char)0xcc;
    editor.input[2] = (char)0x81;
    editor.input[3] = (char)0x61;
    editor.input[4] = '\0';
    editor.input_length = 4U;
    editor.input_cursor = 4U;
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_LEFT
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) == ACTION_NONE &&
        editor.input_cursor == 3U);
    event.key = TEDIT_KEY_BACKSPACE;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) == ACTION_NONE &&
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
    TEDIT_TEST_EDITOR_UI_CHECK(tedit_renderer_resize(&renderer, 120, 40));
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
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

    editor.modal = TEDIT_EDITOR_MODAL_REPLACE;
    editor.modal_field = 0U;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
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

    editor.modal = TEDIT_EDITOR_MODAL_NONE;
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_renderer_resize(&renderer, 80, 24) &&
        tedit_editor_new_text(
            &editor, scroll_source, sizeof(scroll_source) - 1U, false));
    editor.cursor = 0U;
    editor.anchor = 0U;
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_MOUSE,
        .mouse_wheel = true,
        .mouse_button = 1,
        .mouse_x = ui.layout.terminal.x + 2,
        .mouse_y = ui.layout.terminal.y + 3
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) == ACTION_NONE &&
        editor.viewport_detached && editor.scroll_line == 3U &&
        editor.cursor == 0U);
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
        editor.scroll_line == 3U && editor.cursor == 0U &&
        !renderer.cursor_visible);

    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_DOWN
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_MOVE && !editor.viewport_detached);
    tedit_editor_move(
        &editor, (TeditEditorMove)editor.pending_target_end,
        editor.pending_extend_selection);
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
        editor.scroll_line == 1U && renderer.cursor_visible);

    event = (TeditInputEvent){
        .type = TEDIT_INPUT_MOUSE,
        .mouse_wheel = true,
        .mouse_button = 1,
        .mouse_x = ui.layout.terminal.x + 2,
        .mouse_y = ui.layout.terminal.y + 3
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) == ACTION_NONE &&
        editor.viewport_detached);
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_PRINTABLE,
        .byte = (uint8_t)'X'
    };
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_ui_input_action(&ui, &editor, &event) ==
        ACTION_EDITOR_INPUT && !editor.viewport_detached);
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_editor_input_byte(&editor, editor.pending_input[0]));
    tedit_editor_ui_render(&ui, &editor, &renderer, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(
        editor.scroll_line == 1U && renderer.cursor_visible);

    ok = true;
done:
    tedit_renderer_destroy(&renderer);
    tedit_editor_destroy(&editor);
    return ok;
}

static bool test_editor_ui_same_screen(const TeditRenderer *left, const TeditRenderer *right) {
    size_t index;
    if (left->cell_count != right->cell_count) return false;
    for (index = 0U; index < left->cell_count; index++) {
        const TeditCell *a = &left->current[index], *b = &right->current[index];
        if (a->glyph != b->glyph || a->foreground != b->foreground ||
            a->attributes != b->attributes) return false;
    }
    return true;
}

/*
 * Highlighting after an edit keeps the lexer checkpoints before the edited
 * line; the result must match highlighting the whole document from scratch.
 */
static bool test_editor_ui_incremental_syntax(void) {
    /* Text to insert at the start of a line (NULL: undo), then the line shown. */
    static const struct { const char *text; size_t edit_line; size_t view_line; } steps[] = {
        { "/*", 5U, 300U }, { NULL, 0U, 300U }, { "/*", 200U, 350U }, { "*/", 260U, 330U },
        { NULL, 0U, 280U }, { "x\n/* y\n", 70U, 399U }, { "\"", 120U, 140U }, { "\n", 2U, 390U },
        { NULL, 0U, 100U }
    };
    TeditRenderer incremental = { 0 }, scratch = { 0 };
    TeditEditor editor;
    TeditUi ui;
    TeditTabLabel tab = { .title = "a.c", .kind_marker = 'T' };
    char text[16384];
    size_t length = 0U, line, step;
    bool ok = false;
    tedit_ui_init(&ui);
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    for (line = 0U; line < 400U; line++) {
        const char *body = line == 390U ? "close */" :
                           line % 7U == 3U ? "int value = 1; // note" : "if (x) { y(\"s\"); }";
        int written = snprintf(text + length, sizeof(text) - length, "%s\n", body);
        TEDIT_TEST_EDITOR_UI_CHECK(written > 0 && (size_t)written < sizeof(text) - length);
        length += (size_t)written;
    }
    TEDIT_TEST_EDITOR_UI_CHECK(
        tedit_renderer_resize(&incremental, 80, 24) && tedit_renderer_resize(&scratch, 80, 24) &&
        tedit_editor_new_text(&editor, (const uint8_t *)text, length, false));
    tedit_syntax_builtin_c(&editor.syntax);
    editor.syntax_enabled = true;
    /* An edit on the last line keeps every earlier checkpoint. */
    editor.cursor = editor.anchor = editor.document.length;
    tedit_editor_ui_render(&ui, &editor, &incremental, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(tedit_editor_insert(&editor, (const uint8_t *)"x", 1U));
    editor.cursor = editor.anchor = 0U;
    tedit_editor_ui_render(&ui, &editor, &incremental, &tab, 1U, 0U);
    TEDIT_TEST_EDITOR_UI_CHECK(editor.syntax_valid_lines == 400U / TEDIT_EDITOR_SYNTAX_CHECKPOINT_LINES + 1U);
    for (step = 0U; step < sizeof(steps) / sizeof(steps[0]); step++) {
        /* Highlight down to the end first so every checkpoint exists. */
        editor.cursor = editor.anchor = editor.document.length;
        tedit_editor_ui_render(&ui, &editor, &incremental, &tab, 1U, 0U);
        editor.cursor = editor.anchor = tedit_document_line_start(&editor.document, steps[step].edit_line);
        if (steps[step].text == NULL) {
            TEDIT_TEST_EDITOR_UI_CHECK(tedit_editor_undo(&editor));
        } else {
            TEDIT_TEST_EDITOR_UI_CHECK(tedit_editor_insert(&editor, (const uint8_t *)steps[step].text,
                                                           strlen(steps[step].text)));
        }
        editor.cursor = editor.anchor = tedit_document_line_start(&editor.document, steps[step].view_line);
        tedit_editor_ui_render(&ui, &editor, &incremental, &tab, 1U, 0U);
        editor.syntax_valid_lines = 0U;
        editor.syntax_document_state = UINT64_MAX;
        tedit_editor_ui_render(&ui, &editor, &scratch, &tab, 1U, 0U);
        TEDIT_TEST_EDITOR_UI_CHECK(test_editor_ui_same_screen(&incremental, &scratch));
    }
    /* One checkpoint per TEDIT_EDITOR_SYNTAX_CHECKPOINT_LINES lines. */
    TEDIT_TEST_EDITOR_UI_CHECK(editor.syntax_state_capacity <= 64U &&
                               editor.syntax_valid_lines <= 400U / TEDIT_EDITOR_SYNTAX_CHECKPOINT_LINES + 1U);
    ok = true;
done:
    tedit_renderer_destroy(&incremental);
    tedit_renderer_destroy(&scratch);
    tedit_editor_destroy(&editor);
    return ok;
}

bool test_editor_ui(void) {
    return test_editor_ui_main() && test_editor_ui_dialogs() &&
           test_editor_ui_controls_and_scroll() && test_editor_ui_incremental_syntax();
}
