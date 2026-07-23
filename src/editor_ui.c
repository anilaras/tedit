#include "tuicon/editor_ui.h"
#include "tuicon/unicode.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    TUICON_EDITOR_COLOR_TEXT = 37,
    TUICON_EDITOR_COLOR_MUTED = 90,
    TUICON_EDITOR_COLOR_CYAN = 96,
    TUICON_EDITOR_COLOR_GREEN = 92,
    TUICON_EDITOR_COLOR_YELLOW = 93,
    TUICON_EDITOR_COLOR_BLUE = 94,
    TUICON_EDITOR_COLOR_MAGENTA = 95,
    TUICON_EDITOR_COLOR_BLUE_BG = 44,
    TUICON_EDITOR_COLOR_PANEL_BG = 40,
    TUICON_EDITOR_COLOR_STATUS_BG = 46,
    TUICON_EDITOR_COLOR_LINE_NUMBER = 90
};

enum { TUICON_EDITOR_SETTINGS_COUNT = 7 };

static uint32_t tuicon_editor_ui_syntax_color(TuiconSyntaxStyle style) {
    switch (style) {
    case TUICON_SYNTAX_KEYWORD: return TUICON_EDITOR_COLOR_MAGENTA;
    case TUICON_SYNTAX_TYPE: return TUICON_EDITOR_COLOR_CYAN;
    case TUICON_SYNTAX_BUILTIN: return TUICON_EDITOR_COLOR_BLUE;
    case TUICON_SYNTAX_STRING: return TUICON_EDITOR_COLOR_GREEN;
    case TUICON_SYNTAX_COMMENT: return TUICON_EDITOR_COLOR_MUTED;
    case TUICON_SYNTAX_NUMBER: return TUICON_EDITOR_COLOR_YELLOW;
    case TUICON_SYNTAX_PREPROCESSOR: return TUICON_EDITOR_COLOR_BLUE;
    case TUICON_SYNTAX_ERROR: return 91U;
    case TUICON_SYNTAX_OPERATOR:
    case TUICON_SYNTAX_NORMAL: return TUICON_EDITOR_COLOR_TEXT;
    }
    return TUICON_EDITOR_COLOR_TEXT;
}

static bool tuicon_editor_ui_syntax_reserve_states(TuiconEditor *editor, size_t capacity) {
    TuiconSyntaxState *states;
    size_t next;
    if (capacity <= editor->syntax_state_capacity) return true;
    next = editor->syntax_state_capacity > 0U ? editor->syntax_state_capacity : 64U;
    while (next < capacity) {
        if (next > SIZE_MAX / 2U) { next = capacity; break; }
        next *= 2U;
    }
    if (next > SIZE_MAX / sizeof(*states)) return false;
    states = realloc(editor->syntax_states, next * sizeof(*states));
    if (states == NULL) return false;
    editor->syntax_states = states; editor->syntax_state_capacity = next; return true;
}

static bool tuicon_editor_ui_syntax_reserve_line(TuiconEditor *editor, size_t capacity) {
    uint8_t *line;
    size_t next;
    if (capacity <= editor->syntax_line_capacity) return true;
    next = editor->syntax_line_capacity > 0U ? editor->syntax_line_capacity : 1024U;
    while (next < capacity) {
        if (next > SIZE_MAX / 2U) { next = capacity; break; }
        next *= 2U;
    }
    line = realloc(editor->syntax_line_buffer, next);
    if (line == NULL) return false;
    editor->syntax_line_buffer = line; editor->syntax_line_capacity = next; return true;
}

static bool tuicon_editor_ui_syntax_copy_line(TuiconEditor *editor, size_t line,
                                               size_t *length) {
    size_t start = tuicon_document_line_start(&editor->document, line);
    size_t end = tuicon_document_line_end(&editor->document, line);
    size_t limit = editor->syntax_plugin != NULL ?
                   editor->syntax_plugin->max_line_bytes :
                   TUICON_SYNTAX_PLUGIN_MAX_LINE_BYTES;
    *length = end - start;
    /*
     * Keep syntax work bounded independently from the document limit.  An
     * overlong line remains editable/renderable with the normal text style.
     */
    if (*length > limit) {
        *length = 0U;
        return true;
    }
    if (!tuicon_editor_ui_syntax_reserve_line(editor, *length > 0U ? *length : 1U)) return false;
    return *length == 0U ||
           tuicon_document_copy(&editor->document, start, editor->syntax_line_buffer, *length) == *length;
}

static bool tuicon_editor_ui_syntax_prepare(TuiconEditor *editor, size_t line) {
    size_t current, length;
    if (!editor->syntax_enabled) { editor->syntax_span_count = 0U; return false; }
    if (editor->syntax_document_state != editor->document.current_state) {
        editor->syntax_valid_lines = 0U;
        editor->syntax_document_state = editor->document.current_state;
    }
    if (!tuicon_editor_ui_syntax_reserve_states(editor, line + 2U)) return false;
    if (editor->syntax_valid_lines == 0U) {
        memset(&editor->syntax_states[0], 0, sizeof(editor->syntax_states[0]));
        editor->syntax_valid_lines = 1U;
    }
    for (current = editor->syntax_valid_lines - 1U; current < line; current++) {
        TuiconSyntaxState state = editor->syntax_states[current];
        if (!tuicon_editor_ui_syntax_copy_line(editor, current, &length)) return false;
        if (editor->syntax_plugin != NULL) {
            size_t ignored = 0U;
            (void)tuicon_syntax_plugin_tokenize(
                editor->syntax_plugin, editor->syntax_line_buffer, length,
                &state.plugin_state, editor->syntax_spans,
                sizeof(editor->syntax_spans) / sizeof(editor->syntax_spans[0]),
                &ignored);
        } else {
            (void)tuicon_syntax_tokenize(
                &editor->syntax, editor->syntax_line_buffer, length,
                &state, editor->syntax_spans,
                sizeof(editor->syntax_spans) / sizeof(editor->syntax_spans[0]));
        }
        editor->syntax_states[current + 1U] = state;
        editor->syntax_valid_lines = current + 2U;
    }
    if (!tuicon_editor_ui_syntax_copy_line(editor, line, &length)) return false;
    {
        TuiconSyntaxState state = editor->syntax_states[line];
        if (editor->syntax_plugin != NULL) {
            if (!tuicon_syntax_plugin_tokenize(
                    editor->syntax_plugin, editor->syntax_line_buffer, length,
                    &state.plugin_state, editor->syntax_spans,
                    sizeof(editor->syntax_spans) / sizeof(editor->syntax_spans[0]),
                    &editor->syntax_span_count)) {
                editor->syntax_span_count = 0U;
            }
        } else {
            editor->syntax_span_count = tuicon_syntax_tokenize(
                &editor->syntax, editor->syntax_line_buffer, length, &state,
                editor->syntax_spans,
                sizeof(editor->syntax_spans) / sizeof(editor->syntax_spans[0]));
        }
    }
    return true;
}

static int tuicon_editor_ui_digits(size_t value) {
    int digits = 1;
    while (value >= 10U) { value /= 10U; digits++; }
    return digits;
}

static bool tuicon_editor_ui_selected(const TuiconEditor *editor, size_t start, size_t end) {
    size_t low, high;
    if (!tuicon_editor_has_selection(editor)) return false;
    tuicon_editor_selection_range(editor, &low, &high);
    return start < high && end > low;
}

static void tuicon_editor_ui_keep_cursor_visible(TuiconEditor *editor, int rows, int columns) {
    size_t line = 0U, column;
    if (rows <= 0 || columns <= 0) return;
    tuicon_document_offset_position(&editor->document, editor->cursor, &line, NULL);
    column = tuicon_editor_line_visual_column(editor, line, editor->cursor);
    if (line < editor->scroll_line) editor->scroll_line = line;
    else if (line >= editor->scroll_line + (size_t)rows) {
        editor->scroll_line = line - (size_t)rows + 1U;
    }
    if (column < editor->scroll_column) editor->scroll_column = column;
    else if (column >= editor->scroll_column + (size_t)columns) {
        editor->scroll_column = column - (size_t)columns + 1U;
    }
    editor->page_rows = (size_t)rows;
}

