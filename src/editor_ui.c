#include "tedit/editor_ui.h"
#include "tedit/unicode.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    TEDIT_EDITOR_COLOR_TEXT = 37,
    TEDIT_EDITOR_COLOR_MUTED = 90,
    TEDIT_EDITOR_COLOR_CYAN = 96,
    TEDIT_EDITOR_COLOR_GREEN = 92,
    TEDIT_EDITOR_COLOR_YELLOW = 93,
    TEDIT_EDITOR_COLOR_BLUE = 94,
    TEDIT_EDITOR_COLOR_MAGENTA = 95,
    TEDIT_EDITOR_COLOR_BLUE_BG = 44,
    TEDIT_EDITOR_COLOR_PANEL_BG = 40,
    TEDIT_EDITOR_COLOR_STATUS_BG = 46,
    TEDIT_EDITOR_COLOR_LINE_NUMBER = 90,
    TEDIT_EDITOR_COLOR_CONTROL = 91
};

enum { TEDIT_EDITOR_SETTINGS_COUNT = 9 };

static uint32_t tedit_editor_ui_syntax_color(TeditSyntaxStyle style) {
    switch (style) {
    case TEDIT_SYNTAX_KEYWORD: return TEDIT_EDITOR_COLOR_MAGENTA;
    case TEDIT_SYNTAX_TYPE: return TEDIT_EDITOR_COLOR_CYAN;
    case TEDIT_SYNTAX_BUILTIN: return TEDIT_EDITOR_COLOR_BLUE;
    case TEDIT_SYNTAX_STRING: return TEDIT_EDITOR_COLOR_GREEN;
    case TEDIT_SYNTAX_COMMENT: return TEDIT_EDITOR_COLOR_MUTED;
    case TEDIT_SYNTAX_NUMBER: return TEDIT_EDITOR_COLOR_YELLOW;
    case TEDIT_SYNTAX_PREPROCESSOR: return TEDIT_EDITOR_COLOR_BLUE;
    case TEDIT_SYNTAX_ERROR: return 91U;
    case TEDIT_SYNTAX_OPERATOR:
    case TEDIT_SYNTAX_NORMAL: return TEDIT_EDITOR_COLOR_TEXT;
    }
    return TEDIT_EDITOR_COLOR_TEXT;
}