static bool tuicon_editor_ui_render_text(
    TuiconEditor *editor, TuiconRenderer *renderer, TuiconRect rectangle,
    int *cursor_x, int *cursor_y) {
    size_t line_count = tuicon_document_line_count(&editor->document);
    int gutter = editor->line_numbers ? tuicon_editor_ui_digits(line_count) + 2 : 0;
    int left = rectangle.x + 2 + gutter;
    int right = rectangle.x + rectangle.width - 2;
    int top = rectangle.y + 2;
    int rows = rectangle.height - 3;
    int columns = right - left;
    int row;
    bool cursor_found = false;
    size_t bracket_at = 0U, bracket_match = 0U;
    bool bracket_found = tuicon_editor_matching_bracket(
        editor, &bracket_at, &bracket_match);
    if (!editor->viewport_detached) {
        tuicon_editor_ui_keep_cursor_visible(editor, rows, columns);
    } else {
        editor->page_rows = (size_t)(rows > 0 ? rows : 1);
    }
    for (row = 0; row < rows; row++) {
        size_t line = editor->scroll_line + (size_t)row;
        size_t position, end, visual = 0U;
        size_t line_start, syntax_index = 0U;
        int x = left;
        if (line >= line_count) break;
        if (editor->line_numbers) {
            char number[32];
            int number_length = snprintf(number, sizeof(number), "%zu", line + 1U);
            int number_x = rectangle.x + 1 + gutter - 1 -
                           (number_length > 0 ? number_length : 0);
            if (number_x < rectangle.x + 1) number_x = rectangle.x + 1;
            tuicon_ui_text(renderer, number_x, top + row, gutter, number,
                           TUICON_EDITOR_COLOR_LINE_NUMBER, TUICON_EDITOR_COLOR_PANEL_BG,
                           line == 0U || editor->cursor < editor->document.length ?
                           TUICON_ATTR_NONE : TUICON_ATTR_BOLD);
        }
        line_start = tuicon_document_line_start(&editor->document, line);
        position = line_start;
        end = tuicon_document_line_end(&editor->document, line);
        (void)tuicon_editor_ui_syntax_prepare(editor, line);
        while (position < end && x < right) {
            uint8_t buffer[TUICON_EDITOR_GRAPHEME_CAPACITY], first;
            size_t available = end - position, copied, next, width;
            uint8_t attributes;
            uint32_t foreground = TUICON_EDITOR_COLOR_TEXT;
            bool matching_bracket;
            if (!tuicon_document_byte_at(&editor->document, position, &first)) break;
            if (first == (uint8_t)'\t') {
                width = editor->tab_width - visual % editor->tab_width; next = 1U;
            } else {
                if (available > sizeof(buffer)) available = sizeof(buffer);
                copied = tuicon_document_copy(&editor->document, position, buffer, available);
                next = tuicon_utf8_next_grapheme(buffer, copied, 0U);
                if (next == 0U || next > copied) next = 1U;
                width = (size_t)tuicon_utf8_grapheme_width(buffer, next);
            }
            if (visual + width <= editor->scroll_column) {
                visual += width; position += next; continue;
            }
            attributes = tuicon_editor_ui_selected(editor, position, position + next) ?
                         (uint8_t)(TUICON_ATTR_REVERSE | TUICON_ATTR_UNDERLINE) : TUICON_ATTR_NONE;
            matching_bracket = bracket_found &&
                               (position == bracket_at || position == bracket_match);
            while (syntax_index < editor->syntax_span_count &&
                   editor->syntax_spans[syntax_index].start +
                   editor->syntax_spans[syntax_index].length <= position - line_start) syntax_index++;
            if (syntax_index < editor->syntax_span_count &&
                editor->syntax_spans[syntax_index].start <= position - line_start &&
                editor->syntax_spans[syntax_index].start +
                editor->syntax_spans[syntax_index].length > position - line_start) {
                foreground = tuicon_editor_ui_syntax_color(editor->syntax_spans[syntax_index].style);
                if (editor->syntax_spans[syntax_index].style == TUICON_SYNTAX_COMMENT) {
                    attributes |= TUICON_ATTR_DIM;
                }
            }
            if (matching_bracket) {
                attributes |= (uint8_t)(TUICON_ATTR_REVERSE | TUICON_ATTR_BOLD);
                foreground = TUICON_EDITOR_COLOR_YELLOW;
            }
            if (position == editor->cursor) {
                *cursor_x = x; *cursor_y = top + row; cursor_found = true;
            }
            if (first == (uint8_t)'\t') {
                size_t cell;
                for (cell = 0U; cell < width && x < right; cell++) {
                    tuicon_renderer_put(renderer, x++, top + row, ' ',
                                        foreground, TUICON_EDITOR_COLOR_PANEL_BG,
                                        attributes);
                }
            } else if (x + (int)width <= right) {
                (void)tuicon_renderer_put_utf8(renderer, x, top + row, buffer, next, (int)width,
                                               foreground,
                                               TUICON_EDITOR_COLOR_PANEL_BG, attributes);
                x += (int)width;
            } else {
                break;
            }
            visual += width; position += next;
        }
        if (editor->cursor == end) {
            size_t cursor_column =
                tuicon_editor_line_visual_column(editor, line, end);
            if (cursor_column >= editor->scroll_column &&
                cursor_column < editor->scroll_column +
                                (size_t)(columns > 0 ? columns : 1)) {
                *cursor_x = x < right ? x : right - 1;
                *cursor_y = top + row;
                cursor_found = true;
            }
        }
    }
    return cursor_found;
}

static void tuicon_editor_ui_hex_byte(TuiconRenderer *renderer, int x, int y, uint8_t value,
                                      bool selected, bool cursor, bool high_nibble,
                                      int *cursor_x, int *cursor_y) {
    static const char digits[] = "0123456789ABCDEF";
    uint8_t attributes = selected ? (uint8_t)(TUICON_ATTR_REVERSE | TUICON_ATTR_UNDERLINE) :
                         TUICON_ATTR_NONE;
    tuicon_renderer_put(renderer, x, y, (uint32_t)digits[value >> 4U],
                        TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_PANEL_BG, attributes);
    tuicon_renderer_put(renderer, x + 1, y, (uint32_t)digits[value & 0x0fU],
                        TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_PANEL_BG, attributes);
    if (cursor) { *cursor_x = x + (high_nibble ? 0 : 1); *cursor_y = y; }
}