static bool tedit_editor_ui_syntax_reserve_states(TeditEditor *editor, size_t capacity) {
    TeditSyntaxState *states;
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

static bool tedit_editor_ui_syntax_reserve_line(TeditEditor *editor, size_t capacity) {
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

/*
 * Copies the line that starts at *offset into the line buffer and advances
 * *offset to the start of the next line, so consecutive lines are read in one
 * pass.  Syntax work stays bounded independently from the document limit: an
 * overlong line is reported as empty and remains editable with the normal
 * text style.
 */
static bool tedit_editor_ui_syntax_copy_line(TeditEditor *editor, size_t *offset,
                                               size_t *length) {
    const TeditDocument *document = &editor->document;
    size_t limit = editor->syntax_plugin != NULL ?
                   editor->syntax_plugin->max_line_bytes :
                   TEDIT_SYNTAX_PLUGIN_MAX_LINE_BYTES;
    size_t position = *offset, copied = 0U;
    bool too_long = false;
    uint8_t block[1024];
    *length = 0U;
    if (!tedit_editor_ui_syntax_reserve_line(editor, 1U)) return false;
    while (position < document->length) {
        size_t count = tedit_document_copy(document, position, block, sizeof(block)), index = 0U;
        if (count == 0U) break;
        while (index < count && block[index] != (uint8_t)'\n' && block[index] != (uint8_t)'\r') index++;
        if (!too_long && index > limit - copied) too_long = true;
        if (!too_long && index > 0U) {
            if (!tedit_editor_ui_syntax_reserve_line(editor, copied + index)) return false;
            memcpy(editor->syntax_line_buffer + copied, block, index);
            copied += index;
        }
        position += index;
        if (index < count) {
            uint8_t next = 0U;
            position++;
            if (block[index] == (uint8_t)'\r' &&
                (index + 1U < count ? block[index + 1U] == (uint8_t)'\n' :
                 tedit_document_byte_at(document, position, &next) && next == (uint8_t)'\n')) position++;
            *offset = position;
            *length = too_long ? 0U : copied;
            return true;
        }
    }
    *offset = document->length;
    *length = too_long ? 0U : copied;
    return true;
}

/* Lexes the line at *offset from `state`; with `keep_spans` its spans become
 * current.  *offset advances to the next line. */
static bool tedit_editor_ui_syntax_lex(TeditEditor *editor, size_t *offset,
                                         TeditSyntaxState *state, bool keep_spans) {
    size_t length, count = 0U;
    const size_t capacity = sizeof(editor->syntax_spans) / sizeof(editor->syntax_spans[0]);
    if (!tedit_editor_ui_syntax_copy_line(editor, offset, &length)) return false;
    if (editor->syntax_plugin != NULL) {
        if (!tedit_syntax_plugin_tokenize(editor->syntax_plugin, editor->syntax_line_buffer, length,
                                           &state->plugin_state, editor->syntax_spans, capacity,
                                           &count)) {
            count = 0U;
        }
    } else {
        count = tedit_syntax_tokenize(&editor->syntax, editor->syntax_line_buffer, length, state,
                                      editor->syntax_spans, capacity);
    }
    if (keep_spans) editor->syntax_span_count = count;
    return true;
}

/*
 * Highlights `line`.  Lexer states are kept for every
 * TEDIT_EDITOR_SYNTAX_CHECKPOINT_LINES-th line, so memory stays a fraction of
 * the line count, and an edit only discards the checkpoints after the line it
 * changed.  Consecutive lines continue from the previous line's state.
 */
static bool tedit_editor_ui_syntax_prepare(TeditEditor *editor, size_t line) {
    const size_t step = TEDIT_EDITOR_SYNTAX_CHECKPOINT_LINES;
    size_t block = line / step, current, start, offset;
    TeditSyntaxState state;
    editor->syntax_span_count = 0U;
    if (!editor->syntax_enabled) return false;
    if (editor->syntax_document_state != editor->document.current_state) {
        size_t keep = 0U, changed_line = 0U;
        if (editor->syntax_document_state != UINT64_MAX && editor->document.edit_low != SIZE_MAX) {
            size_t low = editor->document.edit_low;
            tedit_document_offset_position(&editor->document, low > 0U ? low - 1U : 0U,
                                            &changed_line, NULL);
            keep = changed_line / step + 1U;
        }
        if (keep < editor->syntax_valid_lines) editor->syntax_valid_lines = keep;
        if (keep == 0U || editor->syntax_cursor_line > changed_line) editor->syntax_cursor_line = SIZE_MAX;
        editor->document.edit_low = SIZE_MAX;
        editor->syntax_document_state = editor->document.current_state;
    }
    if (block == SIZE_MAX || !tedit_editor_ui_syntax_reserve_states(editor, block + 1U)) return false;
    if (editor->syntax_valid_lines == 0U) {
        memset(&editor->syntax_states[0], 0, sizeof(editor->syntax_states[0]));
        editor->syntax_valid_lines = 1U;
        /* Checkpoints are rebuilt from the current text, so earlier edits are moot. */
        editor->document.edit_low = SIZE_MAX;
        editor->syntax_document_state = editor->document.current_state;
        editor->syntax_cursor_line = SIZE_MAX;
    }
    while (editor->syntax_valid_lines <= block) {
        size_t checkpoint = editor->syntax_valid_lines;
        state = editor->syntax_states[checkpoint - 1U];
        offset = tedit_document_line_start(&editor->document, (checkpoint - 1U) * step);
        for (current = 0U; current < step; current++) {
            if (!tedit_editor_ui_syntax_lex(editor, &offset, &state, false)) return false;
        }
        editor->syntax_states[checkpoint] = state;
        editor->syntax_valid_lines = checkpoint + 1U;
    }
    start = block * step;
    state = editor->syntax_states[block];
    if (editor->syntax_cursor_line != SIZE_MAX && editor->syntax_cursor_line > start &&
        editor->syntax_cursor_line <= line) {
        start = editor->syntax_cursor_line;
        state = editor->syntax_cursor_state;
    }
    offset = tedit_document_line_start(&editor->document, start);
    for (current = start; current < line; current++) {
        if (!tedit_editor_ui_syntax_lex(editor, &offset, &state, false)) return false;
    }
    editor->syntax_cursor_line = line;
    editor->syntax_cursor_state = state;
    return tedit_editor_ui_syntax_lex(editor, &offset, &state, true);
}

static int tedit_editor_ui_digits(size_t value) {
    int digits = 1;
    while (value >= 10U) { value /= 10U; digits++; }
    return digits;
}

static bool tedit_editor_ui_selected(const TeditEditor *editor, size_t start, size_t end) {
    size_t low, high;
    if (!tedit_editor_has_selection(editor)) return false;
    tedit_editor_selection_range(editor, &low, &high);
    return start < high && end > low;
}

static size_t tedit_editor_ui_wrap_rows(const TeditEditor *editor,
                                         size_t line, int columns) {
    return tedit_editor_wrap_rows(editor, line, columns > 0 ? (size_t)columns : 1U);
}

static void tedit_editor_ui_line_segment_start(
    const TeditEditor *editor, size_t line, int columns, size_t wanted_segment,
    size_t *position_out, size_t *visual_out) {
    tedit_editor_wrap_row_start(editor, line, columns > 0 ? (size_t)columns : 1U,
                                 wanted_segment, position_out, visual_out);
}

static size_t tedit_editor_ui_offset_segment(const TeditEditor *editor,
                                               size_t line, size_t offset,
                                               int columns) {
    return tedit_editor_wrap_row_of(editor, line, offset,
                                     columns > 0 ? (size_t)columns : 1U);
}

/*
 * Draws one grapheme at x, leaving out its first skip columns (scrolled past
 * the left edge).  Tabs become spaces; control characters and invalid bytes
 * become their visible placeholder, so file content never reaches the
 * terminal raw; a wide character cut by the left edge shows '<' in the cells
 * that remain.  Returns the columns drawn, or -1 when the grapheme does not
 * fit before right.
 */
static int tedit_editor_ui_draw_grapheme(
    TeditRenderer *renderer, int x, int y, int right, const uint8_t *buffer,
    size_t length, size_t width, size_t skip, uint32_t foreground,
    uint8_t attributes) {
    char placeholder[TEDIT_EDITOR_PLACEHOLDER_CAPACITY];
    size_t placeholder_width, cell;
    int start = x;
    if (buffer[0] == (uint8_t)'\t') {
        for (cell = skip; cell < width && x < right; cell++) {
            tedit_renderer_put(renderer, x++, y, ' ', foreground,
                                TEDIT_EDITOR_COLOR_PANEL_BG, attributes);
        }
        return x - start;
    }
    placeholder_width = tedit_editor_control_placeholder(buffer, length, placeholder);
    if (placeholder_width > 0U) {
        for (cell = skip; cell < placeholder_width && x < right; cell++) {
            tedit_renderer_put(renderer, x++, y, (uint32_t)(uint8_t)placeholder[cell],
                                foreground == TEDIT_EDITOR_COLOR_YELLOW ?
                                foreground : TEDIT_EDITOR_COLOR_CONTROL,
                                TEDIT_EDITOR_COLOR_PANEL_BG, attributes);
        }
        return x - start;
    }
    if (skip > 0U) {
        for (cell = skip; cell < width && x < right; cell++) {
            tedit_renderer_put(renderer, x++, y, '<', TEDIT_EDITOR_COLOR_MUTED,
                                TEDIT_EDITOR_COLOR_PANEL_BG, attributes);
        }
        return x - start;
    }
    if (width > (size_t)(right - x) ||
        !tedit_renderer_put_utf8(renderer, x, y, buffer, length, (int)width,
                                  foreground, TEDIT_EDITOR_COLOR_PANEL_BG, attributes)) {
        return -1;
    }
    return (int)width;
}

static bool tedit_editor_ui_wrap_row_location(
    const TeditEditor *editor, int columns, int row, size_t *line_out,
    size_t *segment_out) {
    size_t line = editor->scroll_line;
    size_t segment = editor->scroll_wrap_row;
    size_t line_count = tedit_document_line_count(&editor->document);
    while (row > 0 && line < line_count) {
        size_t count = tedit_editor_ui_wrap_rows(editor, line, columns);
        if (segment + 1U < count) {
            segment++;
        } else {
            size_t next = tedit_editor_next_visible_line(editor, line);
            if (next == line) break;
            line = next;
            segment = 0U;
        }
        row--;
    }
    *line_out = line;
    *segment_out = segment;
    return line < line_count;
}

static void tedit_editor_ui_scroll_wrap_forward(TeditEditor *editor,
                                                  int columns) {
    size_t count = tedit_editor_ui_wrap_rows(
        editor, editor->scroll_line, columns);
    if (editor->scroll_wrap_row + 1U < count) {
        editor->scroll_wrap_row++;
    } else {
        size_t next = tedit_editor_next_visible_line(
            editor, editor->scroll_line);
        if (next != editor->scroll_line) {
            editor->scroll_line = next;
            editor->scroll_wrap_row = 0U;
        }
    }
}

static void tedit_editor_ui_scroll_wrap_backward(TeditEditor *editor,
                                                   int columns) {
    if (editor->scroll_wrap_row > 0U) {
        editor->scroll_wrap_row--;
    } else {
        size_t previous = tedit_editor_previous_visible_line(
            editor, editor->scroll_line);
        if (previous != editor->scroll_line) {
            size_t count = tedit_editor_ui_wrap_rows(editor, previous, columns);
            editor->scroll_line = previous;
            editor->scroll_wrap_row = count - 1U;
        }
    }
}

static void tedit_editor_ui_keep_cursor_visible(TeditEditor *editor, int rows, int columns) {
    size_t line = 0U, column, visible_line, visible_rows = 0U;
    if (rows <= 0 || columns <= 0) return;
    tedit_document_offset_position(&editor->document, editor->cursor, &line, NULL);
    column = tedit_editor_line_visual_column(editor, line, editor->cursor);
    while (editor->scroll_line > 0U &&
           tedit_editor_line_is_hidden(editor, editor->scroll_line)) {
        editor->scroll_line = tedit_editor_previous_visible_line(
            editor, editor->scroll_line);
    }
    if (editor->wrap_text) {
        size_t cursor_segment = tedit_editor_ui_offset_segment(
            editor, line, editor->cursor, columns);
        size_t distance = 0U;
        editor->scroll_column = 0U;
        if (line < editor->scroll_line ||
            tedit_editor_line_is_hidden(editor, line)) {
            editor->scroll_line = line;
            editor->scroll_wrap_row =
                cursor_segment >= (size_t)rows ?
                cursor_segment - (size_t)rows + 1U : 0U;
        } else if (line == editor->scroll_line) {
            if (cursor_segment < editor->scroll_wrap_row) {
                editor->scroll_wrap_row = cursor_segment;
            } else if (cursor_segment >= editor->scroll_wrap_row +
                                      (size_t)rows) {
                editor->scroll_wrap_row = cursor_segment - (size_t)rows + 1U;
            }
        } else {
            size_t scan_line = editor->scroll_line;
            size_t scan_segment = editor->scroll_wrap_row;
            while (scan_line != line && distance < (size_t)rows) {
                size_t count = tedit_editor_ui_wrap_rows(
                    editor, scan_line, columns);
                distance += count - scan_segment;
                scan_line = tedit_editor_next_visible_line(editor, scan_line);
                if (scan_line == line || scan_line >=
                    tedit_document_line_count(&editor->document)) {
                    break;
                }
                scan_segment = 0U;
            }
            if (scan_line != line ||
                distance + cursor_segment >= (size_t)rows) {
                editor->scroll_line = line;
                editor->scroll_wrap_row =
                    cursor_segment >= (size_t)rows ?
                    cursor_segment - (size_t)rows + 1U : 0U;
            }
        }
        editor->page_rows = (size_t)rows;
        return;
    }
    editor->scroll_wrap_row = 0U;
    if (line < editor->scroll_line) {
        editor->scroll_line = line;
    } else {
        visible_line = editor->scroll_line;
        while (visible_line != line && visible_rows < (size_t)rows) {
            size_t next = tedit_editor_next_visible_line(editor, visible_line);
            if (next == visible_line) break;
            visible_line = next;
            visible_rows++;
        }
        if (visible_line != line || visible_rows >= (size_t)rows) {
            size_t count = (size_t)rows > 0U ? (size_t)rows - 1U : 0U;
            editor->scroll_line = line;
            while (count > 0U) {
                size_t previous = tedit_editor_previous_visible_line(
                    editor, editor->scroll_line);
                if (previous == editor->scroll_line) break;
                editor->scroll_line = previous;
                count--;
            }
        }
    }
    if (column < editor->scroll_column) editor->scroll_column = column;
    else if (column >= editor->scroll_column + (size_t)columns) {
        editor->scroll_column = column - (size_t)columns + 1U;
    }
    editor->page_rows = (size_t)rows;
}

static size_t tedit_editor_ui_visible_line_at_row(const TeditEditor *editor,
                                                    size_t first_line, int row) {
    size_t line = first_line;
    while (row > 0) {
        size_t next = tedit_editor_next_visible_line(editor, line);
        if (next == line) break;
        line = next;
        row--;
    }
    return line;
}

static bool tedit_editor_ui_render_wrapped_text(
    TeditEditor *editor, TeditRenderer *renderer, TeditRect rectangle,
    int *cursor_x, int *cursor_y, size_t bracket_at, size_t bracket_match,
    bool bracket_found);

static bool tedit_editor_ui_render_text(
    TeditEditor *editor, TeditRenderer *renderer, TeditRect rectangle,
    int *cursor_x, int *cursor_y) {
    size_t line_count = tedit_document_line_count(&editor->document);
    int gutter = editor->line_numbers ? tedit_editor_ui_digits(line_count) + 2 : 0;
    int left = rectangle.x + 2 + gutter;
    int right = rectangle.x + rectangle.width - 2;
    int top = rectangle.y + 2;
    int rows = rectangle.height - 3;
    int columns = right - left;
    int row;
    size_t line;
    bool cursor_found = false;
    size_t bracket_at = 0U, bracket_match = 0U;
    bool bracket_found = tedit_editor_matching_bracket(
        editor, &bracket_at, &bracket_match);
    /* Up/Down follow the displayed rows, so they need the wrap width. */
    editor->wrap_columns = columns > 0 ? (size_t)columns : 0U;
    if (!editor->viewport_detached) {
        tedit_editor_ui_keep_cursor_visible(editor, rows, columns);
    } else {
        editor->page_rows = (size_t)(rows > 0 ? rows : 1);
    }
    if (editor->wrap_text) {
        return tedit_editor_ui_render_wrapped_text(
            editor, renderer, rectangle, cursor_x, cursor_y, bracket_at,
            bracket_match, bracket_found);
    }
    line = editor->scroll_line;
    for (row = 0; row < rows; row++) {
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
            tedit_ui_text(renderer, number_x, top + row, gutter, number,
                           TEDIT_EDITOR_COLOR_LINE_NUMBER, TEDIT_EDITOR_COLOR_PANEL_BG,
                           line == 0U || editor->cursor < editor->document.length ?
                           TEDIT_ATTR_NONE : TEDIT_ATTR_BOLD);
        }
        if (editor->folding_enabled) {
            size_t end_line;
            if (tedit_editor_fold_range(editor, line, &end_line)) {
                tedit_ui_text(
                    renderer, rectangle.x + 1, top + row, 1,
                    tedit_editor_line_is_folded(editor, line) ? "+" : "-",
                    TEDIT_EDITOR_COLOR_CYAN,
                    TEDIT_EDITOR_COLOR_PANEL_BG, TEDIT_ATTR_BOLD);
            }
        }
        line_start = tedit_document_line_start(&editor->document, line);
        position = line_start;
        end = tedit_document_line_end(&editor->document, line);
        (void)tedit_editor_ui_syntax_prepare(editor, line);
        while (position < end && x < right) {
            uint8_t buffer[TEDIT_EDITOR_GRAPHEME_CAPACITY];
            size_t next, width, skip = 0U;
            uint8_t attributes;
            uint32_t foreground = TEDIT_EDITOR_COLOR_TEXT;
            bool matching_bracket;
            int drawn;
            if (!tedit_editor_grapheme_at(editor, position, end, visual, buffer,
                                           &next, &width)) break;
            if (visual + width <= editor->scroll_column) {
                visual += width; position += next; continue;
            }
            /* Partly scrolled out: draw only the visible columns so later
             * text keeps the same columns mouse mapping uses. */
            if (visual < editor->scroll_column) skip = editor->scroll_column - visual;
            attributes = tedit_editor_ui_selected(editor, position, position + next) ?
                         (uint8_t)(TEDIT_ATTR_REVERSE | TEDIT_ATTR_UNDERLINE) : TEDIT_ATTR_NONE;
            matching_bracket = bracket_found &&
                               (position == bracket_at || position == bracket_match);
            while (syntax_index < editor->syntax_span_count &&
                   editor->syntax_spans[syntax_index].start +
                   editor->syntax_spans[syntax_index].length <= position - line_start) syntax_index++;
            if (syntax_index < editor->syntax_span_count &&
                editor->syntax_spans[syntax_index].start <= position - line_start &&
                editor->syntax_spans[syntax_index].start +
                editor->syntax_spans[syntax_index].length > position - line_start) {
                foreground = tedit_editor_ui_syntax_color(editor->syntax_spans[syntax_index].style);
                if (editor->syntax_spans[syntax_index].style == TEDIT_SYNTAX_COMMENT) {
                    attributes |= TEDIT_ATTR_DIM;
                }
            }
            if (matching_bracket) {
                attributes |= (uint8_t)(TEDIT_ATTR_REVERSE | TEDIT_ATTR_BOLD);
                foreground = TEDIT_EDITOR_COLOR_YELLOW;
            }
            if (position == editor->cursor) {
                *cursor_x = x; *cursor_y = top + row; cursor_found = true;
            }
            drawn = tedit_editor_ui_draw_grapheme(renderer, x, top + row, right, buffer, next,
                                                   width, skip, foreground, attributes);
            if (drawn < 0) break;
            x += drawn;
            visual += width; position += next;
        }
        if (editor->cursor == end) {
            size_t cursor_column =
                tedit_editor_line_visual_column(editor, line, end);
            if (cursor_column >= editor->scroll_column &&
                cursor_column < editor->scroll_column +
                                (size_t)(columns > 0 ? columns : 1)) {
                *cursor_x = x < right ? x : right - 1;
                *cursor_y = top + row;
                cursor_found = true;
            }
        }
        {
            size_t next_line = tedit_editor_next_visible_line(editor, line);
            if (next_line == line) break;
            line = next_line;
        }
    }
    return cursor_found;
}

static bool tedit_editor_ui_render_wrapped_text(
    TeditEditor *editor, TeditRenderer *renderer, TeditRect rectangle,
    int *cursor_x, int *cursor_y, size_t bracket_at, size_t bracket_match,
    bool bracket_found) {
    size_t line_count = tedit_document_line_count(&editor->document);
    int gutter = editor->line_numbers ?
                 tedit_editor_ui_digits(line_count) + 2 : 0;
    int left = rectangle.x + 2 + gutter;
    int right = rectangle.x + rectangle.width - 2;
    int top = rectangle.y + 2;
    int rows = rectangle.height - 3;
    int columns = right - left;
    size_t line = editor->scroll_line;
    size_t segment = editor->scroll_wrap_row;
    int row = 0;
    bool cursor_found = false;
    if (columns < 1 || rows < 1) return false;
    while (row < rows && line < line_count) {
        size_t segment_count = tedit_editor_ui_wrap_rows(
            editor, line, columns);
        size_t line_start = tedit_document_line_start(&editor->document, line);
        size_t end = tedit_document_line_end(&editor->document, line);
        if (segment >= segment_count) {
            segment = 0U;
            editor->scroll_wrap_row = 0U;
        }
        (void)tedit_editor_ui_syntax_prepare(editor, line);
        while (segment < segment_count && row < rows) {
            size_t position, visual, syntax_index = 0U;
            int x = left;
            tedit_editor_ui_line_segment_start(
                editor, line, columns, segment, &position, &visual);
            if (segment == 0U && editor->line_numbers) {
                char number[32];
                int number_length = snprintf(number, sizeof(number), "%zu",
                                             line + 1U);
                int number_x = rectangle.x + 1 + gutter - 1 -
                               (number_length > 0 ? number_length : 0);
                if (number_x < rectangle.x + 1) number_x = rectangle.x + 1;
                tedit_ui_text(renderer, number_x, top + row, gutter, number,
                               TEDIT_EDITOR_COLOR_LINE_NUMBER,
                               TEDIT_EDITOR_COLOR_PANEL_BG,
                               line == 0U || editor->cursor < editor->document.length ?
                               TEDIT_ATTR_NONE : TEDIT_ATTR_BOLD);
            }
            if (segment == 0U && editor->folding_enabled) {
                size_t end_line;
                if (tedit_editor_fold_range(editor, line, &end_line)) {
                    tedit_ui_text(
                        renderer, rectangle.x + 1, top + row, 1,
                        tedit_editor_line_is_folded(editor, line) ? "+" : "-",
                        TEDIT_EDITOR_COLOR_CYAN, TEDIT_EDITOR_COLOR_PANEL_BG,
                        TEDIT_ATTR_BOLD);
                }
            }
            while (syntax_index < editor->syntax_span_count &&
                   editor->syntax_spans[syntax_index].start +
                   editor->syntax_spans[syntax_index].length <=
                   position - line_start) {
                syntax_index++;
            }
            while (position < end) {
                uint8_t buffer[TEDIT_EDITOR_GRAPHEME_CAPACITY];
                size_t next, width, display_width;
                uint8_t attributes;
                uint32_t foreground = TEDIT_EDITOR_COLOR_TEXT;
                bool matching_bracket;
                int drawn;
                if (!tedit_editor_grapheme_at(editor, position, end, visual,
                                               buffer, &next, &width)) {
                    break;
                }
                display_width = width > (size_t)columns ?
                                (size_t)columns : width;
                if (x != left && display_width > (size_t)(right - x)) break;
                attributes = tedit_editor_ui_selected(
                    editor, position, position + next) ?
                    (uint8_t)(TEDIT_ATTR_REVERSE | TEDIT_ATTR_UNDERLINE) :
                    TEDIT_ATTR_NONE;
                matching_bracket = bracket_found &&
                                   (position == bracket_at ||
                                    position == bracket_match);
                while (syntax_index < editor->syntax_span_count &&
                       editor->syntax_spans[syntax_index].start +
                       editor->syntax_spans[syntax_index].length <=
                       position - line_start) {
                    syntax_index++;
                }
                if (syntax_index < editor->syntax_span_count &&
                    editor->syntax_spans[syntax_index].start <=
                    position - line_start &&
                    editor->syntax_spans[syntax_index].start +
                    editor->syntax_spans[syntax_index].length >
                    position - line_start) {
                    foreground = tedit_editor_ui_syntax_color(
                        editor->syntax_spans[syntax_index].style);
                    if (editor->syntax_spans[syntax_index].style ==
                        TEDIT_SYNTAX_COMMENT) {
                        attributes |= TEDIT_ATTR_DIM;
                    }
                }
                if (matching_bracket) {
                    attributes |= (uint8_t)(TEDIT_ATTR_REVERSE |
                                            TEDIT_ATTR_BOLD);
                    foreground = TEDIT_EDITOR_COLOR_YELLOW;
                }
                if (position == editor->cursor) {
                    *cursor_x = x;
                    *cursor_y = top + row;
                    cursor_found = true;
                }
                drawn = tedit_editor_ui_draw_grapheme(
                    renderer, x, top + row, right, buffer, next, width, 0U,
                    foreground, attributes);
                if (drawn < 0) break;
                x += drawn;
                visual += width;
                position += next;
            }
            if (editor->cursor == end && segment + 1U == segment_count) {
                *cursor_x = x < right ? x : right - 1;
                *cursor_y = top + row;
                cursor_found = true;
            }
            segment++;
            row++;
        }
        {
            size_t next_line = tedit_editor_next_visible_line(editor, line);
            if (next_line == line) break;
            line = next_line;
            segment = 0U;
        }
    }
    return cursor_found;
}

static void tedit_editor_ui_hex_byte(TeditRenderer *renderer, int x, int y, uint8_t value,
                                      bool selected, bool cursor, bool high_nibble,
                                      int *cursor_x, int *cursor_y) {
    static const char digits[] = "0123456789ABCDEF";
    uint8_t attributes = selected ? (uint8_t)(TEDIT_ATTR_REVERSE | TEDIT_ATTR_UNDERLINE) :
                         TEDIT_ATTR_NONE;
    tedit_renderer_put(renderer, x, y, (uint32_t)digits[value >> 4U],
                        TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_PANEL_BG, attributes);
    tedit_renderer_put(renderer, x + 1, y, (uint32_t)digits[value & 0x0fU],
                        TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_PANEL_BG, attributes);
    if (cursor) { *cursor_x = x + (high_nibble ? 0 : 1); *cursor_y = y; }
}

static bool tedit_editor_ui_render_hex(
    TeditEditor *editor, TeditRenderer *renderer, TeditRect rectangle,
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
        tedit_ui_text(renderer, rectangle.x + 2, top + row, 8, label,
                       TEDIT_EDITOR_COLOR_LINE_NUMBER, TEDIT_EDITOR_COLOR_PANEL_BG, TEDIT_ATTR_NONE);
        for (column = 0U; column < 16U && offset + column < editor->document.length; column++) {
            uint8_t value;
            bool selected = tedit_editor_ui_selected(editor, offset + column, offset + column + 1U);
            if (!tedit_document_byte_at(&editor->document, offset + column, &value)) break;
            {
                bool cursor =
                    !editor->hex_ascii_focus &&
                    editor->cursor == offset + column;
                tedit_editor_ui_hex_byte(
                    renderer, hex_x + (int)column * 3, top + row, value,
                    selected, cursor, editor->hex_high_nibble,
                    cursor_x, cursor_y);
                if (cursor) cursor_found = true;
            }
            tedit_renderer_put(renderer, ascii_x + (int)column, top + row,
                                value >= 0x20U && value <= 0x7eU ? value : (uint32_t)'.',
                                TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_PANEL_BG,
                                selected ? (uint8_t)(TEDIT_ATTR_REVERSE | TEDIT_ATTR_UNDERLINE) :
                                TEDIT_ATTR_NONE);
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

static const char *tedit_editor_ui_modal_title(TeditEditorModal modal) {
    switch (modal) {
    case TEDIT_EDITOR_MODAL_OPEN: return " Open File ";
    case TEDIT_EDITOR_MODAL_SAVE_AS: return " Save As ";
    case TEDIT_EDITOR_MODAL_FIND: return " Find ";
    case TEDIT_EDITOR_MODAL_REPLACE: return " Find / Replace ";
    case TEDIT_EDITOR_MODAL_GOTO: return " Go To Line / Offset ";
    case TEDIT_EDITOR_MODAL_ENCODING: return " Select Encoding ";
    case TEDIT_EDITOR_MODAL_CLOSE_DIRTY: return " Unsaved Changes ";
    case TEDIT_EDITOR_MODAL_FILE_CONFLICT: return " File Changed On Disk ";
    case TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR: return " Encoding Cannot Represent Text ";
    case TEDIT_EDITOR_MODAL_COMMAND_PALETTE: return " Command Palette ";
    case TEDIT_EDITOR_MODAL_RENAME: return " Rename Tab ";
    case TEDIT_EDITOR_MODAL_SETTINGS: return " Editor Settings ";
    case TEDIT_EDITOR_MODAL_SYNTAX: return " Syntax Mode ";
    case TEDIT_EDITOR_MODAL_PLUGIN_TRUST: return " Native Plugin Security Warning ";
    case TEDIT_EDITOR_MODAL_NONE: break;
    }
    return " Editor ";
}

static TeditRect tedit_editor_ui_modal_rect(
    int columns, int rows, TeditEditorModal modal) {
    if (modal == TEDIT_EDITOR_MODAL_SETTINGS ||
        modal == TEDIT_EDITOR_MODAL_PLUGIN_TRUST) {
        return (TeditRect){
            columns / 8, rows / 6,
            columns * 3 / 4, rows * 2 / 3
        };
    }
    return (TeditRect){
        columns / 6, rows / 4,
        columns * 2 / 3, rows / 2
    };
}

static TeditRect tedit_editor_ui_footer_button(TeditRect modal, int x,
                                                 int width) {
    return (TeditRect){ modal.x + x, modal.y + modal.height - 2, width, 1 };
}

static TeditRect tedit_editor_ui_cancel_button(TeditRect modal) {
    return tedit_editor_ui_footer_button(modal, modal.width - 12, 10);
}

static void tedit_editor_ui_render_button(TeditRenderer *renderer,
                                           TeditRect button,
                                           const char *label) {
    tedit_ui_text(renderer, button.x, button.y, button.width, label,
                   TEDIT_EDITOR_COLOR_CYAN, TEDIT_EDITOR_COLOR_PANEL_BG,
                   TEDIT_ATTR_REVERSE);
}

static void tedit_editor_ui_render_footer_hint(
    TeditRenderer *renderer, TeditRect modal, int start, const char *hint) {
    int cancel_start = modal.width - 12;
    int width = cancel_start - start - 1;
    size_t length;
    if (renderer == NULL || hint == NULL || width <= 0) return;
    length = strlen(hint);
    if (length > (size_t)width) return;
    tedit_ui_text(renderer, modal.x + start, modal.y + modal.height - 2,
                   width, hint, TEDIT_EDITOR_COLOR_CYAN,
                   TEDIT_EDITOR_COLOR_PANEL_BG, TEDIT_ATTR_NONE);
}

static int tedit_editor_ui_footer_hint_start(TeditEditorModal modal) {
    switch (modal) {
    case TEDIT_EDITOR_MODAL_REPLACE: return 22;
    case TEDIT_EDITOR_MODAL_CLOSE_DIRTY: return 23;
    case TEDIT_EDITOR_MODAL_FILE_CONFLICT: return 39;
    case TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR: return 27;
    case TEDIT_EDITOR_MODAL_OPEN:
    case TEDIT_EDITOR_MODAL_SAVE_AS:
    case TEDIT_EDITOR_MODAL_FIND:
    case TEDIT_EDITOR_MODAL_GOTO:
    case TEDIT_EDITOR_MODAL_ENCODING:
    case TEDIT_EDITOR_MODAL_COMMAND_PALETTE:
    case TEDIT_EDITOR_MODAL_RENAME:
    case TEDIT_EDITOR_MODAL_SYNTAX:
        return 12;
    case TEDIT_EDITOR_MODAL_NONE:
    case TEDIT_EDITOR_MODAL_SETTINGS:
    case TEDIT_EDITOR_MODAL_PLUGIN_TRUST:
        return 2;
    }
    return 2;
}

static bool tedit_editor_ui_hit_footer_button(TeditRect modal, int x,
                                               int width, int mouse_x,
                                               int mouse_y) {
    TeditRect button = tedit_editor_ui_footer_button(modal, x, width);
    return tedit_ui_hit(&button, mouse_x, mouse_y);
}

static void tedit_editor_ui_setting_label(
    const TeditEditor *editor, unsigned index,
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
        (void)snprintf(label, capacity, "Text wrap: %s",
                       editor->kind == TEDIT_EDITOR_TEXT ?
                       (editor->wrap_text ? "On" : "Off") :
                       "Unavailable in HEX");
        break;
    case 4U:
        (void)snprintf(label, capacity, "Text folding: %s",
                       editor->kind == TEDIT_EDITOR_TEXT ?
                       (editor->folding_enabled ? "On" : "Off") : "Unavailable in HEX");
        break;
    case 5U:
        (void)snprintf(label, capacity, "Syntax mode: %s", syntax_name);
        break;
    case 6U:
        (void)snprintf(label, capacity,
                       "Load declarative syntax definition (.tedit-syntax)");
        break;
    case 7U:
        (void)snprintf(label, capacity,
                       "Load native syntax plugin (.so) [UNSAFE]");
        break;
    case 8U:
        (void)snprintf(label, capacity, "Close settings (or click Cancel)");
        break;
    default:
        if (capacity > 0U) label[0] = '\0';
        break;
    }
}

static TeditAction tedit_editor_ui_setting_action(
    TeditEditor *editor) {
    switch (editor->modal_field) {
    case 0U: return ACTION_EDITOR_TOGGLE_LINES;
    case 1U: return ACTION_EDITOR_TOGGLE_AUTO_INDENT;
    case 2U: return ACTION_EDITOR_TOGGLE_INSERT;
    case 3U: return ACTION_EDITOR_TOGGLE_WRAP;
    case 4U: return ACTION_EDITOR_TOGGLE_FOLDING;
    case 5U: return ACTION_EDITOR_SYNTAX_SELECT;
    case 6U: return ACTION_EDITOR_LOAD_SYNTAX_DEFINITION;
    case 7U: return ACTION_EDITOR_LOAD_SYNTAX_PLUGIN;
    case 8U:
        editor->modal = TEDIT_EDITOR_MODAL_NONE;
        return ACTION_NONE;
    default: return ACTION_NONE;
    }
}

static int tedit_editor_ui_input_columns_between(
    const TeditEditor *editor, size_t start, size_t end) {
    size_t offset = start;
    int columns = 0;
    while (offset < end) {
        size_t next = tedit_utf8_next_grapheme(
            (const uint8_t *)editor->input, end, offset);
        int width;
        if (next <= offset) {
            offset++;
            columns++;
            continue;
        }
        if (next - offset > TEDIT_CELL_UTF8_CAPACITY) {
            offset = next;
            columns++;
            continue;
        }
        width = tedit_utf8_grapheme_width(
            (const uint8_t *)editor->input + offset, next - offset);
        columns += width > 0 ? width : 1;
        offset = next;
    }
    return columns;
}

static size_t tedit_editor_ui_input_visible_start(
    const TeditEditor *editor, int available_columns) {
    const uint8_t *input = (const uint8_t *)editor->input;
    size_t start = editor->input_cursor;
    int columns = 0;
    if (available_columns < 1) return start;
    while (start > 0U) {
        size_t previous = tedit_utf8_previous_grapheme(
            input, editor->input_length, start);
        int width = tedit_editor_ui_input_columns_between(
            editor, previous, start);
        if (width < 1) width = 1;
        if (columns > available_columns - width) break;
        columns += width;
        start = previous;
    }
    return start;
}

static void tedit_editor_ui_render_modal(TeditEditor *editor, TeditRenderer *renderer,
                                          int *cursor_x, int *cursor_y, bool *show_cursor) {
    TeditRect modal = tedit_editor_ui_modal_rect(
        renderer->columns, renderer->rows, editor->modal);
    TeditRect input = {
        modal.x + 2, modal.y + 4, modal.width - 4, 1
    };
    const char *description = "";
    const char *footer = "Enter: apply  Esc: cancel";
    if (editor->modal == TEDIT_EDITOR_MODAL_NONE) return;
    tedit_ui_box(renderer, modal, tedit_editor_ui_modal_title(editor->modal), true);
    if (editor->modal == TEDIT_EDITOR_MODAL_SETTINGS) {
        size_t visible = modal.height > 6 ?
                         (size_t)(modal.height - 6) : 0U;
        size_t start = 0U, row;
        if ((size_t)editor->modal_field >= visible && visible > 0U) {
            start = (size_t)editor->modal_field - visible + 1U;
        }
        tedit_ui_text(
            renderer, modal.x + 2, modal.y + 2, modal.width - 4,
            "Up/Down selects; Enter applies. Loaded syntax extensions are available process-wide.",
            TEDIT_EDITOR_COLOR_CYAN, TEDIT_EDITOR_COLOR_PANEL_BG,
            TEDIT_ATTR_NONE);
        for (row = 0U; row < visible &&
             start + row < TEDIT_EDITOR_SETTINGS_COUNT; row++) {
            char label[160];
            unsigned option = (unsigned)(start + row);
            tedit_editor_ui_setting_label(
                editor, option, label, sizeof(label));
            tedit_ui_text(
                renderer, modal.x + 3, modal.y + 4 + (int)row,
                modal.width - 6, label,
                option == 7U ? TEDIT_EDITOR_COLOR_YELLOW :
                TEDIT_EDITOR_COLOR_TEXT,
                TEDIT_EDITOR_COLOR_PANEL_BG,
                option == editor->modal_field ?
                (uint8_t)(TEDIT_ATTR_REVERSE | TEDIT_ATTR_UNDERLINE) :
                TEDIT_ATTR_NONE);
        }
        tedit_editor_ui_render_footer_hint(
            renderer, modal, 2,
            "Enter/click: apply  Home/End: first/last");
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_cancel_button(modal), "[ Cancel ]");
        *show_cursor = false;
        return;
    }
    if (editor->modal == TEDIT_EDITOR_MODAL_PLUGIN_TRUST) {
        tedit_ui_text(
            renderer, modal.x + 2, modal.y + 2, modal.width - 4,
            "A native .so executes arbitrary code inside TEDIT with your user permissions.",
            91U, TEDIT_EDITOR_COLOR_PANEL_BG, TEDIT_ATTR_BOLD);
        tedit_ui_text(
            renderer, modal.x + 2, modal.y + 4, modal.width - 4,
            "Only approve a plugin you obtained from a source you trust:",
            TEDIT_EDITOR_COLOR_YELLOW, TEDIT_EDITOR_COLOR_PANEL_BG,
            TEDIT_ATTR_NONE);
        tedit_ui_text(
            renderer, modal.x + 2, modal.y + 5, modal.width - 4,
            editor->pending_path, TEDIT_EDITOR_COLOR_TEXT,
            TEDIT_EDITOR_COLOR_PANEL_BG, TEDIT_ATTR_NONE);
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 2, 8), "[ Once ]");
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 12, 9), "[ Always ]");
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_cancel_button(modal), "[ Cancel ]");
        *show_cursor = false;
        return;
    }
    switch (editor->modal) {
    case TEDIT_EDITOR_MODAL_OPEN: description = "Enter a file path. Text and binary mode are detected safely."; break;
    case TEDIT_EDITOR_MODAL_SAVE_AS: description = "Enter the destination path for an atomic save."; break;
    case TEDIT_EDITOR_MODAL_FIND: description = "Literal UTF-8 search; Enter finds the next match."; break;
    case TEDIT_EDITOR_MODAL_REPLACE:
        description = "Enter literal UTF-8 find and replacement text.";
        footer = "Tab: field  Enter: replace  Ctrl+A: all";
        break;
    case TEDIT_EDITOR_MODAL_GOTO:
        description = editor->kind == TEDIT_EDITOR_HEX ?
                      "Enter a decimal or 0x-prefixed byte offset." :
                      "Enter a one-based line number.";
        break;
    case TEDIT_EDITOR_MODAL_ENCODING: description = "Encoding is ambiguous. Enter an iconv encoding such as WINDOWS-1254."; break;
    case TEDIT_EDITOR_MODAL_CLOSE_DIRTY:
        description = "This document has unsaved changes.";
        footer = "S/Enter: save  D: discard";
        break;
    case TEDIT_EDITOR_MODAL_FILE_CONFLICT:
        description = "The file changed outside TEDIT. Choose how to resolve the conflict.";
        footer = "Enter/A: save as  O: overwrite  R: reload";
        break;
    case TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR:
        description = "New characters cannot be represented in the original encoding.";
        footer = "U: UTF-8  A: Save As";
        break;
    case TEDIT_EDITOR_MODAL_COMMAND_PALETTE:
        description = "Commands: open, save, save-as, settings, lines, lint, find, goto, syntax:<id|auto|none>.";
        break;
    case TEDIT_EDITOR_MODAL_RENAME: description = "Enter a visible name for this tab."; break;
    case TEDIT_EDITOR_MODAL_SYNTAX:
        description = "Enter auto, none, c, cpp, python, markdown, or a loaded extension ID.";
        break;
    case TEDIT_EDITOR_MODAL_SETTINGS:
    case TEDIT_EDITOR_MODAL_PLUGIN_TRUST:
    case TEDIT_EDITOR_MODAL_NONE: break;
    }
    tedit_ui_text(renderer, modal.x + 2, modal.y + 2, modal.width - 4, description,
                   TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_PANEL_BG, TEDIT_ATTR_NONE);
    if (editor->modal == TEDIT_EDITOR_MODAL_REPLACE) {
        TeditRect find_input = input;
        TeditRect replace_input = input;
        int active_width = input.width - 9;
        size_t visible_start =
            tedit_editor_ui_input_visible_start(editor, active_width - 1);
        const char *find_text = editor->modal_field == 0U ?
                                editor->input + visible_start : editor->search;
        const char *replace_text = editor->modal_field == 1U ?
                                   editor->input + visible_start : editor->replacement;
        replace_input.y += 2;
        tedit_ui_fill(renderer, find_input, TEDIT_EDITOR_COLOR_TEXT,
                       TEDIT_EDITOR_COLOR_BLUE_BG);
        tedit_ui_fill(renderer, replace_input, TEDIT_EDITOR_COLOR_TEXT,
                       TEDIT_EDITOR_COLOR_BLUE_BG);
        tedit_ui_text(renderer, find_input.x, find_input.y, 9, "Find: ",
                       TEDIT_EDITOR_COLOR_YELLOW, TEDIT_EDITOR_COLOR_BLUE_BG,
                       editor->modal_field == 0U ? TEDIT_ATTR_BOLD : TEDIT_ATTR_NONE);
        tedit_ui_text(renderer, find_input.x + 9, find_input.y,
                       find_input.width - 9, find_text,
                       TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_BLUE_BG,
                       TEDIT_ATTR_NONE);
        tedit_ui_text(renderer, replace_input.x, replace_input.y, 9, "Replace: ",
                       TEDIT_EDITOR_COLOR_YELLOW, TEDIT_EDITOR_COLOR_BLUE_BG,
                       editor->modal_field == 1U ? TEDIT_ATTR_BOLD : TEDIT_ATTR_NONE);
        tedit_ui_text(renderer, replace_input.x + 9, replace_input.y,
                       replace_input.width - 9, replace_text,
                       TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_BLUE_BG,
                       TEDIT_ATTR_NONE);
        *cursor_x = input.x + 9 +
                    tedit_editor_ui_input_columns_between(
                        editor, visible_start, editor->input_cursor);
        if (*cursor_x >= input.x + input.width) *cursor_x = input.x + input.width - 1;
        *cursor_y = editor->modal_field == 0U ? find_input.y : replace_input.y;
        *show_cursor = true;
    } else if (editor->modal != TEDIT_EDITOR_MODAL_CLOSE_DIRTY &&
        editor->modal != TEDIT_EDITOR_MODAL_FILE_CONFLICT &&
        editor->modal != TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR) {
        int active_width = input.width - 2;
        size_t visible_start =
            tedit_editor_ui_input_visible_start(editor, active_width - 1);
        tedit_ui_fill(renderer, input, TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_BLUE_BG);
        tedit_ui_text(renderer, input.x, input.y, input.width, "> ",
                       TEDIT_EDITOR_COLOR_YELLOW, TEDIT_EDITOR_COLOR_BLUE_BG, TEDIT_ATTR_BOLD);
        tedit_ui_text(renderer, input.x + 2, input.y, input.width - 2,
                       editor->input + visible_start,
                       TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_BLUE_BG, TEDIT_ATTR_NONE);
        *cursor_x = input.x + 2 +
                    tedit_editor_ui_input_columns_between(
                        editor, visible_start, editor->input_cursor);
        if (*cursor_x >= input.x + input.width) *cursor_x = input.x + input.width - 1;
        *cursor_y = input.y; *show_cursor = true;
    } else {
        *show_cursor = false;
    }
    tedit_editor_ui_render_footer_hint(
        renderer, modal,
        tedit_editor_ui_footer_hint_start(editor->modal), footer);
    switch (editor->modal) {
    case TEDIT_EDITOR_MODAL_REPLACE:
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 2, 11),
            "[ Replace ]");
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 14, 7),
            "[ All ]");
        break;
    case TEDIT_EDITOR_MODAL_CLOSE_DIRTY:
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 2, 8), "[ Save ]");
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 11, 11),
            "[ Discard ]");
        break;
    case TEDIT_EDITOR_MODAL_FILE_CONFLICT:
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 2, 13),
            "[ Overwrite ]");
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 16, 10),
            "[ Reload ]");
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 27, 11),
            "[ Save As ]");
        break;
    case TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR:
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 2, 12),
            "[ UTF-8 ]");
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 15, 11),
            "[ Save As ]");
        break;
    case TEDIT_EDITOR_MODAL_NONE:
    case TEDIT_EDITOR_MODAL_OPEN:
    case TEDIT_EDITOR_MODAL_SAVE_AS:
    case TEDIT_EDITOR_MODAL_FIND:
    case TEDIT_EDITOR_MODAL_GOTO:
    case TEDIT_EDITOR_MODAL_ENCODING:
    case TEDIT_EDITOR_MODAL_COMMAND_PALETTE:
    case TEDIT_EDITOR_MODAL_RENAME:
    case TEDIT_EDITOR_MODAL_SETTINGS:
    case TEDIT_EDITOR_MODAL_SYNTAX:
    case TEDIT_EDITOR_MODAL_PLUGIN_TRUST:
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_footer_button(modal, 2, 9),
            "[ Apply ]");
        break;
    }
    tedit_editor_ui_render_button(
        renderer, tedit_editor_ui_cancel_button(modal), "[ Cancel ]");
}