static bool tuicon_editor_ui_render_hex(
    TuiconEditor *editor, TuiconRenderer *renderer, TuiconRect rectangle,
    int *cursor_x, int *cursor_y) {
    int top = rectangle.y + 2, rows = rectangle.height - 3, row;
    size_t cursor_row = editor->cursor / 16U;
    bool cursor_found = false;
    if (!editor->viewport_detached) {
        if (cursor_row < editor->scroll_line) editor->scroll_line = cursor_row;
        else if (cursor_row >= editor->scroll_line + (size_t)rows) {
            editor->scroll_line = cursor_row - (size_t)rows + 1U;
        }
    }
    editor->page_rows = (size_t)(rows > 0 ? rows : 1);
    for (row = 0; row < rows; row++) {
        size_t offset = (editor->scroll_line + (size_t)row) * 16U, column;
        char label[24];
        int hex_x = rectangle.x + 12;
        int ascii_x = hex_x + 16 * 3 + 2;
        if (offset > editor->document.length) break;
        (void)snprintf(label, sizeof(label), "%08zx", offset);
        tuicon_ui_text(renderer, rectangle.x + 2, top + row, 8, label,
                       TUICON_EDITOR_COLOR_LINE_NUMBER, TUICON_EDITOR_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        for (column = 0U; column < 16U && offset + column < editor->document.length; column++) {
            uint8_t value;
            bool selected = tuicon_editor_ui_selected(editor, offset + column, offset + column + 1U);
            if (!tuicon_document_byte_at(&editor->document, offset + column, &value)) break;
            {
                bool cursor =
                    !editor->hex_ascii_focus &&
                    editor->cursor == offset + column;
                tuicon_editor_ui_hex_byte(
                    renderer, hex_x + (int)column * 3, top + row, value,
                    selected, cursor, editor->hex_high_nibble,
                    cursor_x, cursor_y);
                if (cursor) cursor_found = true;
            }
            tuicon_renderer_put(renderer, ascii_x + (int)column, top + row,
                                value >= 0x20U && value <= 0x7eU ? value : (uint32_t)'.',
                                TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_PANEL_BG,
                                selected ? (uint8_t)(TUICON_ATTR_REVERSE | TUICON_ATTR_UNDERLINE) :
                                TUICON_ATTR_NONE);
            if (editor->hex_ascii_focus && editor->cursor == offset + column) {
                *cursor_x = ascii_x + (int)column; *cursor_y = top + row;
                cursor_found = true;
            }
        }
        if (editor->cursor == editor->document.length && editor->cursor == offset + column) {
            *cursor_x = editor->hex_ascii_focus ? ascii_x + (int)column :
                        hex_x + (int)column * 3;
            *cursor_y = top + row;
            cursor_found = true;
        }
    }
    return cursor_found;
}

static const char *tuicon_editor_ui_modal_title(TuiconEditorModal modal) {
    switch (modal) {
    case TUICON_EDITOR_MODAL_OPEN: return " Open File ";
    case TUICON_EDITOR_MODAL_SAVE_AS: return " Save As ";
    case TUICON_EDITOR_MODAL_FIND: return " Find ";
    case TUICON_EDITOR_MODAL_REPLACE: return " Find / Replace ";
    case TUICON_EDITOR_MODAL_GOTO: return " Go To Line / Offset ";
    case TUICON_EDITOR_MODAL_ENCODING: return " Select Encoding ";
    case TUICON_EDITOR_MODAL_CLOSE_DIRTY: return " Unsaved Changes ";
    case TUICON_EDITOR_MODAL_FILE_CONFLICT: return " File Changed On Disk ";
    case TUICON_EDITOR_MODAL_ENCODING_SAVE_ERROR: return " Encoding Cannot Represent Text ";
    case TUICON_EDITOR_MODAL_COMMAND_PALETTE: return " Command Palette ";
    case TUICON_EDITOR_MODAL_RENAME: return " Rename Tab ";
    case TUICON_EDITOR_MODAL_SETTINGS: return " Editor Settings ";
    case TUICON_EDITOR_MODAL_SYNTAX: return " Syntax Mode ";
    case TUICON_EDITOR_MODAL_PLUGIN_TRUST: return " Native Plugin Security Warning ";
    case TUICON_EDITOR_MODAL_NONE: break;
    }
    return " Editor ";
}

static TuiconRect tuicon_editor_ui_modal_rect(
    int columns, int rows, TuiconEditorModal modal) {
    if (modal == TUICON_EDITOR_MODAL_SETTINGS ||
        modal == TUICON_EDITOR_MODAL_PLUGIN_TRUST) {
        return (TuiconRect){
            columns / 8, rows / 6,
            columns * 3 / 4, rows * 2 / 3
        };
    }
    return (TuiconRect){
        columns / 6, rows / 4,
        columns * 2 / 3, rows / 2
    };
}

static void tuicon_editor_ui_setting_label(
    const TuiconEditor *editor, unsigned index,
    char *label, size_t capacity) {
    const char *syntax_name =
        editor->syntax_plugin != NULL ? editor->syntax_plugin->id :
        editor->syntax_enabled && editor->syntax.id[0] != '\0' ?
        editor->syntax.id : "none";
    switch (index) {
    case 0U:
        (void)snprintf(label, capacity, "Line numbers: %s",
                       editor->line_numbers ? "On" : "Off");
        break;
    case 1U:
        (void)snprintf(label, capacity, "Auto-indent: %s",
                       editor->auto_indent ? "On" : "Off");
        break;
    case 2U:
        (void)snprintf(label, capacity, "Typing mode: %s",
                       editor->insert_mode ? "Insert" : "Overwrite");
        break;
    case 3U:
        (void)snprintf(label, capacity, "Syntax mode: %s", syntax_name);
        break;
    case 4U:
        (void)snprintf(label, capacity,
                       "Load declarative syntax definition (.tuicon-syntax)");
        break;
    case 5U:
        (void)snprintf(label, capacity,
                       "Load native syntax plugin (.so) [UNSAFE]");
        break;
    case 6U:
        (void)snprintf(label, capacity, "Close settings");
        break;
    default:
        if (capacity > 0U) label[0] = '\0';
        break;
    }
}

static TuiconAction tuicon_editor_ui_setting_action(
    TuiconEditor *editor) {
    switch (editor->modal_field) {
    case 0U: return ACTION_EDITOR_TOGGLE_LINES;
    case 1U: return ACTION_EDITOR_TOGGLE_AUTO_INDENT;
    case 2U: return ACTION_EDITOR_TOGGLE_INSERT;
    case 3U: return ACTION_EDITOR_SYNTAX_SELECT;
    case 4U: return ACTION_EDITOR_LOAD_SYNTAX_DEFINITION;
    case 5U: return ACTION_EDITOR_LOAD_SYNTAX_PLUGIN;
    case 6U:
        editor->modal = TUICON_EDITOR_MODAL_NONE;
        return ACTION_NONE;
    default: return ACTION_NONE;
    }
}

static int tuicon_editor_ui_input_columns_between(
    const TuiconEditor *editor, size_t start, size_t end) {
    size_t offset = start;
    int columns = 0;
    while (offset < end) {
        size_t next = tuicon_utf8_next_grapheme(
            (const uint8_t *)editor->input, end, offset);
        int width;
        if (next <= offset) {
            offset++;
            columns++;
            continue;
        }
        if (next - offset > TUICON_CELL_UTF8_CAPACITY) {
            offset = next;
            columns++;
            continue;
        }
        width = tuicon_utf8_grapheme_width(
            (const uint8_t *)editor->input + offset, next - offset);
        columns += width > 0 ? width : 1;
        offset = next;
    }
    return columns;
}

static size_t tuicon_editor_ui_input_visible_start(
    const TuiconEditor *editor, int available_columns) {
    const uint8_t *input = (const uint8_t *)editor->input;
    size_t start = editor->input_cursor;
    int columns = 0;
    if (available_columns < 1) return start;
    while (start > 0U) {
        size_t previous = tuicon_utf8_previous_grapheme(
            input, editor->input_length, start);
        int width = tuicon_editor_ui_input_columns_between(
            editor, previous, start);
        if (width < 1) width = 1;
        if (columns > available_columns - width) break;
        columns += width;
        start = previous;
    }
    return start;
}

static void tuicon_editor_ui_render_modal(TuiconEditor *editor, TuiconRenderer *renderer,
                                          int *cursor_x, int *cursor_y, bool *show_cursor) {
    TuiconRect modal = tuicon_editor_ui_modal_rect(
        renderer->columns, renderer->rows, editor->modal);
    TuiconRect input = {
        modal.x + 2, modal.y + 4, modal.width - 4, 1
    };
    const char *description = "";
    const char *footer = "Enter: apply  Esc: cancel";
    if (editor->modal == TUICON_EDITOR_MODAL_NONE) return;
    tuicon_ui_box(renderer, modal, tuicon_editor_ui_modal_title(editor->modal), true);
    if (editor->modal == TUICON_EDITOR_MODAL_SETTINGS) {
        size_t visible = modal.height > 6 ?
                         (size_t)(modal.height - 6) : 0U;
        size_t start = 0U, row;
        if ((size_t)editor->modal_field >= visible && visible > 0U) {
            start = (size_t)editor->modal_field - visible + 1U;
        }
        tuicon_ui_text(
            renderer, modal.x + 2, modal.y + 2, modal.width - 4,
            "Up/Down selects; Enter applies. Loaded syntax extensions are available process-wide.",
            TUICON_EDITOR_COLOR_CYAN, TUICON_EDITOR_COLOR_PANEL_BG,
            TUICON_ATTR_NONE);
        for (row = 0U; row < visible &&
             start + row < TUICON_EDITOR_SETTINGS_COUNT; row++) {
            char label[160];
            unsigned option = (unsigned)(start + row);
            tuicon_editor_ui_setting_label(
                editor, option, label, sizeof(label));
            tuicon_ui_text(
                renderer, modal.x + 3, modal.y + 4 + (int)row,
                modal.width - 6, label,
                option == 5U ? TUICON_EDITOR_COLOR_YELLOW :
                TUICON_EDITOR_COLOR_TEXT,
                TUICON_EDITOR_COLOR_PANEL_BG,
                option == editor->modal_field ?
                (uint8_t)(TUICON_ATTR_REVERSE | TUICON_ATTR_UNDERLINE) :
                TUICON_ATTR_NONE);
        }
        tuicon_ui_text(
            renderer, modal.x + 2, modal.y + modal.height - 2,
            modal.width - 4,
            "Enter/click: apply  Home/End: first/last  Esc/F10: close",
            TUICON_EDITOR_COLOR_CYAN, TUICON_EDITOR_COLOR_PANEL_BG,
            TUICON_ATTR_REVERSE);
        *show_cursor = false;
        return;
    }
    if (editor->modal == TUICON_EDITOR_MODAL_PLUGIN_TRUST) {
        tuicon_ui_text(
            renderer, modal.x + 2, modal.y + 2, modal.width - 4,
            "A native .so executes arbitrary code inside TUICON with your user permissions.",
            91U, TUICON_EDITOR_COLOR_PANEL_BG, TUICON_ATTR_BOLD);
        tuicon_ui_text(
            renderer, modal.x + 2, modal.y + 4, modal.width - 4,
            "Only approve a plugin you obtained from a source you trust:",
            TUICON_EDITOR_COLOR_YELLOW, TUICON_EDITOR_COLOR_PANEL_BG,
            TUICON_ATTR_NONE);
        tuicon_ui_text(
            renderer, modal.x + 2, modal.y + 5, modal.width - 4,
            editor->pending_path, TUICON_EDITOR_COLOR_TEXT,
            TUICON_EDITOR_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_text(
            renderer, modal.x + 2, modal.y + modal.height - 2,
            modal.width - 4,
            "[O] Trust Once   [A] Always trust this exact file   [Esc] Cancel",
            TUICON_EDITOR_COLOR_CYAN, TUICON_EDITOR_COLOR_PANEL_BG,
            TUICON_ATTR_REVERSE);
        *show_cursor = false;
        return;
    }
    switch (editor->modal) {
    case TUICON_EDITOR_MODAL_OPEN: description = "Enter a file path. Text and binary mode are detected safely."; break;
    case TUICON_EDITOR_MODAL_SAVE_AS: description = "Enter the destination path for an atomic save."; break;
    case TUICON_EDITOR_MODAL_FIND: description = "Literal UTF-8 search; Enter finds the next match."; break;
    case TUICON_EDITOR_MODAL_REPLACE:
        description = "Enter literal UTF-8 find and replacement text.";
        footer = "Tab: switch field  Enter: replace current  Ctrl+A: replace all  Esc: cancel";
        break;
    case TUICON_EDITOR_MODAL_GOTO:
        description = editor->kind == TUICON_EDITOR_HEX ?
                      "Enter a decimal or 0x-prefixed byte offset." :
                      "Enter a one-based line number.";
        break;
    case TUICON_EDITOR_MODAL_ENCODING: description = "Encoding is ambiguous. Enter an iconv encoding such as WINDOWS-1254."; break;
    case TUICON_EDITOR_MODAL_CLOSE_DIRTY:
        description = "This document has unsaved changes.";
        footer = "S/Enter: Save  D: Discard  Esc: Cancel";
        break;
    case TUICON_EDITOR_MODAL_FILE_CONFLICT:
        description = "The file changed outside TUICON. Choose how to resolve the conflict.";
        footer = "O/Enter: Overwrite  R: Reload  A: Save As  Esc: Cancel";
        break;
    case TUICON_EDITOR_MODAL_ENCODING_SAVE_ERROR:
        description = "New characters cannot be represented in the original encoding.";
        footer = "U/Enter: Convert to UTF-8  A: UTF-8 Save As  Esc: Cancel";
        break;
    case TUICON_EDITOR_MODAL_COMMAND_PALETTE:
        description = "Commands: open, save, save-as, settings, lines, lint, find, goto, syntax:<id|auto|none>.";
        break;
    case TUICON_EDITOR_MODAL_RENAME: description = "Enter a visible name for this tab."; break;
    case TUICON_EDITOR_MODAL_SYNTAX:
        description = "Enter auto, none, c, cpp, python, or a loaded extension ID.";
        break;
    case TUICON_EDITOR_MODAL_SETTINGS:
    case TUICON_EDITOR_MODAL_PLUGIN_TRUST:
    case TUICON_EDITOR_MODAL_NONE: break;
    }
    tuicon_ui_text(renderer, modal.x + 2, modal.y + 2, modal.width - 4, description,
                   TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_PANEL_BG, TUICON_ATTR_NONE);
    if (editor->modal == TUICON_EDITOR_MODAL_REPLACE) {
        TuiconRect find_input = input;
        TuiconRect replace_input = input;
        int active_width = input.width - 9;
        size_t visible_start =
            tuicon_editor_ui_input_visible_start(editor, active_width - 1);
        const char *find_text = editor->modal_field == 0U ?
                                editor->input + visible_start : editor->search;
        const char *replace_text = editor->modal_field == 1U ?
                                   editor->input + visible_start : editor->replacement;
        replace_input.y += 2;
        tuicon_ui_fill(renderer, find_input, TUICON_EDITOR_COLOR_TEXT,
                       TUICON_EDITOR_COLOR_BLUE_BG);
        tuicon_ui_fill(renderer, replace_input, TUICON_EDITOR_COLOR_TEXT,
                       TUICON_EDITOR_COLOR_BLUE_BG);
        tuicon_ui_text(renderer, find_input.x, find_input.y, 9, "Find: ",
                       TUICON_EDITOR_COLOR_YELLOW, TUICON_EDITOR_COLOR_BLUE_BG,
                       editor->modal_field == 0U ? TUICON_ATTR_BOLD : TUICON_ATTR_NONE);
        tuicon_ui_text(renderer, find_input.x + 9, find_input.y,
                       find_input.width - 9, find_text,
                       TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_BLUE_BG,
                       TUICON_ATTR_NONE);
        tuicon_ui_text(renderer, replace_input.x, replace_input.y, 9, "Replace: ",
                       TUICON_EDITOR_COLOR_YELLOW, TUICON_EDITOR_COLOR_BLUE_BG,
                       editor->modal_field == 1U ? TUICON_ATTR_BOLD : TUICON_ATTR_NONE);
        tuicon_ui_text(renderer, replace_input.x + 9, replace_input.y,
                       replace_input.width - 9, replace_text,
                       TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_BLUE_BG,
                       TUICON_ATTR_NONE);
        *cursor_x = input.x + 9 +
                    tuicon_editor_ui_input_columns_between(
                        editor, visible_start, editor->input_cursor);
        if (*cursor_x >= input.x + input.width) *cursor_x = input.x + input.width - 1;
        *cursor_y = editor->modal_field == 0U ? find_input.y : replace_input.y;
        *show_cursor = true;
    } else if (editor->modal != TUICON_EDITOR_MODAL_CLOSE_DIRTY &&
        editor->modal != TUICON_EDITOR_MODAL_FILE_CONFLICT &&
        editor->modal != TUICON_EDITOR_MODAL_ENCODING_SAVE_ERROR) {
        int active_width = input.width - 2;
        size_t visible_start =
            tuicon_editor_ui_input_visible_start(editor, active_width - 1);
        tuicon_ui_fill(renderer, input, TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_BLUE_BG);
        tuicon_ui_text(renderer, input.x, input.y, input.width, "> ",
                       TUICON_EDITOR_COLOR_YELLOW, TUICON_EDITOR_COLOR_BLUE_BG, TUICON_ATTR_BOLD);
        tuicon_ui_text(renderer, input.x + 2, input.y, input.width - 2,
                       editor->input + visible_start,
                       TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_BLUE_BG, TUICON_ATTR_NONE);
        *cursor_x = input.x + 2 +
                    tuicon_editor_ui_input_columns_between(
                        editor, visible_start, editor->input_cursor);
        if (*cursor_x >= input.x + input.width) *cursor_x = input.x + input.width - 1;
        *cursor_y = input.y; *show_cursor = true;
    } else {
        *show_cursor = false;
    }
    tuicon_ui_text(renderer, modal.x + 2, modal.y + modal.height - 2, modal.width - 4,
                   footer, TUICON_EDITOR_COLOR_CYAN, TUICON_EDITOR_COLOR_PANEL_BG,
                   TUICON_ATTR_REVERSE);
}

static int tuicon_editor_ui_diagnostic_panel_height(const TuiconEditor *editor,
                                                     TuiconRect terminal) {
    if (editor->lint.state == TUICON_LINT_IDLE ||
        (editor->lint.state != TUICON_LINT_RUNNING &&
         editor->lint.diagnostic_count == 0U) ||
        terminal.height < 9) return 0;
    return terminal.height > 12 ? 6 : 4;
}

static void tuicon_editor_ui_render_diagnostics(TuiconEditor *editor,
                                                 TuiconRenderer *renderer,
                                                 TuiconRect panel) {
    char title[96], line[512];
    size_t visible = panel.height > 2 ? (size_t)(panel.height - 2) : 0U;
    size_t start = 0U, row;
    if (editor->lint.selected_diagnostic >= visible && visible > 0U) {
        start = editor->lint.selected_diagnostic - visible + 1U;
    }
    (void)snprintf(title, sizeof(title), " Diagnostics: %zu%s ",
                   editor->lint.diagnostic_count,
                   editor->lint.state == TUICON_LINT_RUNNING ? " (running)" : "");
    tuicon_ui_box(renderer, panel, title, true);
    for (row = 0U; row < visible && start + row < editor->lint.diagnostic_count; row++) {
        const TuiconDiagnostic *diagnostic =
            &editor->lint.diagnostics[start + row];
        const char *severity = diagnostic->severity == TUICON_LINT_ERROR ? "error" :
                               diagnostic->severity == TUICON_LINT_WARNING ? "warn" :
                               "note";
        uint8_t foreground = diagnostic->severity == TUICON_LINT_ERROR ? 91U :
                             diagnostic->severity == TUICON_LINT_WARNING ?
                             TUICON_EDITOR_COLOR_YELLOW : TUICON_EDITOR_COLOR_CYAN;
        uint8_t attributes = start + row == editor->lint.selected_diagnostic ?
                             TUICON_ATTR_REVERSE : TUICON_ATTR_NONE;
        (void)snprintf(line, sizeof(line), "%s %zu:%zu  %s",
                       severity, diagnostic->line, diagnostic->column,
                       diagnostic->message);
        tuicon_ui_text(renderer, panel.x + 1, panel.y + 1 + (int)row,
                       panel.width - 2, line, foreground,
                       TUICON_EDITOR_COLOR_PANEL_BG, attributes);
    }
    if (editor->lint.state == TUICON_LINT_RUNNING &&
        editor->lint.diagnostic_count == 0U && visible > 0U) {
        tuicon_ui_text(renderer, panel.x + 1, panel.y + 1, panel.width - 2,
                       "External linter is running...",
                       TUICON_EDITOR_COLOR_CYAN, TUICON_EDITOR_COLOR_PANEL_BG,
                       TUICON_ATTR_NONE);
    }
}

static bool tuicon_editor_ui_render_toolbar_item(
    TuiconRenderer *renderer, int *x, const char *label,
    TuiconRect *rectangle, uint8_t foreground) {
    size_t label_length;
    int width;
    if (renderer == NULL || x == NULL || label == NULL ||
        rectangle == NULL) {
        return false;
    }
    *rectangle = (TuiconRect){ 0, 0, 0, 0 };
    label_length = strlen(label);
    if (label_length > (size_t)INT_MAX) return false;
    width = (int)label_length;
    if (width <= 0 || *x < 0 || *x > renderer->columns - width) {
        return false;
    }
    *rectangle = (TuiconRect){ *x, 1, width, 1 };
    tuicon_ui_text(renderer, *x, 1, width, label, foreground,
                   TUICON_EDITOR_COLOR_BLUE_BG, TUICON_ATTR_NONE);
    *x += width + 1;
    return true;
}

void tuicon_editor_ui_render(TuiconUi *ui, TuiconEditor *editor, TuiconRenderer *renderer,
                             const TuiconTabLabel *tabs, size_t tab_count, size_t active_tab) {
    char title[160], status[512];
    size_t line = 0U, column = 0U, selection_start = 0U, selection_end = 0U;
    int cursor_x = 0, cursor_y = 0, toolbar_x = 0;
    int diagnostic_height;
    TuiconRect content;
    bool show_cursor;
    tuicon_renderer_clear(renderer, TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_PANEL_BG);
    tuicon_ui_calculate_layout(&ui->layout, renderer->columns, renderer->rows);
    if (ui->layout.too_small) {
        tuicon_ui_text(renderer, 1, 1, renderer->columns - 2,
                       "Terminal too small. Resize to at least 32x10.",
                       TUICON_EDITOR_COLOR_YELLOW, TUICON_EDITOR_COLOR_PANEL_BG, TUICON_ATTR_BOLD);
        tuicon_renderer_set_cursor(renderer, false, 0, 0, ui->cursor_style); return;
    }
    tuicon_ui_fill(renderer, (TuiconRect){ 0, 0, renderer->columns, 2 },
                   TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_BLUE_BG);
    tuicon_ui_text(renderer, 1, 0, renderer->columns - 2, "TUICON",
                   TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_BLUE_BG, TUICON_ATTR_BOLD);
    tuicon_ui_render_tabs(ui, renderer, tabs, tab_count, active_tab);
    if (tuicon_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F2 Open]", &ui->layout.editor_top_open,
            TUICON_EDITOR_COLOR_TEXT) &&
        tuicon_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F3 SaveAs]",
            &ui->layout.editor_top_save_as, TUICON_EDITOR_COLOR_TEXT) &&
        tuicon_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F4 Find]", &ui->layout.editor_top_find,
            TUICON_EDITOR_COLOR_TEXT) &&
        tuicon_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F5 Lines]", &ui->layout.editor_top_lines,
            editor->line_numbers ? TUICON_EDITOR_COLOR_YELLOW :
            TUICON_EDITOR_COLOR_TEXT) &&
        tuicon_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F6 Lint]", &ui->layout.editor_top_lint,
            TUICON_EDITOR_COLOR_TEXT) &&
        tuicon_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F10 Setup]",
            &ui->layout.editor_top_settings, TUICON_EDITOR_COLOR_TEXT) &&
        tuicon_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F1 Help]", &ui->layout.editor_top_help,
            TUICON_EDITOR_COLOR_TEXT)) {
        static const char *const extras[] = {
            "[F7 Name]", "[F8/F9 Tabs]", "[Ctrl+N/T/W]"
        };
        size_t extra_index;
        for (extra_index = 0U;
             extra_index < sizeof(extras) / sizeof(extras[0]);
             extra_index++) {
            TuiconRect unused;
            if (!tuicon_editor_ui_render_toolbar_item(
                    renderer, &toolbar_x, extras[extra_index], &unused,
                    TUICON_EDITOR_COLOR_TEXT)) {
                break;
            }
        }
    }
    (void)snprintf(title, sizeof(title), " %s  [%s editor] ",
                   tabs[active_tab].title, editor->kind == TUICON_EDITOR_HEX ? "HEX" : "text");
    tuicon_ui_box(renderer, ui->layout.terminal, title, true);
    content = ui->layout.terminal;
    diagnostic_height = tuicon_editor_ui_diagnostic_panel_height(
        editor, ui->layout.terminal);
    if (diagnostic_height > 0) content.height -= diagnostic_height - 1;
    if (editor->kind == TUICON_EDITOR_HEX) {
        show_cursor = tuicon_editor_ui_render_hex(
            editor, renderer, content, &cursor_x, &cursor_y);
    } else {
        show_cursor = tuicon_editor_ui_render_text(
            editor, renderer, content, &cursor_x, &cursor_y);
    }
    if (diagnostic_height > 0) {
        TuiconRect panel = {
            ui->layout.terminal.x + 1,
            ui->layout.terminal.y + ui->layout.terminal.height - diagnostic_height,
            ui->layout.terminal.width - 2,
            diagnostic_height
        };
        tuicon_editor_ui_render_diagnostics(editor, renderer, panel);
    }
    tuicon_document_offset_position(&editor->document, editor->cursor, &line, &column);
    if (editor->kind == TUICON_EDITOR_TEXT) {
        column = tuicon_editor_line_visual_column(
            editor, line, editor->cursor);
    }
    if (tuicon_editor_has_selection(editor)) {
        tuicon_editor_selection_range(editor, &selection_start, &selection_end);
    }
    tuicon_ui_fill(renderer, ui->layout.status,
                   TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_STATUS_BG);
    (void)snprintf(status, sizeof(status), "%s%s  %s  %.320s  %.48s  %s: %zu  %s: %zu%s",
                   tuicon_document_is_dirty(&editor->document) ? "MODIFIED  " : "",
                   editor->file.read_only ? "READ-ONLY  " : "",
                   editor->kind == TUICON_EDITOR_HEX ? "HEX" : "TEXT",
                   editor->file.has_path ? editor->file.display_path : "[No Name]",
                   editor->file.encoding,
                   editor->kind == TUICON_EDITOR_HEX ? "Offset" : "Ln",
                   editor->kind == TUICON_EDITOR_HEX ? editor->cursor : line + 1U,
                   editor->kind == TUICON_EDITOR_HEX ? "Byte" : "Col",
                   editor->kind == TUICON_EDITOR_HEX ? editor->document.length : column + 1U,
                   selection_end > selection_start ? "  SELECTED" : "");
    tuicon_ui_text(renderer, 1, ui->layout.status.y, renderer->columns - 2, status,
                   TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_STATUS_BG, TUICON_ATTR_BOLD);
    if (selection_end > selection_start) {
        if (editor->kind == TUICON_EDITOR_TEXT) {
            size_t graphemes = tuicon_editor_selection_graphemes(editor);
            (void)snprintf(status, sizeof(status),
                           "%s  Selection: %zu grapheme%s / %zu byte%s",
                           editor->status, graphemes,
                           graphemes == 1U ? "" : "s",
                           selection_end - selection_start,
                           selection_end - selection_start == 1U ? "" : "s");
        } else {
            (void)snprintf(status, sizeof(status),
                           "%s  Selection: %zu byte%s",
                           editor->status, selection_end - selection_start,
                           selection_end - selection_start == 1U ? "" : "s");
        }
    } else {
        (void)snprintf(status, sizeof(status), "%s", editor->status);
    }
    tuicon_ui_text(renderer, 1, ui->layout.status.y + 1, renderer->columns - 2, status,
                   TUICON_EDITOR_COLOR_TEXT, TUICON_EDITOR_COLOR_STATUS_BG, TUICON_ATTR_NONE);
    if (ui->help_open) {
        static const char *const help_lines[] = {
            "FILES       Ctrl+O browser | Ctrl+S save | Ctrl+Shift+S Save As",
            "SEARCH      Ctrl+F find | Enter next | Ctrl+H replace | Ctrl+G line/offset",
            "EDIT        Ctrl+Z/Y undo/redo | Ctrl+X/C/V cut/copy/paste | Ctrl+A all",
            "SELECTION   Shift+arrows | drag | double-click word | triple-click line",
            "MOVEMENT    Arrows/Home/End/Page | Ctrl+arrows words | Ctrl+Home/End doc",
            "VIEW        Wheel inspects independently | typing/movement returns to cursor",
            "LAYOUT      F5 line numbers | Insert/overwrite | Tab/Shift+Tab indent",
            "ANALYSIS    F6 lint | Shift/Alt+F6 diagnostics | Ctrl+P commands",
            "WORKSPACE   Ctrl+N text | Ctrl+T serial | Ctrl+W close | F8/F9/wheel",
            "SETTINGS    F10 settings | syntax choice | syntax extension loaders",
            "SECURITY    Definitions are data; native .so plugins run arbitrary code"
        };
        TuiconRect modal = { 1, renderer->rows / 6,
                             renderer->columns - 2,
                             renderer->rows * 2 / 3 };
        size_t help_index;
        size_t visible = modal.height > 3 ?
                         (size_t)(modal.height - 3) : 0U;
        tuicon_ui_box(renderer, modal, " Editor Help ", true);
        for (help_index = 0U;
             help_index < sizeof(help_lines) / sizeof(help_lines[0]) &&
             help_index < visible; help_index++) {
            tuicon_ui_text(
                renderer, modal.x + 2,
                modal.y + 1 + (int)help_index,
                modal.width - 4, help_lines[help_index],
                help_index == 0U ? TUICON_EDITOR_COLOR_CYAN :
                help_index == 10U ? TUICON_EDITOR_COLOR_YELLOW :
                TUICON_EDITOR_COLOR_TEXT,
                TUICON_EDITOR_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        }
        tuicon_ui_text(
            renderer, modal.x + 2, modal.y + modal.height - 2,
            modal.width - 4, "Esc, Enter, or F1 closes help.",
            TUICON_EDITOR_COLOR_CYAN, TUICON_EDITOR_COLOR_PANEL_BG,
            TUICON_ATTR_REVERSE);
        show_cursor = false;
    }
    tuicon_editor_ui_render_modal(editor, renderer, &cursor_x, &cursor_y, &show_cursor);
    tuicon_ui_render_new_tab_menu(ui, renderer);
    if (ui->new_tab_menu_open) show_cursor = false;
    if (editor->modal != TUICON_EDITOR_MODAL_NONE) {
        show_cursor = editor->modal != TUICON_EDITOR_MODAL_CLOSE_DIRTY &&
                      editor->modal != TUICON_EDITOR_MODAL_FILE_CONFLICT &&
                      editor->modal != TUICON_EDITOR_MODAL_ENCODING_SAVE_ERROR &&
                      editor->modal != TUICON_EDITOR_MODAL_SETTINGS &&
                      editor->modal != TUICON_EDITOR_MODAL_PLUGIN_TRUST;
    }
    if (ui->suppress_cursor) show_cursor = false;
    tuicon_renderer_set_cursor(renderer, show_cursor, cursor_x, cursor_y, ui->cursor_style);
}

static void tuicon_editor_ui_open_modal(TuiconEditor *editor, TuiconEditorModal modal,
                                        const char *initial) {
    size_t length = initial != NULL ? strlen(initial) : 0U;
    if (length >= sizeof(editor->input)) length = sizeof(editor->input) - 1U;
    editor->modal = modal; editor->input_length = length; editor->input_cursor = length;
    if (length > 0U) memcpy(editor->input, initial, length);
    editor->input[length] = '\0';
}

static void tuicon_editor_ui_replace_commit(TuiconEditor *editor) {
    char *destination = editor->modal_field == 0U ?
                        editor->search : editor->replacement;
    size_t capacity = editor->modal_field == 0U ?
                      sizeof(editor->search) : sizeof(editor->replacement);
    size_t length = editor->input_length;
    if (length >= capacity) length = capacity - 1U;
    if (length > 0U) memcpy(destination, editor->input, length);
    destination[length] = '\0';
    if (editor->modal_field == 0U) editor->search_length = length;
    else editor->replacement_length = length;
}

static void tuicon_editor_ui_replace_switch(TuiconEditor *editor,
                                            unsigned field) {
    const char *source;
    size_t length;
    tuicon_editor_ui_replace_commit(editor);
    editor->modal_field = field;
    source = field == 0U ? editor->search : editor->replacement;
    length = field == 0U ? editor->search_length : editor->replacement_length;
    if (length >= sizeof(editor->input)) length = sizeof(editor->input) - 1U;
    if (length > 0U) memcpy(editor->input, source, length);
    editor->input[length] = '\0';
    editor->input_length = length; editor->input_cursor = length;
}