static int tedit_editor_ui_diagnostic_panel_height(const TeditEditor *editor,
                                                     TeditRect terminal) {
    if (editor->lint.state == TEDIT_LINT_IDLE ||
        (editor->lint.state != TEDIT_LINT_RUNNING &&
         editor->lint.diagnostic_count == 0U) ||
        terminal.height < 9) return 0;
    return terminal.height > 12 ? 6 : 4;
}

static void tedit_editor_ui_render_diagnostics(TeditEditor *editor,
                                                 TeditRenderer *renderer,
                                                 TeditRect panel) {
    char title[96], line[512];
    size_t visible = panel.height > 2 ? (size_t)(panel.height - 2) : 0U;
    size_t start = 0U, row;
    if (editor->lint.selected_diagnostic >= visible && visible > 0U) {
        start = editor->lint.selected_diagnostic - visible + 1U;
    }
    (void)snprintf(title, sizeof(title), " Diagnostics: %zu%s ",
                   editor->lint.diagnostic_count,
                   editor->lint.state == TEDIT_LINT_RUNNING ? " (running)" : "");
    tedit_ui_box(renderer, panel, title, true);
    for (row = 0U; row < visible && start + row < editor->lint.diagnostic_count; row++) {
        const TeditDiagnostic *diagnostic =
            &editor->lint.diagnostics[start + row];
        const char *severity = diagnostic->severity == TEDIT_LINT_ERROR ? "error" :
                               diagnostic->severity == TEDIT_LINT_WARNING ? "warn" :
                               "note";
        uint8_t foreground = diagnostic->severity == TEDIT_LINT_ERROR ? 91U :
                             diagnostic->severity == TEDIT_LINT_WARNING ?
                             TEDIT_EDITOR_COLOR_YELLOW : TEDIT_EDITOR_COLOR_CYAN;
        uint8_t attributes = start + row == editor->lint.selected_diagnostic ?
                             TEDIT_ATTR_REVERSE : TEDIT_ATTR_NONE;
        (void)snprintf(line, sizeof(line), "%s %zu:%zu  %s",
                       severity, diagnostic->line, diagnostic->column,
                       diagnostic->message);
        tedit_ui_text(renderer, panel.x + 1, panel.y + 1 + (int)row,
                       panel.width - 2, line, foreground,
                       TEDIT_EDITOR_COLOR_PANEL_BG, attributes);
    }
    if (editor->lint.state == TEDIT_LINT_RUNNING &&
        editor->lint.diagnostic_count == 0U && visible > 0U) {
        tedit_ui_text(renderer, panel.x + 1, panel.y + 1, panel.width - 2,
                       "External linter is running...",
                       TEDIT_EDITOR_COLOR_CYAN, TEDIT_EDITOR_COLOR_PANEL_BG,
                       TEDIT_ATTR_NONE);
    }
}