static int tuicon_editor_ui_hex_nibble(uint8_t byte) {
    if (byte >= (uint8_t)'0' && byte <= (uint8_t)'9') {
        return (int)(byte - (uint8_t)'0');
    }
    if (byte >= (uint8_t)'a' && byte <= (uint8_t)'f') {
        return (int)(byte - (uint8_t)'a') + 10;
    }
    if (byte >= (uint8_t)'A' && byte <= (uint8_t)'F') {
        return (int)(byte - (uint8_t)'A') + 10;
    }
    return -1;
}

static bool tuicon_editor_ui_commit_search(TuiconEditor *editor) {
    size_t length = editor->input_length;
    if (editor->kind == TUICON_EDITOR_HEX && length >= 4U &&
        memcmp(editor->input, "hex:", 4U) == 0) {
        size_t input = 4U, output = 0U;
        int high = -1;
        while (input < length) {
            uint8_t byte = (uint8_t)editor->input[input++];
            int nibble;
            if (byte == (uint8_t)' ' || byte == (uint8_t)'\t' ||
                byte == (uint8_t)',' || byte == (uint8_t)'_') continue;
            if (byte == (uint8_t)'0' && input < length &&
                (editor->input[input] == 'x' || editor->input[input] == 'X') &&
                high < 0) {
                input++; continue;
            }
            nibble = tuicon_editor_ui_hex_nibble(byte);
            if (nibble < 0 || output >= sizeof(editor->search)) {
                tuicon_editor_set_status(editor,
                                         "HEX search contains an invalid byte.");
                return false;
            }
            if (high < 0) high = nibble;
            else {
                editor->search[output++] =
                    (char)((unsigned)high << 4U | (unsigned)nibble);
                high = -1;
            }
        }
        if (high >= 0 || output == 0U) {
            tuicon_editor_set_status(editor,
                                     "HEX search requires complete byte pairs.");
            return false;
        }
        editor->search_length = output;
        editor->search_is_binary = true;
        tuicon_editor_set_status(editor, "Searching for raw HEX bytes.");
        return true;
    }
    if (length >= sizeof(editor->search)) length = sizeof(editor->search) - 1U;
    if (length > 0U) memcpy(editor->search, editor->input, length);
    editor->search[length] = '\0'; editor->search_length = length;
    editor->search_is_binary = false;
    return length > 0U;
}

static size_t tuicon_editor_ui_input_previous_grapheme(
    const TuiconEditor *editor) {
    return tuicon_utf8_previous_grapheme(
        (const uint8_t *)editor->input, editor->input_length,
        editor->input_cursor);
}

static size_t tuicon_editor_ui_input_next_grapheme(
    const TuiconEditor *editor) {
    return tuicon_utf8_next_grapheme(
        (const uint8_t *)editor->input, editor->input_length,
        editor->input_cursor);
}

static TuiconAction tuicon_editor_ui_modal_action(TuiconUi *ui, TuiconEditor *editor,
                                                   const TuiconInputEvent *event) {
    (void)ui;
    if (event->key == TUICON_KEY_ESCAPE) {
        if (editor->modal == TUICON_EDITOR_MODAL_PLUGIN_TRUST) {
            return ACTION_EDITOR_PLUGIN_CANCEL;
        }
        if (editor->modal == TUICON_EDITOR_MODAL_CLOSE_DIRTY) {
            return ACTION_CLOSE_TAB_CANCEL;
        }
        if (editor->modal == TUICON_EDITOR_MODAL_FILE_CONFLICT) {
            editor->has_pending_file = false;
            editor->pending_encoding[0] = '\0';
        }
        editor->modal = TUICON_EDITOR_MODAL_NONE; return ACTION_NONE;
    }
    if (editor->modal == TUICON_EDITOR_MODAL_SETTINGS) {
        if (event->key == TUICON_KEY_F10) {
            editor->modal = TUICON_EDITOR_MODAL_NONE;
            return ACTION_NONE;
        }
        if (event->key == TUICON_KEY_UP) {
            editor->modal_field =
                editor->modal_field == 0U ?
                TUICON_EDITOR_SETTINGS_COUNT - 1U :
                editor->modal_field - 1U;
            return ACTION_NONE;
        }
        if (event->key == TUICON_KEY_DOWN) {
            editor->modal_field =
                (editor->modal_field + 1U) %
                TUICON_EDITOR_SETTINGS_COUNT;
            return ACTION_NONE;
        }
        if (event->key == TUICON_KEY_HOME) {
            editor->modal_field = 0U;
            return ACTION_NONE;
        }
        if (event->key == TUICON_KEY_END) {
            editor->modal_field =
                TUICON_EDITOR_SETTINGS_COUNT - 1U;
            return ACTION_NONE;
        }
        if (event->key == TUICON_KEY_ENTER) {
            return tuicon_editor_ui_setting_action(editor);
        }
        return ACTION_NONE;
    }
    if (editor->modal == TUICON_EDITOR_MODAL_PLUGIN_TRUST) {
        if (event->key == TUICON_KEY_PRINTABLE &&
            (event->byte == (uint8_t)'o' ||
             event->byte == (uint8_t)'O')) {
            return ACTION_EDITOR_PLUGIN_TRUST_ONCE;
        }
        if (event->key == TUICON_KEY_PRINTABLE &&
            (event->byte == (uint8_t)'a' ||
             event->byte == (uint8_t)'A')) {
            return ACTION_EDITOR_PLUGIN_TRUST_ALWAYS;
        }
        return ACTION_NONE;
    }
    if (editor->modal == TUICON_EDITOR_MODAL_CLOSE_DIRTY) {
        if (event->key == TUICON_KEY_ENTER ||
            (event->key == TUICON_KEY_PRINTABLE && (event->byte == 's' || event->byte == 'S'))) {
            return ACTION_EDITOR_SAVE_CLOSE;
        }
        if (event->key == TUICON_KEY_PRINTABLE && (event->byte == 'd' || event->byte == 'D')) {
            return ACTION_EDITOR_DISCARD_CLOSE;
        }
        return ACTION_NONE;
    }
    if (editor->modal == TUICON_EDITOR_MODAL_FILE_CONFLICT) {
        if (event->key == TUICON_KEY_ENTER ||
            (event->key == TUICON_KEY_PRINTABLE && (event->byte == 'o' || event->byte == 'O'))) {
            return ACTION_EDITOR_OVERWRITE;
        }
        if (event->key == TUICON_KEY_PRINTABLE &&
            (event->byte == 'r' || event->byte == 'R')) {
            return ACTION_EDITOR_RELOAD;
        }
        if (event->key == TUICON_KEY_PRINTABLE &&
            (event->byte == 'a' || event->byte == 'A')) {
            return ACTION_EDITOR_SAVE_AS;
        }
        return ACTION_NONE;
    }
    if (editor->modal == TUICON_EDITOR_MODAL_ENCODING_SAVE_ERROR) {
        if (event->key == TUICON_KEY_ENTER ||
            (event->key == TUICON_KEY_PRINTABLE &&
             (event->byte == 'u' || event->byte == 'U'))) {
            return ACTION_EDITOR_CONVERT_UTF8;
        }
        if (event->key == TUICON_KEY_PRINTABLE &&
            (event->byte == 'a' || event->byte == 'A')) {
            return ACTION_EDITOR_SAVE_AS;
        }
        return ACTION_NONE;
    }
    if (editor->modal == TUICON_EDITOR_MODAL_REPLACE) {
        if (event->key == TUICON_KEY_TAB ||
            event->key == TUICON_KEY_SHIFT_TAB) {
            tuicon_editor_ui_replace_switch(
                editor, editor->modal_field == 0U ? 1U : 0U);
            return ACTION_NONE;
        }
        if (event->key == TUICON_KEY_CONTROL && event->control == 1) {
            tuicon_editor_ui_replace_commit(editor);
            editor->modal = TUICON_EDITOR_MODAL_NONE;
            return ACTION_EDITOR_REPLACE_ALL;
        }
        if (event->key == TUICON_KEY_ENTER) {
            if (editor->modal_field == 0U) {
                tuicon_editor_ui_replace_switch(editor, 1U);
                return ACTION_NONE;
            }
            tuicon_editor_ui_replace_commit(editor);
            editor->modal = TUICON_EDITOR_MODAL_NONE;
            return ACTION_EDITOR_REPLACE_CURRENT;
        }
    }
    if (event->key == TUICON_KEY_PRINTABLE || event->key == TUICON_KEY_PASTE) {
        const uint8_t *text = event->text_length > 0U ?
                              event->text : &event->byte;
        size_t text_length = event->text_length > 0U ?
                             event->text_length : 1U;
        if (text_length >= sizeof(editor->input) - editor->input_length) {
            return ACTION_NONE;
        }
        memmove(editor->input + editor->input_cursor + text_length,
                editor->input + editor->input_cursor,
                editor->input_length - editor->input_cursor + 1U);
        memcpy(editor->input + editor->input_cursor, text, text_length);
        editor->input_cursor += text_length;
        editor->input_length += text_length;
        return ACTION_NONE;
    }
    if (event->key == TUICON_KEY_BACKSPACE && editor->input_cursor > 0U) {
        size_t previous =
            tuicon_editor_ui_input_previous_grapheme(editor);
        memmove(editor->input + previous,
                editor->input + editor->input_cursor,
                editor->input_length - editor->input_cursor + 1U);
        editor->input_length -= editor->input_cursor - previous;
        editor->input_cursor = previous;
        return ACTION_NONE;
    }
    if (event->key == TUICON_KEY_DELETE && editor->input_cursor < editor->input_length) {
        size_t next = tuicon_editor_ui_input_next_grapheme(editor);
        memmove(editor->input + editor->input_cursor,
                editor->input + next,
                editor->input_length - next + 1U);
        editor->input_length -= next - editor->input_cursor;
        return ACTION_NONE;
    }
    if (event->key == TUICON_KEY_LEFT && editor->input_cursor > 0U) {
        editor->input_cursor =
            tuicon_editor_ui_input_previous_grapheme(editor);
        return ACTION_NONE;
    }
    if (event->key == TUICON_KEY_RIGHT && editor->input_cursor < editor->input_length) {
        editor->input_cursor =
            tuicon_editor_ui_input_next_grapheme(editor);
        return ACTION_NONE;
    }
    if (event->key == TUICON_KEY_HOME) { editor->input_cursor = 0U; return ACTION_NONE; }
    if (event->key == TUICON_KEY_END) { editor->input_cursor = editor->input_length; return ACTION_NONE; }
    if (event->key != TUICON_KEY_ENTER) return ACTION_NONE;
    switch (editor->modal) {
    case TUICON_EDITOR_MODAL_OPEN: return ACTION_EDITOR_APPLY_OPEN;
    case TUICON_EDITOR_MODAL_SAVE_AS: return ACTION_EDITOR_APPLY_SAVE_AS;
    case TUICON_EDITOR_MODAL_FIND:
        if (!tuicon_editor_ui_commit_search(editor)) return ACTION_NONE;
        editor->modal = TUICON_EDITOR_MODAL_NONE; return ACTION_EDITOR_FIND_NEXT;
    case TUICON_EDITOR_MODAL_GOTO: return ACTION_EDITOR_APPLY_GOTO;
    case TUICON_EDITOR_MODAL_ENCODING: return ACTION_EDITOR_APPLY_OPEN;
    case TUICON_EDITOR_MODAL_COMMAND_PALETTE: return ACTION_EDITOR_REPLACE;
    case TUICON_EDITOR_MODAL_RENAME: return ACTION_APPLY_TAB_RENAME;
    case TUICON_EDITOR_MODAL_SYNTAX: return ACTION_EDITOR_APPLY_SYNTAX;
    case TUICON_EDITOR_MODAL_REPLACE:
    case TUICON_EDITOR_MODAL_CLOSE_DIRTY:
    case TUICON_EDITOR_MODAL_FILE_CONFLICT:
    case TUICON_EDITOR_MODAL_ENCODING_SAVE_ERROR:
    case TUICON_EDITOR_MODAL_SETTINGS:
    case TUICON_EDITOR_MODAL_PLUGIN_TRUST:
    case TUICON_EDITOR_MODAL_NONE: break;
    }
    return ACTION_NONE;
}