static bool tedit_editor_ui_render_toolbar_item(
    TeditRenderer *renderer, int *x, const char *label,
    TeditRect *rectangle, uint8_t foreground) {
    size_t label_length;
    int width;
    if (renderer == NULL || x == NULL || label == NULL ||
        rectangle == NULL) {
        return false;
    }
    *rectangle = (TeditRect){ 0, 0, 0, 0 };
    label_length = strlen(label);
    if (label_length > (size_t)INT_MAX) return false;
    width = (int)label_length;
    if (width <= 0 || *x < 0 || *x > renderer->columns - width) {
        return false;
    }
    *rectangle = (TeditRect){ *x, 1, width, 1 };
    tedit_ui_text(renderer, *x, 1, width, label, foreground,
                   TEDIT_EDITOR_COLOR_BLUE_BG, TEDIT_ATTR_NONE);
    *x += width + 1;
    return true;
}

void tedit_editor_ui_render(TeditUi *ui, TeditEditor *editor, TeditRenderer *renderer,
                             const TeditTabLabel *tabs, size_t tab_count, size_t active_tab) {
    char title[160], status[512];
    size_t line = 0U, column = 0U, selection_start = 0U, selection_end = 0U;
    int cursor_x = 0, cursor_y = 0, toolbar_x = 0;
    int diagnostic_height;
    TeditRect content;
    bool show_cursor;
    tedit_renderer_clear(renderer, TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_PANEL_BG);
    tedit_ui_calculate_layout(&ui->layout, renderer->columns, renderer->rows);
    if (ui->layout.too_small) {
        tedit_ui_text(renderer, 1, 1, renderer->columns - 2,
                       "Terminal too small. Resize to at least 32x10.",
                       TEDIT_EDITOR_COLOR_YELLOW, TEDIT_EDITOR_COLOR_PANEL_BG, TEDIT_ATTR_BOLD);
        tedit_renderer_set_cursor(renderer, false, 0, 0, ui->cursor_style); return;
    }
    tedit_ui_fill(renderer, (TeditRect){ 0, 0, renderer->columns, 2 },
                   TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_BLUE_BG);
    tedit_ui_text(renderer, 1, 0, renderer->columns - 2, "TEDIT",
                   TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_BLUE_BG, TEDIT_ATTR_BOLD);
    tedit_ui_render_tabs(ui, renderer, tabs, tab_count, active_tab);
    if (tedit_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F2 Open]", &ui->layout.editor_top_open,
            TEDIT_EDITOR_COLOR_TEXT) &&
        tedit_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F3 SaveAs]",
            &ui->layout.editor_top_save_as, TEDIT_EDITOR_COLOR_TEXT) &&
        tedit_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F4 Find]", &ui->layout.editor_top_find,
            TEDIT_EDITOR_COLOR_TEXT) &&
        tedit_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F5 Lines]", &ui->layout.editor_top_lines,
            editor->line_numbers ? TEDIT_EDITOR_COLOR_YELLOW :
            TEDIT_EDITOR_COLOR_TEXT) &&
        tedit_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F6 Lint]", &ui->layout.editor_top_lint,
            TEDIT_EDITOR_COLOR_TEXT) &&
        tedit_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F10 Setup]",
            &ui->layout.editor_top_settings, TEDIT_EDITOR_COLOR_TEXT) &&
        tedit_editor_ui_render_toolbar_item(
            renderer, &toolbar_x, "[F1 Help]", &ui->layout.editor_top_help,
            TEDIT_EDITOR_COLOR_TEXT)) {
        static const char *const extras[] = {
            "[F7 Name]", "[F8/F9 Tabs]", "[Ctrl+N/T/W]"
        };
        size_t extra_index;
        for (extra_index = 0U;
             extra_index < sizeof(extras) / sizeof(extras[0]);
             extra_index++) {
            TeditRect unused;
            if (!tedit_editor_ui_render_toolbar_item(
                    renderer, &toolbar_x, extras[extra_index], &unused,
                    TEDIT_EDITOR_COLOR_TEXT)) {
                break;
            }
        }
    }
    (void)snprintf(title, sizeof(title), " %s  [%s editor] ",
                   tabs[active_tab].title, editor->kind == TEDIT_EDITOR_HEX ? "HEX" : "text");
    tedit_ui_box(renderer, ui->layout.terminal, title, true);
    content = ui->layout.terminal;
    diagnostic_height = tedit_editor_ui_diagnostic_panel_height(
        editor, ui->layout.terminal);
    if (diagnostic_height > 0) content.height -= diagnostic_height - 1;
    if (editor->kind == TEDIT_EDITOR_HEX) {
        show_cursor = tedit_editor_ui_render_hex(
            editor, renderer, content, &cursor_x, &cursor_y);
    } else {
        show_cursor = tedit_editor_ui_render_text(
            editor, renderer, content, &cursor_x, &cursor_y);
    }
    if (diagnostic_height > 0) {
        TeditRect panel = {
            ui->layout.terminal.x + 1,
            ui->layout.terminal.y + ui->layout.terminal.height - diagnostic_height,
            ui->layout.terminal.width - 2,
            diagnostic_height
        };
        tedit_editor_ui_render_diagnostics(editor, renderer, panel);
    }
    tedit_document_offset_position(&editor->document, editor->cursor, &line, &column);
    if (editor->kind == TEDIT_EDITOR_TEXT) {
        column = tedit_editor_line_visual_column(
            editor, line, editor->cursor);
    }
    if (tedit_editor_has_selection(editor)) {
        tedit_editor_selection_range(editor, &selection_start, &selection_end);
    }
    tedit_ui_fill(renderer, ui->layout.status,
                   TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_STATUS_BG);
    (void)snprintf(status, sizeof(status), "%s%s  %s  %.320s  %.48s  %s: %zu  %s: %zu%s",
                   tedit_document_is_dirty(&editor->document) ? "MODIFIED  " : "",
                   editor->file.read_only ? "READ-ONLY  " : "",
                   editor->kind == TEDIT_EDITOR_HEX ? "HEX" : "TEXT",
                   editor->file.has_path ? editor->file.display_path : "[No Name]",
                   editor->file.encoding,
                   editor->kind == TEDIT_EDITOR_HEX ? "Offset" : "Ln",
                   editor->kind == TEDIT_EDITOR_HEX ? editor->cursor : line + 1U,
                   editor->kind == TEDIT_EDITOR_HEX ? "Byte" : "Col",
                   editor->kind == TEDIT_EDITOR_HEX ? editor->document.length : column + 1U,
                   selection_end > selection_start ? "  SELECTED" : "");
    tedit_ui_text(renderer, 1, ui->layout.status.y, renderer->columns - 2, status,
                   TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_STATUS_BG, TEDIT_ATTR_BOLD);
    if (selection_end > selection_start) {
        if (editor->kind == TEDIT_EDITOR_TEXT) {
            size_t graphemes = tedit_editor_selection_graphemes(editor);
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
    tedit_ui_text(renderer, 1, ui->layout.status.y + 1, renderer->columns - 2, status,
                   TEDIT_EDITOR_COLOR_TEXT, TEDIT_EDITOR_COLOR_STATUS_BG, TEDIT_ATTR_NONE);
    if (ui->help_open) {
        static const char *const help_lines[] = {
            "FILES       Ctrl+O browser | Ctrl+S save | Ctrl+Shift+S Save As",
            "SEARCH      Ctrl+F find | Enter next | Ctrl+H replace | Ctrl+G line/offset",
            "EDIT        Ctrl+Z/Y undo/redo | Ctrl+X/C/V cut/copy/paste | Ctrl+A all",
            "SELECTION   Shift+arrows | drag | double-click word | triple-click line",
            "MOVEMENT    Arrows/Home/End/Page | Ctrl+arrows words | Ctrl+Home/End doc",
            "VIEW        Wheel inspects independently | typing/movement returns to cursor",
            "LAYOUT      F5 line numbers | Ctrl+- fold | click +/- in the gutter",
            "ANALYSIS    F6 lint | Shift/Alt+F6 diagnostics | Ctrl+P commands",
            "WORKSPACE   Ctrl+N text | Ctrl+T serial | Ctrl+W close | F8/F9/wheel",
            "SETTINGS    F10 settings | syntax choice | syntax extension loaders",
            "SECURITY    Definitions are data; native .so plugins run arbitrary code"
        };
        TeditRect modal = { 1, renderer->rows / 6,
                             renderer->columns - 2,
                             renderer->rows * 2 / 3 };
        size_t help_index;
        size_t visible = modal.height > 3 ?
                         (size_t)(modal.height - 3) : 0U;
        tedit_ui_box(renderer, modal, " Editor Help ", true);
        for (help_index = 0U;
             help_index < sizeof(help_lines) / sizeof(help_lines[0]) &&
             help_index < visible; help_index++) {
            tedit_ui_text(
                renderer, modal.x + 2,
                modal.y + 1 + (int)help_index,
                modal.width - 4, help_lines[help_index],
                help_index == 0U ? TEDIT_EDITOR_COLOR_CYAN :
                help_index == 10U ? TEDIT_EDITOR_COLOR_YELLOW :
                TEDIT_EDITOR_COLOR_TEXT,
                TEDIT_EDITOR_COLOR_PANEL_BG, TEDIT_ATTR_NONE);
        }
        tedit_editor_ui_render_footer_hint(
            renderer, modal, 2, "Esc, Enter, or F1 closes help.");
        tedit_editor_ui_render_button(
            renderer, tedit_editor_ui_cancel_button(modal), "[ Cancel ]");
        show_cursor = false;
    }
    tedit_editor_ui_render_modal(editor, renderer, &cursor_x, &cursor_y, &show_cursor);
    tedit_ui_render_new_tab_menu(ui, renderer);
    if (ui->new_tab_menu_open) show_cursor = false;
    if (editor->modal != TEDIT_EDITOR_MODAL_NONE) {
        show_cursor = editor->modal != TEDIT_EDITOR_MODAL_CLOSE_DIRTY &&
                      editor->modal != TEDIT_EDITOR_MODAL_FILE_CONFLICT &&
                      editor->modal != TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR &&
                      editor->modal != TEDIT_EDITOR_MODAL_SETTINGS &&
                      editor->modal != TEDIT_EDITOR_MODAL_PLUGIN_TRUST;
    }
    if (ui->suppress_cursor) show_cursor = false;
    tedit_renderer_set_cursor(renderer, show_cursor, cursor_x, cursor_y, ui->cursor_style);
}

static void tedit_editor_ui_open_modal(TeditEditor *editor, TeditEditorModal modal,
                                        const char *initial) {
    size_t length = initial != NULL ? strlen(initial) : 0U;
    if (length >= sizeof(editor->input)) length = sizeof(editor->input) - 1U;
    editor->modal = modal; editor->input_length = length; editor->input_cursor = length;
    if (length > 0U) memcpy(editor->input, initial, length);
    editor->input[length] = '\0';
}

static void tedit_editor_ui_replace_commit(TeditEditor *editor) {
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

static void tedit_editor_ui_replace_switch(TeditEditor *editor,
                                            unsigned field) {
    const char *source;
    size_t length;
    tedit_editor_ui_replace_commit(editor);
    editor->modal_field = field;
    source = field == 0U ? editor->search : editor->replacement;
    length = field == 0U ? editor->search_length : editor->replacement_length;
    if (length >= sizeof(editor->input)) length = sizeof(editor->input) - 1U;
    if (length > 0U) memcpy(editor->input, source, length);
    editor->input[length] = '\0';
    editor->input_length = length; editor->input_cursor = length;
}

static int tedit_editor_ui_hex_nibble(uint8_t byte) {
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

static bool tedit_editor_ui_commit_search(TeditEditor *editor) {
    size_t length = editor->input_length;
    if (editor->kind == TEDIT_EDITOR_HEX && length >= 4U &&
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
            nibble = tedit_editor_ui_hex_nibble(byte);
            if (nibble < 0 || output >= sizeof(editor->search)) {
                tedit_editor_set_status(editor,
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
            tedit_editor_set_status(editor,
                                     "HEX search requires complete byte pairs.");
            return false;
        }
        editor->search_length = output;
        editor->search_is_binary = true;
        tedit_editor_set_status(editor, "Searching for raw HEX bytes.");
        return true;
    }
    if (length >= sizeof(editor->search)) length = sizeof(editor->search) - 1U;
    if (length > 0U) memcpy(editor->search, editor->input, length);
    editor->search[length] = '\0'; editor->search_length = length;
    editor->search_is_binary = false;
    return length > 0U;
}

static size_t tedit_editor_ui_input_previous_grapheme(
    const TeditEditor *editor) {
    return tedit_utf8_previous_grapheme(
        (const uint8_t *)editor->input, editor->input_length,
        editor->input_cursor);
}

static size_t tedit_editor_ui_input_next_grapheme(
    const TeditEditor *editor) {
    return tedit_utf8_next_grapheme(
        (const uint8_t *)editor->input, editor->input_length,
        editor->input_cursor);
}

static TeditAction tedit_editor_ui_cancel_modal(TeditEditor *editor) {
    if (editor->modal == TEDIT_EDITOR_MODAL_PLUGIN_TRUST) {
        return ACTION_EDITOR_PLUGIN_CANCEL;
    }
    if (editor->modal == TEDIT_EDITOR_MODAL_CLOSE_DIRTY) {
        return ACTION_CLOSE_TAB_CANCEL;
    }
    if (editor->modal == TEDIT_EDITOR_MODAL_FILE_CONFLICT ||
        editor->modal == TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR) {
        /* These dialogs belong to a save that may be part of closing a tab or
         * quitting; cancelling them must abandon that pending close too. */
        editor->has_pending_file = false;
        editor->pending_encoding[0] = '\0';
        editor->modal = TEDIT_EDITOR_MODAL_NONE;
        return ACTION_CLOSE_TAB_CANCEL;
    }
    editor->modal = TEDIT_EDITOR_MODAL_NONE;
    return ACTION_NONE;
}

static TeditAction tedit_editor_ui_submit_modal(TeditEditor *editor) {
    switch (editor->modal) {
    case TEDIT_EDITOR_MODAL_OPEN: return ACTION_EDITOR_APPLY_OPEN;
    case TEDIT_EDITOR_MODAL_SAVE_AS: return ACTION_EDITOR_APPLY_SAVE_AS;
    case TEDIT_EDITOR_MODAL_FIND:
        if (!tedit_editor_ui_commit_search(editor)) return ACTION_NONE;
        editor->modal = TEDIT_EDITOR_MODAL_NONE;
        return ACTION_EDITOR_FIND_NEXT;
    case TEDIT_EDITOR_MODAL_GOTO: return ACTION_EDITOR_APPLY_GOTO;
    case TEDIT_EDITOR_MODAL_ENCODING: return ACTION_EDITOR_APPLY_OPEN;
    case TEDIT_EDITOR_MODAL_COMMAND_PALETTE: return ACTION_EDITOR_REPLACE;
    case TEDIT_EDITOR_MODAL_RENAME: return ACTION_APPLY_TAB_RENAME;
    case TEDIT_EDITOR_MODAL_SYNTAX: return ACTION_EDITOR_APPLY_SYNTAX;
    case TEDIT_EDITOR_MODAL_REPLACE:
    case TEDIT_EDITOR_MODAL_CLOSE_DIRTY:
    case TEDIT_EDITOR_MODAL_FILE_CONFLICT:
    case TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR:
    case TEDIT_EDITOR_MODAL_SETTINGS:
    case TEDIT_EDITOR_MODAL_PLUGIN_TRUST:
    case TEDIT_EDITOR_MODAL_NONE: break;
    }
    return ACTION_NONE;
}

static TeditAction tedit_editor_ui_modal_action(TeditUi *ui, TeditEditor *editor,
                                                   const TeditInputEvent *event) {
    (void)ui;
    if (event->key == TEDIT_KEY_ESCAPE) {
        return tedit_editor_ui_cancel_modal(editor);
    }
    if (editor->modal == TEDIT_EDITOR_MODAL_SETTINGS) {
        if (event->key == TEDIT_KEY_F10) {
            editor->modal = TEDIT_EDITOR_MODAL_NONE;
            return ACTION_NONE;
        }
        if (event->key == TEDIT_KEY_UP) {
            editor->modal_field =
                editor->modal_field == 0U ?
                TEDIT_EDITOR_SETTINGS_COUNT - 1U :
                editor->modal_field - 1U;
            return ACTION_NONE;
        }
        if (event->key == TEDIT_KEY_DOWN) {
            editor->modal_field =
                (editor->modal_field + 1U) %
                TEDIT_EDITOR_SETTINGS_COUNT;
            return ACTION_NONE;
        }
        if (event->key == TEDIT_KEY_HOME) {
            editor->modal_field = 0U;
            return ACTION_NONE;
        }
        if (event->key == TEDIT_KEY_END) {
            editor->modal_field =
                TEDIT_EDITOR_SETTINGS_COUNT - 1U;
            return ACTION_NONE;
        }
        if (event->key == TEDIT_KEY_ENTER) {
            return tedit_editor_ui_setting_action(editor);
        }
        return ACTION_NONE;
    }
    if (editor->modal == TEDIT_EDITOR_MODAL_PLUGIN_TRUST) {
        if (event->key == TEDIT_KEY_PRINTABLE &&
            (event->byte == (uint8_t)'o' ||
             event->byte == (uint8_t)'O')) {
            return ACTION_EDITOR_PLUGIN_TRUST_ONCE;
        }
        if (event->key == TEDIT_KEY_PRINTABLE &&
            (event->byte == (uint8_t)'a' ||
             event->byte == (uint8_t)'A')) {
            return ACTION_EDITOR_PLUGIN_TRUST_ALWAYS;
        }
        return ACTION_NONE;
    }
    if (editor->modal == TEDIT_EDITOR_MODAL_CLOSE_DIRTY) {
        if (event->key == TEDIT_KEY_ENTER ||
            (event->key == TEDIT_KEY_PRINTABLE && (event->byte == 's' || event->byte == 'S'))) {
            return ACTION_EDITOR_SAVE_CLOSE;
        }
        if (event->key == TEDIT_KEY_PRINTABLE && (event->byte == 'd' || event->byte == 'D')) {
            return ACTION_EDITOR_DISCARD_CLOSE;
        }
        return ACTION_NONE;
    }
    if (editor->modal == TEDIT_EDITOR_MODAL_FILE_CONFLICT) {
        /* Overwrite discards the disk version and Reload discards the edits,
         * so only an explicit key chooses them; Enter picks Save As, which
         * keeps both. */
        if (event->key == TEDIT_KEY_PRINTABLE && (event->byte == 'o' || event->byte == 'O')) {
            return ACTION_EDITOR_OVERWRITE;
        }
        if (event->key == TEDIT_KEY_PRINTABLE &&
            (event->byte == 'r' || event->byte == 'R')) {
            return ACTION_EDITOR_RELOAD;
        }
        if (event->key == TEDIT_KEY_ENTER ||
            (event->key == TEDIT_KEY_PRINTABLE &&
             (event->byte == 'a' || event->byte == 'A'))) {
            return ACTION_EDITOR_SAVE_AS;
        }
        return ACTION_NONE;
    }
    if (editor->modal == TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR) {
        if (event->key == TEDIT_KEY_ENTER ||
            (event->key == TEDIT_KEY_PRINTABLE &&
             (event->byte == 'u' || event->byte == 'U'))) {
            return ACTION_EDITOR_CONVERT_UTF8;
        }
        if (event->key == TEDIT_KEY_PRINTABLE &&
            (event->byte == 'a' || event->byte == 'A')) {
            return ACTION_EDITOR_SAVE_AS;
        }
        return ACTION_NONE;
    }
    if (editor->modal == TEDIT_EDITOR_MODAL_REPLACE) {
        if (event->key == TEDIT_KEY_TAB ||
            event->key == TEDIT_KEY_SHIFT_TAB) {
            tedit_editor_ui_replace_switch(
                editor, editor->modal_field == 0U ? 1U : 0U);
            return ACTION_NONE;
        }
        if (event->key == TEDIT_KEY_CONTROL && event->control == 1) {
            tedit_editor_ui_replace_commit(editor);
            editor->modal = TEDIT_EDITOR_MODAL_NONE;
            return ACTION_EDITOR_REPLACE_ALL;
        }
        if (event->key == TEDIT_KEY_ENTER) {
            if (editor->modal_field == 0U) {
                tedit_editor_ui_replace_switch(editor, 1U);
                return ACTION_NONE;
            }
            tedit_editor_ui_replace_commit(editor);
            editor->modal = TEDIT_EDITOR_MODAL_NONE;
            return ACTION_EDITOR_REPLACE_CURRENT;
        }
    }
    if (event->key == TEDIT_KEY_PRINTABLE || event->key == TEDIT_KEY_PASTE) {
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
    if (event->key == TEDIT_KEY_BACKSPACE && editor->input_cursor > 0U) {
        size_t previous =
            tedit_editor_ui_input_previous_grapheme(editor);
        memmove(editor->input + previous,
                editor->input + editor->input_cursor,
                editor->input_length - editor->input_cursor + 1U);
        editor->input_length -= editor->input_cursor - previous;
        editor->input_cursor = previous;
        return ACTION_NONE;
    }
    if (event->key == TEDIT_KEY_DELETE && editor->input_cursor < editor->input_length) {
        size_t next = tedit_editor_ui_input_next_grapheme(editor);
        memmove(editor->input + editor->input_cursor,
                editor->input + next,
                editor->input_length - next + 1U);
        editor->input_length -= next - editor->input_cursor;
        return ACTION_NONE;
    }
    if (event->key == TEDIT_KEY_LEFT && editor->input_cursor > 0U) {
        editor->input_cursor =
            tedit_editor_ui_input_previous_grapheme(editor);
        return ACTION_NONE;
    }
    if (event->key == TEDIT_KEY_RIGHT && editor->input_cursor < editor->input_length) {
        editor->input_cursor =
            tedit_editor_ui_input_next_grapheme(editor);
        return ACTION_NONE;
    }
    if (event->key == TEDIT_KEY_HOME) { editor->input_cursor = 0U; return ACTION_NONE; }
    if (event->key == TEDIT_KEY_END) { editor->input_cursor = editor->input_length; return ACTION_NONE; }
    return event->key == TEDIT_KEY_ENTER ?
           tedit_editor_ui_submit_modal(editor) : ACTION_NONE;
}

static size_t tedit_editor_ui_mouse_offset(const TeditUi *ui, const TeditEditor *editor,
                                            int mouse_x, int mouse_y) {
    int panel_height = tedit_editor_ui_diagnostic_panel_height(
        editor, ui->layout.terminal);
    int rows = ui->layout.terminal.height - 3 -
               (panel_height > 0 ? panel_height - 1 : 0);
    int row = mouse_y - ui->layout.terminal.y - 2;
    if (row < 0) row = 0;
    if (rows < 1) rows = 1;
    if (row >= rows) row = rows - 1;
    if (editor->kind == TEDIT_EDITOR_HEX) {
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
        size_t line;
        size_t segment = 0U;
        int gutter = editor->line_numbers ?
                     tedit_editor_ui_digits(tedit_document_line_count(&editor->document)) + 2 : 0;
        int columns = ui->layout.terminal.width - 4 - gutter;
        int column = mouse_x - (ui->layout.terminal.x + 2 + gutter);
        size_t position, visual;
        if (column < 0) column = 0;
        if (columns < 1) columns = 1;
        if (column >= columns) column = columns - 1;
        if (editor->wrap_text) {
            if (!tedit_editor_ui_wrap_row_location(
                    editor, columns, row, &line, &segment)) {
                return editor->document.length;
            }
            tedit_editor_ui_line_segment_start(
                editor, line, columns, segment, &position, &visual);
            (void)position;
            return tedit_editor_offset_for_column(
                editor, line, visual + (size_t)column);
        }
        line = tedit_editor_ui_visible_line_at_row(
            editor, editor->scroll_line, row);
        if (line >= tedit_document_line_count(&editor->document)) return editor->document.length;
        return tedit_editor_offset_for_column(editor, line,
                                               editor->scroll_column + (size_t)column);
    }
}

static void tedit_editor_ui_drag_autoscroll(
    const TeditUi *ui, TeditEditor *editor, int mouse_x, int mouse_y) {
    int panel_height = tedit_editor_ui_diagnostic_panel_height(
        editor, ui->layout.terminal);
    int top = ui->layout.terminal.y + 2;
    int rows = ui->layout.terminal.height - 3 -
               (panel_height > 0 ? panel_height - 1 : 0);
    size_t line_count = tedit_document_line_count(&editor->document);
    if (rows < 1) rows = 1;
    if (mouse_y < top) {
        if (editor->kind == TEDIT_EDITOR_TEXT && editor->wrap_text) {
            int gutter = editor->line_numbers ?
                         tedit_editor_ui_digits(line_count) + 2 : 0;
            int columns = ui->layout.terminal.width - 4 - gutter;
            if (columns < 1) columns = 1;
            tedit_editor_ui_scroll_wrap_backward(editor, columns);
        } else {
            editor->scroll_line = tedit_editor_previous_visible_line(
                editor, editor->scroll_line);
        }
    } else if (mouse_y >= top + rows) {
        if (editor->kind == TEDIT_EDITOR_TEXT && editor->wrap_text) {
            int gutter = editor->line_numbers ?
                         tedit_editor_ui_digits(line_count) + 2 : 0;
            int columns = ui->layout.terminal.width - 4 - gutter;
            if (columns < 1) columns = 1;
            tedit_editor_ui_scroll_wrap_forward(editor, columns);
        } else if (editor->scroll_line + (size_t)rows < line_count) {
            editor->scroll_line = tedit_editor_next_visible_line(
                editor, editor->scroll_line);
        }
    }
    if (editor->kind == TEDIT_EDITOR_TEXT) {
        int gutter = editor->line_numbers ?
                     tedit_editor_ui_digits(line_count) + 2 : 0;
        int left = ui->layout.terminal.x + 2 + gutter;
        int right = ui->layout.terminal.x + ui->layout.terminal.width - 2;
        if (editor->wrap_text) {
            editor->scroll_column = 0U;
        } else if (mouse_x < left) {
            if (editor->scroll_column > 0U) editor->scroll_column--;
        } else if (mouse_x >= right &&
                   editor->scroll_column < SIZE_MAX) {
            editor->scroll_column++;
        }
    }
}

static void tedit_editor_ui_click_count(TeditEditor *editor, int x, int y) {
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

static bool tedit_editor_ui_key_reveals_cursor(
    const TeditInputEvent *event) {
    if (event == NULL || event->type != TEDIT_INPUT_KEY) return false;
    if (event->key == TEDIT_KEY_PRINTABLE ||
        event->key == TEDIT_KEY_PASTE ||
        event->key == TEDIT_KEY_ENTER ||
        event->key == TEDIT_KEY_BACKSPACE ||
        event->key == TEDIT_KEY_DELETE ||
        event->key == TEDIT_KEY_TAB ||
        event->key == TEDIT_KEY_SHIFT_TAB ||
        event->key == TEDIT_KEY_LEFT ||
        event->key == TEDIT_KEY_RIGHT ||
        event->key == TEDIT_KEY_UP ||
        event->key == TEDIT_KEY_DOWN ||
        event->key == TEDIT_KEY_HOME ||
        event->key == TEDIT_KEY_END ||
        event->key == TEDIT_KEY_PAGE_UP ||
        event->key == TEDIT_KEY_PAGE_DOWN) {
        return true;
    }
    return event->key == TEDIT_KEY_CONTROL &&
           (event->control == 1U || event->control == 22U ||
            event->control == 24U || event->control == 25U ||
            event->control == 26U);
}

TeditAction tedit_editor_ui_input_action(TeditUi *ui, TeditEditor *editor,
                                           const TeditInputEvent *event) {
    if (ui == NULL || editor == NULL || event == NULL) return ACTION_NONE;
    /* A CR that ended one bracketed paste must not swallow a later LF. */
    if (event->type != TEDIT_INPUT_KEY || event->key != TEDIT_KEY_PASTE) {
        editor->paste_pending_cr = false;
    }
    if (ui->new_tab_menu_open) return tedit_ui_new_tab_menu_action(ui, event);
    if (event->type == TEDIT_INPUT_MOUSE) {
        int panel_height = tedit_editor_ui_diagnostic_panel_height(
            editor, ui->layout.terminal);
        int panel_y = ui->layout.terminal.y + ui->layout.terminal.height -
                      panel_height;
        /* Switching tabs under an open dialog would leave its pending
         * close/quit attached to whichever tab is shown next. */
        if (event->mouse_wheel && editor->modal == TEDIT_EDITOR_MODAL_NONE &&
            tedit_ui_hit(&ui->layout.tab_bar,
                          event->mouse_x, event->mouse_y)) {
            return event->mouse_button == 0 ?
                   ACTION_SWITCH_TAB_PREVIOUS :
                   ACTION_SWITCH_TAB_NEXT;
        }
        if (ui->help_open) {
            int rows = ui->layout.status.y + ui->layout.status.height;
            TeditRect help = {
                1, rows / 6,
                ui->layout.status.width - 2,
                rows * 2 / 3
            };
            if (event->mouse_pressed &&
                tedit_editor_ui_hit_footer_button(
                    help, help.width - 12, 10,
                    event->mouse_x, event->mouse_y)) {
                ui->help_open = false;
            }
            return ACTION_NONE;
        }
        if (editor->modal != TEDIT_EDITOR_MODAL_NONE && event->mouse_pressed) {
            TeditRect modal = tedit_editor_ui_modal_rect(
                ui->layout.status.width,
                ui->layout.status.y + ui->layout.status.height,
                editor->modal);
            if (tedit_editor_ui_hit_footer_button(
                    modal, modal.width - 12, 10,
                    event->mouse_x, event->mouse_y)) {
                return tedit_editor_ui_cancel_modal(editor);
            }
        }
        if (editor->modal == TEDIT_EDITOR_MODAL_SETTINGS) {
            TeditRect settings = tedit_editor_ui_modal_rect(
                ui->layout.status.width,
                ui->layout.status.y + ui->layout.status.height,
                editor->modal);
            if (event->mouse_wheel) {
                editor->modal_field =
                    event->mouse_button == 0 ?
                    (editor->modal_field == 0U ?
                     TEDIT_EDITOR_SETTINGS_COUNT - 1U :
                     editor->modal_field - 1U) :
                    (editor->modal_field + 1U) %
                    TEDIT_EDITOR_SETTINGS_COUNT;
                return ACTION_NONE;
            }
            if (event->mouse_pressed) {
                size_t visible = settings.height > 6 ?
                                 (size_t)(settings.height - 6) : 0U;
                size_t start = 0U;
                if ((size_t)editor->modal_field >= visible && visible > 0U) {
                    start = (size_t)editor->modal_field - visible + 1U;
                }
                if (event->mouse_y < settings.y + 4 ||
                    event->mouse_y >= settings.y + 4 + (int)visible ||
                    start + (size_t)(event->mouse_y - settings.y - 4) >=
                    TEDIT_EDITOR_SETTINGS_COUNT) {
                    return ACTION_NONE;
                }
                editor->modal_field = (unsigned)(start +
                    (size_t)(event->mouse_y - settings.y - 4));
                return tedit_editor_ui_setting_action(editor);
            }
            return ACTION_NONE;
        }
        if (editor->modal == TEDIT_EDITOR_MODAL_PLUGIN_TRUST) {
            TeditRect warning = tedit_editor_ui_modal_rect(
                ui->layout.status.width,
                ui->layout.status.y + ui->layout.status.height,
                editor->modal);
            if (!event->mouse_pressed) {
                return ACTION_NONE;
            }
            if (tedit_editor_ui_hit_footer_button(
                    warning, 2, 8, event->mouse_x, event->mouse_y)) {
                return ACTION_EDITOR_PLUGIN_TRUST_ONCE;
            }
            if (tedit_editor_ui_hit_footer_button(
                    warning, 12, 9, event->mouse_x, event->mouse_y)) {
                return ACTION_EDITOR_PLUGIN_TRUST_ALWAYS;
            }
            return ACTION_NONE;
        }
        if (editor->modal != TEDIT_EDITOR_MODAL_NONE) {
            TeditRect modal = tedit_editor_ui_modal_rect(
                ui->layout.status.width,
                ui->layout.status.y + ui->layout.status.height,
                editor->modal);
            TeditRect apply = tedit_editor_ui_footer_button(modal, 2, 9);
            if (!event->mouse_pressed) return ACTION_NONE;
            switch (editor->modal) {
            case TEDIT_EDITOR_MODAL_REPLACE:
                if (event->mouse_y == modal.y + 4) {
                    tedit_editor_ui_replace_switch(editor, 0U);
                    return ACTION_NONE;
                }
                if (event->mouse_y == modal.y + 6) {
                    tedit_editor_ui_replace_switch(editor, 1U);
                    return ACTION_NONE;
                }
                if (tedit_editor_ui_hit_footer_button(
                        modal, 2, 11, event->mouse_x, event->mouse_y)) {
                    tedit_editor_ui_replace_commit(editor);
                    editor->modal = TEDIT_EDITOR_MODAL_NONE;
                    return ACTION_EDITOR_REPLACE_CURRENT;
                }
                if (tedit_editor_ui_hit_footer_button(
                        modal, 14, 7, event->mouse_x, event->mouse_y)) {
                    tedit_editor_ui_replace_commit(editor);
                    editor->modal = TEDIT_EDITOR_MODAL_NONE;
                    return ACTION_EDITOR_REPLACE_ALL;
                }
                return ACTION_NONE;
            case TEDIT_EDITOR_MODAL_CLOSE_DIRTY:
                if (tedit_editor_ui_hit_footer_button(
                        modal, 2, 8, event->mouse_x, event->mouse_y)) {
                    return ACTION_EDITOR_SAVE_CLOSE;
                }
                if (tedit_editor_ui_hit_footer_button(
                        modal, 11, 11, event->mouse_x, event->mouse_y)) {
                    return ACTION_EDITOR_DISCARD_CLOSE;
                }
                return ACTION_NONE;
            case TEDIT_EDITOR_MODAL_FILE_CONFLICT:
                if (tedit_editor_ui_hit_footer_button(
                        modal, 2, 13, event->mouse_x, event->mouse_y)) {
                    return ACTION_EDITOR_OVERWRITE;
                }
                if (tedit_editor_ui_hit_footer_button(
                        modal, 16, 10, event->mouse_x, event->mouse_y)) {
                    return ACTION_EDITOR_RELOAD;
                }
                if (tedit_editor_ui_hit_footer_button(
                        modal, 27, 11, event->mouse_x, event->mouse_y)) {
                    return ACTION_EDITOR_SAVE_AS;
                }
                return ACTION_NONE;
            case TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR:
                if (tedit_editor_ui_hit_footer_button(
                        modal, 2, 12, event->mouse_x, event->mouse_y)) {
                    return ACTION_EDITOR_CONVERT_UTF8;
                }
                if (tedit_editor_ui_hit_footer_button(
                        modal, 15, 11, event->mouse_x, event->mouse_y)) {
                    return ACTION_EDITOR_SAVE_AS;
                }
                return ACTION_NONE;
            case TEDIT_EDITOR_MODAL_OPEN:
            case TEDIT_EDITOR_MODAL_SAVE_AS:
            case TEDIT_EDITOR_MODAL_FIND:
            case TEDIT_EDITOR_MODAL_GOTO:
            case TEDIT_EDITOR_MODAL_ENCODING:
            case TEDIT_EDITOR_MODAL_COMMAND_PALETTE:
            case TEDIT_EDITOR_MODAL_RENAME:
            case TEDIT_EDITOR_MODAL_SYNTAX:
                if (event->mouse_y == modal.y + 4) {
                    editor->input_cursor = editor->input_length;
                    return ACTION_NONE;
                }
                return tedit_ui_hit(&apply, event->mouse_x, event->mouse_y) ?
                       tedit_editor_ui_submit_modal(editor) : ACTION_NONE;
            case TEDIT_EDITOR_MODAL_NONE:
            case TEDIT_EDITOR_MODAL_SETTINGS:
            case TEDIT_EDITOR_MODAL_PLUGIN_TRUST: break;
            }
            return ACTION_NONE;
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
                unsigned step;
                for (step = 0U; step < 3U; step++) {
                    if (editor->kind == TEDIT_EDITOR_TEXT &&
                        editor->wrap_text) {
                        int gutter = editor->line_numbers ?
                                     tedit_editor_ui_digits(
                                         tedit_document_line_count(
                                             &editor->document)) + 2 : 0;
                        int columns = ui->layout.terminal.width - 4 - gutter;
                        if (columns < 1) columns = 1;
                        tedit_editor_ui_scroll_wrap_backward(editor, columns);
                    } else {
                        size_t previous = tedit_editor_previous_visible_line(
                            editor, editor->scroll_line);
                        if (previous == editor->scroll_line) break;
                        editor->scroll_line = previous;
                    }
                }
            } else {
                unsigned step;
                for (step = 0U; step < 3U; step++) {
                    if (editor->kind == TEDIT_EDITOR_TEXT &&
                        editor->wrap_text) {
                        int gutter = editor->line_numbers ?
                                     tedit_editor_ui_digits(
                                         tedit_document_line_count(
                                             &editor->document)) + 2 : 0;
                        int columns = ui->layout.terminal.width - 4 - gutter;
                        if (columns < 1) columns = 1;
                        tedit_editor_ui_scroll_wrap_forward(editor, columns);
                    } else {
                        size_t next = tedit_editor_next_visible_line(
                            editor, editor->scroll_line);
                        if (next == editor->scroll_line) break;
                        editor->scroll_line = next;
                    }
                }
            }
            return ACTION_NONE;
        }
        if (editor->modal != TEDIT_EDITOR_MODAL_NONE || ui->help_open) return ACTION_NONE;
        if (editor->mouse_selecting && (event->mouse_motion || !event->mouse_pressed)) {
            tedit_editor_ui_drag_autoscroll(
                ui, editor, event->mouse_x, event->mouse_y);
            editor->pending_target = tedit_editor_ui_mouse_offset(ui, editor, event->mouse_x, event->mouse_y);
            editor->pending_extend_selection = true; editor->pending_mouse_selection = 0U;
            if (!event->mouse_pressed) editor->mouse_selecting = false;
            return ACTION_EDITOR_SET_CURSOR;
        }
        if (!event->mouse_pressed) return ACTION_NONE;
        if (tedit_ui_hit(&ui->layout.tab_new, event->mouse_x, event->mouse_y)) {
            return ACTION_NEW_TAB_MENU;
        }
        {
            size_t tab_index;
            for (tab_index = 0U; tab_index < TEDIT_UI_TAB_CAPACITY; tab_index++) {
                if (tedit_ui_hit(&ui->layout.tabs[tab_index], event->mouse_x, event->mouse_y)) {
                    ui->tab_target = (unsigned)tab_index;
                    return event->mouse_x >= ui->layout.tabs[tab_index].x +
                           ui->layout.tabs[tab_index].width - 2 ?
                           ACTION_CLOSE_TAB_REQUEST : ACTION_SELECT_TAB;
                }
            }
        }
        if (tedit_ui_hit(&ui->layout.editor_top_open,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_OPEN;
        }
        if (tedit_ui_hit(&ui->layout.editor_top_save_as,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_SAVE_AS;
        }
        if (tedit_ui_hit(&ui->layout.editor_top_find,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_FIND;
        }
        if (tedit_ui_hit(&ui->layout.editor_top_lines,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_TOGGLE_LINES;
        }
        if (tedit_ui_hit(&ui->layout.editor_top_lint,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_LINT;
        }
        if (tedit_ui_hit(&ui->layout.editor_top_settings,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_EDITOR_SETTINGS;
        }
        if (tedit_ui_hit(&ui->layout.editor_top_help,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_SHOW_HELP;
        }
        if (tedit_ui_hit(&ui->layout.terminal, event->mouse_x, event->mouse_y)) {
            int row = event->mouse_y > ui->layout.terminal.y + 2 ?
                      event->mouse_y - ui->layout.terminal.y - 2 : 0;
            size_t line;
            if (editor->kind == TEDIT_EDITOR_HEX) {
                line = editor->scroll_line + (size_t)row;
            } else if (editor->wrap_text) {
                int gutter = editor->line_numbers ?
                             tedit_editor_ui_digits(
                                 tedit_document_line_count(
                                     &editor->document)) + 2 : 0;
                int columns = ui->layout.terminal.width - 4 - gutter;
                size_t segment;
                if (columns < 1) columns = 1;
                if (!tedit_editor_ui_wrap_row_location(
                        editor, columns, row, &line, &segment)) {
                    return ACTION_NONE;
                }
                (void)segment;
            } else {
                line = tedit_editor_ui_visible_line_at_row(
                    editor, editor->scroll_line, row);
            }
            size_t fold_end;
            if (editor->kind == TEDIT_EDITOR_TEXT && editor->folding_enabled &&
                event->mouse_x == ui->layout.terminal.x + 1 &&
                tedit_editor_fold_range(editor, line, &fold_end)) {
                editor->pending_fold_line = line;
                return ACTION_EDITOR_TOGGLE_FOLD;
            }
            tedit_editor_ui_click_count(editor, event->mouse_x, event->mouse_y);
            editor->pending_target = tedit_editor_ui_mouse_offset(ui, editor, event->mouse_x, event->mouse_y);
            editor->pending_extend_selection = false;
            editor->pending_mouse_selection = editor->click_count == 2U ? 1U :
                                              editor->click_count == 3U ? 2U : 0U;
            editor->pending_target_end = line;
            editor->mouse_selecting = editor->click_count == 1U;
            return ACTION_EDITOR_SET_CURSOR;
        }
        return ACTION_NONE;
    }
    if (editor->modal != TEDIT_EDITOR_MODAL_NONE) {
        return tedit_editor_ui_modal_action(ui, editor, event);
    }
    if (event->key == TEDIT_KEY_F1) { ui->help_open = !ui->help_open; return ACTION_NONE; }
    if (ui->help_open) {
        if (event->key == TEDIT_KEY_ESCAPE || event->key == TEDIT_KEY_ENTER) ui->help_open = false;
        return ACTION_NONE;
    }
    if (tedit_editor_ui_key_reveals_cursor(event)) {
        editor->viewport_detached = false;
    }
    if (event->key == TEDIT_KEY_F2) return ACTION_EDITOR_OPEN;
    if (event->key == TEDIT_KEY_F3) return ACTION_EDITOR_SAVE_AS;
    if (event->key == TEDIT_KEY_F4) return ACTION_EDITOR_FIND;
    if (event->key == TEDIT_KEY_F5) return ACTION_EDITOR_TOGGLE_LINES;
    if (event->key == TEDIT_KEY_F6) {
        if ((event->modifiers & TEDIT_MODIFIER_SHIFT) != 0U) {
            return ACTION_EDITOR_LINT_NEXT;
        }
        if ((event->modifiers & TEDIT_MODIFIER_ALT) != 0U) {
            return ACTION_EDITOR_LINT_PREVIOUS;
        }
        return ACTION_EDITOR_LINT;
    }
    if (event->key == TEDIT_KEY_F7) return ACTION_RENAME_TAB;
    if (event->key == TEDIT_KEY_F8) return ACTION_SWITCH_TAB_PREVIOUS;
    if (event->key == TEDIT_KEY_F9) return ACTION_SWITCH_TAB_NEXT;
    if (event->key == TEDIT_KEY_F10) return ACTION_EDITOR_SETTINGS;
    if (event->key == TEDIT_KEY_CONTROL) {
        switch (event->control) {
        case 1: return ACTION_EDITOR_SELECT_ALL;
        case 3: return ACTION_COPY_SELECTION;
        case 6: return ACTION_EDITOR_FIND;
        case 7: return ACTION_EDITOR_GOTO;
        case 8: return ACTION_EDITOR_REPLACE;
        case 14: return ACTION_NEW_TEXT_TAB;
        case 15: return ACTION_EDITOR_OPEN;
        case 16: tedit_editor_ui_open_modal(editor, TEDIT_EDITOR_MODAL_COMMAND_PALETTE, ""); return ACTION_NONE;
        case 17: return ACTION_QUIT;
        case 18: return ACTION_FORCE_REDRAW;
        case 19:
            return (event->modifiers & TEDIT_MODIFIER_SHIFT) != 0U ?
                   ACTION_EDITOR_SAVE_AS : ACTION_EDITOR_SAVE;
        case 20: return ACTION_NEW_TAB;
        case 22: return ACTION_PASTE_SELECTION;
        case 23: ui->tab_target = TEDIT_UI_TAB_CAPACITY; return ACTION_CLOSE_TAB_REQUEST;
        case 24: return ACTION_EDITOR_CUT;
        case 25: return ACTION_EDITOR_REDO;
        case 26: return ACTION_EDITOR_UNDO;
        case 31: return ACTION_EDITOR_TOGGLE_FOLD;
        default: return ACTION_NONE;
        }
    }
    if (event->key == TEDIT_KEY_PRINTABLE || event->key == TEDIT_KEY_PASTE) {
        editor->pending_input_paste = event->key == TEDIT_KEY_PASTE;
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
    if (event->key == TEDIT_KEY_ENTER) return ACTION_EDITOR_NEWLINE;
    if (event->key == TEDIT_KEY_BACKSPACE) return ACTION_EDITOR_BACKSPACE;
    if (event->key == TEDIT_KEY_DELETE) return ACTION_EDITOR_DELETE;
    if (event->key == TEDIT_KEY_INSERT) return ACTION_EDITOR_TOGGLE_INSERT;
    if (event->key == TEDIT_KEY_TAB) {
        return editor->kind == TEDIT_EDITOR_HEX ? ACTION_EDITOR_TOGGLE_HEX_COLUMN : ACTION_EDITOR_TAB;
    }
    if (event->key == TEDIT_KEY_SHIFT_TAB) {
        return editor->kind == TEDIT_EDITOR_HEX ? ACTION_EDITOR_TOGGLE_HEX_COLUMN : ACTION_EDITOR_REVERSE_TAB;
    }
    editor->pending_extend_selection = (event->modifiers & TEDIT_MODIFIER_SHIFT) != 0U;
    if (event->key == TEDIT_KEY_LEFT) {
        editor->pending_target_end = (event->modifiers & TEDIT_MODIFIER_CTRL) != 0U ?
                                     TEDIT_EDITOR_MOVE_WORD_LEFT : TEDIT_EDITOR_MOVE_LEFT;
    } else if (event->key == TEDIT_KEY_RIGHT) {
        editor->pending_target_end = (event->modifiers & TEDIT_MODIFIER_CTRL) != 0U ?
                                     TEDIT_EDITOR_MOVE_WORD_RIGHT : TEDIT_EDITOR_MOVE_RIGHT;
    } else if (event->key == TEDIT_KEY_UP) editor->pending_target_end = TEDIT_EDITOR_MOVE_UP;
    else if (event->key == TEDIT_KEY_DOWN) editor->pending_target_end = TEDIT_EDITOR_MOVE_DOWN;
    else if (event->key == TEDIT_KEY_HOME) {
        editor->pending_target_end = (event->modifiers & TEDIT_MODIFIER_CTRL) != 0U ?
                                     TEDIT_EDITOR_MOVE_DOCUMENT_HOME : TEDIT_EDITOR_MOVE_HOME;
    } else if (event->key == TEDIT_KEY_END) {
        editor->pending_target_end = (event->modifiers & TEDIT_MODIFIER_CTRL) != 0U ?
                                     TEDIT_EDITOR_MOVE_DOCUMENT_END : TEDIT_EDITOR_MOVE_END;
    } else if (event->key == TEDIT_KEY_PAGE_UP) editor->pending_target_end = TEDIT_EDITOR_MOVE_PAGE_UP;
    else if (event->key == TEDIT_KEY_PAGE_DOWN) editor->pending_target_end = TEDIT_EDITOR_MOVE_PAGE_DOWN;
    else return ACTION_NONE;
    return ACTION_EDITOR_MOVE;
}