static size_t tuicon_editor_ui_mouse_offset(const TuiconUi *ui, const TuiconEditor *editor,
                                            int mouse_x, int mouse_y) {
    int panel_height = tuicon_editor_ui_diagnostic_panel_height(
        editor, ui->layout.terminal);
    int rows = ui->layout.terminal.height - 3 -
               (panel_height > 0 ? panel_height - 1 : 0);
    int row = mouse_y - ui->layout.terminal.y - 2;
    if (row < 0) row = 0;
    if (rows < 1) rows = 1;
    if (row >= rows) row = rows - 1;
    if (editor->kind == TUICON_EDITOR_HEX) {
        size_t line = editor->scroll_line + (size_t)row;
        int hex_x = ui->layout.terminal.x + 12;
        int ascii_x = hex_x + 16 * 3 + 2;
        int column;
        if (mouse_x >= ascii_x) column = mouse_x - ascii_x;
        else column = mouse_x <= hex_x ? 0 : (mouse_x - hex_x) / 3;
        if (column < 0) column = 0;
        if (column > 15) column = 15;
        {
            size_t offset = line * 16U + (size_t)column;
            return offset > editor->document.length ? editor->document.length : offset;
        }
    }
    {
        size_t line = editor->scroll_line + (size_t)row;
        int gutter = editor->line_numbers ?
                     tuicon_editor_ui_digits(tuicon_document_line_count(&editor->document)) + 2 : 0;
        int columns = ui->layout.terminal.width - 4 - gutter;
        int column = mouse_x - (ui->layout.terminal.x + 2 + gutter);
        if (column < 0) column = 0;
        if (columns < 1) columns = 1;
        if (column >= columns) column = columns - 1;
        if (line >= tuicon_document_line_count(&editor->document)) return editor->document.length;
        return tuicon_editor_offset_for_column(editor, line,
                                               editor->scroll_column + (size_t)column);
    }
}

static void tuicon_editor_ui_drag_autoscroll(
    const TuiconUi *ui, TuiconEditor *editor, int mouse_x, int mouse_y) {
    int panel_height = tuicon_editor_ui_diagnostic_panel_height(
        editor, ui->layout.terminal);
    int top = ui->layout.terminal.y + 2;
    int rows = ui->layout.terminal.height - 3 -
               (panel_height > 0 ? panel_height - 1 : 0);
    size_t line_count = tuicon_document_line_count(&editor->document);
    if (rows < 1) rows = 1;
    if (mouse_y < top) {
        if (editor->scroll_line > 0U) editor->scroll_line--;
    } else if (mouse_y >= top + rows &&
               editor->scroll_line + (size_t)rows < line_count) {
        editor->scroll_line++;
    }
    if (editor->kind == TUICON_EDITOR_TEXT) {
        int gutter = editor->line_numbers ?
                     tuicon_editor_ui_digits(line_count) + 2 : 0;
        int left = ui->layout.terminal.x + 2 + gutter;
        int right = ui->layout.terminal.x + ui->layout.terminal.width - 2;
        if (mouse_x < left) {
            if (editor->scroll_column > 0U) editor->scroll_column--;
        } else if (mouse_x >= right &&
                   editor->scroll_column < SIZE_MAX) {
            editor->scroll_column++;
        }
    }
}

static void tuicon_editor_ui_click_count(TuiconEditor *editor, int x, int y) {
    struct timespec now;
    long milliseconds = 1000L;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return;
    if (editor->last_click_x == x && editor->last_click_y == y) {
        time_t seconds = now.tv_sec - editor->last_click_time.tv_sec;
        long nanoseconds = now.tv_nsec - editor->last_click_time.tv_nsec;
        milliseconds = (long)seconds * 1000L + nanoseconds / 1000000L;
    }
    if (milliseconds >= 0L && milliseconds <= 400L) editor->click_count = editor->click_count % 3U + 1U;
    else editor->click_count = 1U;
    editor->last_click_time = now; editor->last_click_x = x; editor->last_click_y = y;
}

static bool tuicon_editor_ui_key_reveals_cursor(
    const TuiconInputEvent *event) {
    if (event == NULL || event->type != TUICON_INPUT_KEY) return false;
    if (event->key == TUICON_KEY_PRINTABLE ||
        event->key == TUICON_KEY_PASTE ||
        event->key == TUICON_KEY_ENTER ||
        event->key == TUICON_KEY_BACKSPACE ||
        event->key == TUICON_KEY_DELETE ||
        event->key == TUICON_KEY_TAB ||
        event->key == TUICON_KEY_SHIFT_TAB ||
        event->key == TUICON_KEY_LEFT ||
        event->key == TUICON_KEY_RIGHT ||
        event->key == TUICON_KEY_UP ||
        event->key == TUICON_KEY_DOWN ||
        event->key == TUICON_KEY_HOME ||
        event->key == TUICON_KEY_END ||
        event->key == TUICON_KEY_PAGE_UP ||
        event->key == TUICON_KEY_PAGE_DOWN) {
        return true;
    }
    return event->key == TUICON_KEY_CONTROL &&
           (event->control == 1U || event->control == 22U ||
            event->control == 24U || event->control == 25U ||
            event->control == 26U);
}

TuiconAction tuicon_editor_ui_input_action(TuiconUi *ui, TuiconEditor *editor,
                                           const TuiconInputEvent *event) {
    if (ui == NULL || editor == NULL || event == NULL) return ACTION_NONE;
    if (ui->new_tab_menu_open) return tuicon_ui_new_tab_menu_action(ui, event);
    if (event->type == TUICON_INPUT_MOUSE) {
        int panel_height = tuicon_editor_ui_diagnostic_panel_height(
            editor, ui->layout.terminal);
        int panel_y = ui->layout.terminal.y + ui->layout.terminal.height -
                      panel_height;
        if (event->mouse_wheel &&
            tuicon_ui_hit(&ui->layout.tab_bar,
                          event->mouse_x, event->mouse_y)) {
            return event->mouse_button == 0 ?
                   ACTION_SWITCH_TAB_PREVIOUS :
                   ACTION_SWITCH_TAB_NEXT;
        }
        if (editor->modal == TUICON_EDITOR_MODAL_SETTINGS) {
            TuiconRect settings = tuicon_editor_ui_modal_rect(
                ui->layout.status.width,
                ui->layout.status.y + ui->layout.status.height,
                editor->modal);
            if (event->mouse_wheel) {
                editor->modal_field =
                    event->mouse_button == 0 ?
                    (editor->modal_field == 0U ?
                     TUICON_EDITOR_SETTINGS_COUNT - 1U :
                     editor->modal_field - 1U) :
                    (editor->modal_field + 1U) %
                    TUICON_EDITOR_SETTINGS_COUNT;
                return ACTION_NONE;
            }
            if (event->mouse_pressed &&
                event->mouse_y >= settings.y + 4 &&
                event->mouse_y < settings.y + 4 +
                TUICON_EDITOR_SETTINGS_COUNT) {
                editor->modal_field =
                    (unsigned)(event->mouse_y - settings.y - 4);
                return tuicon_editor_ui_setting_action(editor);
            }
            return ACTION_NONE;
        }
        if (editor->modal == TUICON_EDITOR_MODAL_PLUGIN_TRUST) {
            TuiconRect warning = tuicon_editor_ui_modal_rect(
                ui->layout.status.width,
                ui->layout.status.y + ui->layout.status.height,
                editor->modal);
            if (!event->mouse_pressed ||
                !tuicon_ui_hit(&warning,
                               event->mouse_x, event->mouse_y) ||
                event->mouse_y !=
                warning.y + warning.height - 2) {
                return ACTION_NONE;
            }
            if (event->mouse_x < warning.x + 19) {
                return ACTION_EDITOR_PLUGIN_TRUST_ONCE;
            }
            if (event->mouse_x < warning.x + 54) {
                return ACTION_EDITOR_PLUGIN_TRUST_ALWAYS;
            }
            return ACTION_EDITOR_PLUGIN_CANCEL;
        }
        if (panel_height > 0 && event->mouse_y >= panel_y) {
            size_t visible = panel_height > 2 ? (size_t)(panel_height - 2) : 0U;
            size_t start = 0U;
            if (editor->lint.selected_diagnostic >= visible && visible > 0U) {
                start = editor->lint.selected_diagnostic - visible + 1U;
            }
            if (event->mouse_wheel) {
                return event->mouse_button == 0 ?
                       ACTION_EDITOR_LINT_PREVIOUS : ACTION_EDITOR_LINT_NEXT;
            }
            if (event->mouse_pressed && event->mouse_y > panel_y &&
                event->mouse_y < panel_y + panel_height - 1) {
                size_t row = (size_t)(event->mouse_y - panel_y - 1);
                if (start + row < editor->lint.diagnostic_count) {
                    editor->pending_target = start + row;
                    return ACTION_EDITOR_LINT_SELECT;
                }
            }
            return ACTION_NONE;
        }
        if (event->mouse_wheel) {
            editor->viewport_detached = true;
            if (event->mouse_button == 0) {
                editor->scroll_line = editor->scroll_line > 3U ? editor->scroll_line - 3U : 0U;
            } else {
                editor->scroll_line += 3U;
                if (editor->scroll_line >= tuicon_document_line_count(&editor->document)) {
                    editor->scroll_line = tuicon_document_line_count(&editor->document) - 1U;
                }
            }
            return ACTION_NONE;
        }
        if (editor->modal != TUICON_EDITOR_MODAL_NONE || ui->help_open) return ACTION_NONE;
        if (editor->mouse_selecting && (event->mouse_motion || !event->mouse_pressed)) {
            tuicon_editor_ui_drag_autoscroll(
                ui, editor, event->mouse_x, event->mouse_y);
            editor->pending_target = tuicon_editor_ui_mouse_offset(ui, editor, event->mouse_x, event->mouse_y);
            editor->pending_extend_selection = true; editor->pending_mouse_selection = 0U;
            if (!event->mouse_pressed) editor->mouse_selecting = false;
            return ACTION_EDITOR_SET_CURSOR;
        }
        if (!event->mouse_pressed) return ACTION_NONE;
        if (tuicon_ui_hit(&ui->layout.tab_new, event->mouse_x, event->mouse_y)) {
            return ACTION_NEW_TAB_MENU;
        }
        {
            size_t tab_index;
            for (tab_index = 0U; tab_index < TUICON_UI_TAB_CAPACITY; tab_index++) {
                if (tuicon_ui_hit(&ui->layout.tabs[tab_index], event->mouse_x, event->mouse_y)) {
                    ui->tab_target = (unsigned)tab_index;
                    return event->mouse_x >= ui->layout.tabs[tab_index].x +
                           ui->layout.tabs[tab_index].width - 2 ?
                           ACTION_CLOSE_TAB_REQUEST : ACTION_SELECT_TAB;
                }
            }
        }
        if (tuicon_ui_hit(&ui->layout.editor_top_open,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_OPEN;
        }
        if (tuicon_ui_hit(&ui->layout.editor_top_save_as,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_SAVE_AS;
        }
        if (tuicon_ui_hit(&ui->layout.editor_top_find,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_FIND;
        }
        if (tuicon_ui_hit(&ui->layout.editor_top_lines,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_TOGGLE_LINES;
        }
        if (tuicon_ui_hit(&ui->layout.editor_top_lint,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_LINT;
        }
        if (tuicon_ui_hit(&ui->layout.editor_top_settings,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_SETTINGS;
        }
        if (tuicon_ui_hit(&ui->layout.editor_top_help,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_SHOW_HELP;
        }
        if (tuicon_ui_hit(&ui->layout.terminal, event->mouse_x, event->mouse_y)) {
            size_t line = editor->scroll_line +
                          (size_t)(event->mouse_y > ui->layout.terminal.y + 2 ?
                                   event->mouse_y - ui->layout.terminal.y - 2 : 0);
            tuicon_editor_ui_click_count(editor, event->mouse_x, event->mouse_y);
            editor->pending_target = tuicon_editor_ui_mouse_offset(ui, editor, event->mouse_x, event->mouse_y);
            editor->pending_extend_selection = false;
            editor->pending_mouse_selection = editor->click_count == 2U ? 1U :
                                              editor->click_count == 3U ? 2U : 0U;
            editor->pending_target_end = line;
            editor->mouse_selecting = editor->click_count == 1U;
            return ACTION_EDITOR_SET_CURSOR;
        }
        return ACTION_NONE;
    }
    if (editor->modal != TUICON_EDITOR_MODAL_NONE) {
        return tuicon_editor_ui_modal_action(ui, editor, event);
    }
    if (event->key == TUICON_KEY_F1) { ui->help_open = !ui->help_open; return ACTION_NONE; }
    if (ui->help_open) {
        if (event->key == TUICON_KEY_ESCAPE || event->key == TUICON_KEY_ENTER) ui->help_open = false;
        return ACTION_NONE;
    }
    if (tuicon_editor_ui_key_reveals_cursor(event)) {
        editor->viewport_detached = false;
    }
    if (event->key == TUICON_KEY_F2) return ACTION_EDITOR_OPEN;
    if (event->key == TUICON_KEY_F3) return ACTION_EDITOR_SAVE_AS;
    if (event->key == TUICON_KEY_F4) return ACTION_EDITOR_FIND;
    if (event->key == TUICON_KEY_F5) return ACTION_EDITOR_TOGGLE_LINES;
    if (event->key == TUICON_KEY_F6) {
        if ((event->modifiers & TUICON_MODIFIER_SHIFT) != 0U) {
            return ACTION_EDITOR_LINT_NEXT;
        }
        if ((event->modifiers & TUICON_MODIFIER_ALT) != 0U) {
            return ACTION_EDITOR_LINT_PREVIOUS;
        }
        return ACTION_EDITOR_LINT;
    }
    if (event->key == TUICON_KEY_F7) return ACTION_RENAME_TAB;
    if (event->key == TUICON_KEY_F8) return ACTION_SWITCH_TAB_PREVIOUS;
    if (event->key == TUICON_KEY_F9) return ACTION_SWITCH_TAB_NEXT;
    if (event->key == TUICON_KEY_F10) return ACTION_EDITOR_SETTINGS;
    if (event->key == TUICON_KEY_CONTROL) {
        switch (event->control) {
        case 1: return ACTION_EDITOR_SELECT_ALL;
        case 3: return ACTION_COPY_SELECTION;
        case 6: return ACTION_EDITOR_FIND;
        case 7: return ACTION_EDITOR_GOTO;
        case 8: return ACTION_EDITOR_REPLACE;
        case 14: return ACTION_NEW_TEXT_TAB;
        case 15: return ACTION_EDITOR_OPEN;
        case 16: tuicon_editor_ui_open_modal(editor, TUICON_EDITOR_MODAL_COMMAND_PALETTE, ""); return ACTION_NONE;
        case 17: return ACTION_QUIT;
        case 18: return ACTION_FORCE_REDRAW;
        case 19:
            return (event->modifiers & TUICON_MODIFIER_SHIFT) != 0U ?
                   ACTION_EDITOR_SAVE_AS : ACTION_EDITOR_SAVE;
        case 20: return ACTION_NEW_TAB;
        case 22: return ACTION_PASTE_SELECTION;
        case 23: ui->tab_target = TUICON_UI_TAB_CAPACITY; return ACTION_CLOSE_TAB_REQUEST;
        case 24: return ACTION_EDITOR_CUT;
        case 25: return ACTION_EDITOR_REDO;
        case 26: return ACTION_EDITOR_UNDO;
        default: return ACTION_NONE;
        }
    }
    if (event->key == TUICON_KEY_PRINTABLE || event->key == TUICON_KEY_PASTE) {
        editor->pending_input_length =
            event->text_length > 0U ? event->text_length : 1U;
        if (editor->pending_input_length > sizeof(editor->pending_input)) {
            editor->pending_input_length = sizeof(editor->pending_input);
        }
        if (event->text_length > 0U) {
            memcpy(editor->pending_input, event->text,
                   editor->pending_input_length);
        } else {
            editor->pending_input[0] = event->byte;
        }
        return ACTION_EDITOR_INPUT;
    }
    if (event->key == TUICON_KEY_ENTER) return ACTION_EDITOR_NEWLINE;
    if (event->key == TUICON_KEY_BACKSPACE) return ACTION_EDITOR_BACKSPACE;
    if (event->key == TUICON_KEY_DELETE) return ACTION_EDITOR_DELETE;
    if (event->key == TUICON_KEY_INSERT) return ACTION_EDITOR_TOGGLE_INSERT;
    if (event->key == TUICON_KEY_TAB) {
        return editor->kind == TUICON_EDITOR_HEX ? ACTION_EDITOR_TOGGLE_HEX_COLUMN : ACTION_EDITOR_TAB;
    }
    if (event->key == TUICON_KEY_SHIFT_TAB) {
        return editor->kind == TUICON_EDITOR_HEX ? ACTION_EDITOR_TOGGLE_HEX_COLUMN : ACTION_EDITOR_REVERSE_TAB;
    }
    editor->pending_extend_selection = (event->modifiers & TUICON_MODIFIER_SHIFT) != 0U;
    if (event->key == TUICON_KEY_LEFT) {
        editor->pending_target_end = (event->modifiers & TUICON_MODIFIER_CTRL) != 0U ?
                                     TUICON_EDITOR_MOVE_WORD_LEFT : TUICON_EDITOR_MOVE_LEFT;
    } else if (event->key == TUICON_KEY_RIGHT) {
        editor->pending_target_end = (event->modifiers & TUICON_MODIFIER_CTRL) != 0U ?
                                     TUICON_EDITOR_MOVE_WORD_RIGHT : TUICON_EDITOR_MOVE_RIGHT;
    } else if (event->key == TUICON_KEY_UP) editor->pending_target_end = TUICON_EDITOR_MOVE_UP;
    else if (event->key == TUICON_KEY_DOWN) editor->pending_target_end = TUICON_EDITOR_MOVE_DOWN;
    else if (event->key == TUICON_KEY_HOME) {
        editor->pending_target_end = (event->modifiers & TUICON_MODIFIER_CTRL) != 0U ?
                                     TUICON_EDITOR_MOVE_DOCUMENT_HOME : TUICON_EDITOR_MOVE_HOME;
    } else if (event->key == TUICON_KEY_END) {
        editor->pending_target_end = (event->modifiers & TUICON_MODIFIER_CTRL) != 0U ?
                                     TUICON_EDITOR_MOVE_DOCUMENT_END : TUICON_EDITOR_MOVE_END;
    } else if (event->key == TUICON_KEY_PAGE_UP) editor->pending_target_end = TUICON_EDITOR_MOVE_PAGE_UP;
    else if (event->key == TUICON_KEY_PAGE_DOWN) editor->pending_target_end = TUICON_EDITOR_MOVE_PAGE_DOWN;
    else return ACTION_NONE;
    return ACTION_EDITOR_MOVE;
}
