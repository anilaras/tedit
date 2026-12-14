#include "tedit/editor.h"
#include "tedit/unicode.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void tedit_editor_set_status(TeditEditor *editor, const char *status) {
    if (editor != NULL && status != NULL) {
        (void)snprintf(editor->status, sizeof(editor->status), "%s", status);
    }
}

static void tedit_editor_document_changed(TeditEditor *editor) {
    if (editor == NULL) return;
    tedit_lint_invalidate(&editor->lint);
    editor->bracket_cache_valid = false;
    editor->selection_metric_valid = false;
    editor->preferred_column = SIZE_MAX;
    /* Line numbers cease to identify the same regions after an edit.  Clear
     * local fold state rather than risking a stale range hiding new text. */
    editor->folded_line_count = 0U;
    if (editor->document.undo_truncated) {
        tedit_editor_set_status(
            editor,
            "Edit applied; the undo-history limit discarded older entries.");
        editor->document.undo_truncated = false;
    }
}

void tedit_editor_init(TeditEditor *editor, TeditEditorKind kind) {
    if (editor == NULL) return;
    memset(editor, 0, sizeof(*editor));
    tedit_document_init(&editor->document, TEDIT_DOCUMENT_DEFAULT_MAX_BYTES,
                         TEDIT_DOCUMENT_DEFAULT_UNDO_BYTES);
    tedit_file_info_init(&editor->file);
    tedit_lint_init(&editor->lint);
    editor->kind = kind; editor->line_numbers = true; editor->insert_mode = true;
    editor->auto_indent = true; editor->wrap_text = true;
    editor->folding_enabled = true;
    editor->hex_high_nibble = true; editor->tab_width = 4U;
    editor->page_rows = 20U; editor->preferred_column = SIZE_MAX;
    editor->pending_fold_line = SIZE_MAX;
    editor->viewport_detached = false;
    editor->search_case_sensitive = true;
    tedit_editor_set_status(editor, kind == TEDIT_EDITOR_HEX ?
                            "HEX editor ready." : "Text editor ready.");
}

void tedit_editor_destroy(TeditEditor *editor) {
    if (editor == NULL) return;
    tedit_lint_destroy(&editor->lint);
    tedit_document_destroy(&editor->document);
    free(editor->syntax_states); free(editor->syntax_line_buffer);
    free(editor->folded_lines);
    memset(editor, 0, sizeof(*editor));
}

bool tedit_editor_new_text(TeditEditor *editor, const uint8_t *text, size_t length,
                            bool dirty) {
    if (editor == NULL || (text == NULL && length != 0U) || !tedit_utf8_validate(text, length)) return false;
    editor->kind = TEDIT_EDITOR_TEXT;
    editor->syntax_plugin = NULL;
    editor->syntax_enabled = false;
    editor->syntax_valid_lines = 0U;
    tedit_file_info_init(&editor->file);
    if (!tedit_document_set(&editor->document, text, length)) return false;
    if (dirty) {
        tedit_document_mark_dirty(&editor->document);
    } else {
        tedit_document_mark_clean(&editor->document);
    }
    editor->cursor = length; editor->anchor = length; editor->selection_active = false;
    editor->scroll_line = 0U; editor->scroll_column = 0U;
    editor->scroll_wrap_row = 0U;
    editor->viewport_detached = false;
    tedit_editor_document_changed(editor);
    tedit_editor_set_status(editor, dirty ? "Unsaved text opened." : "New text document.");
    return true;
}

TeditFileResult tedit_editor_open(TeditEditor *editor, const char *path,
                                    const char *encoding, char *error, size_t error_capacity) {
    TeditFileResult result;
    if (editor == NULL) return TEDIT_FILE_INVALID;
    result = tedit_file_load(path, encoding, &editor->document, &editor->file,
                              error, error_capacity);
    if (result == TEDIT_FILE_OK) {
        uint8_t first_line[256];
        size_t first_length = tedit_document_line_end(&editor->document, 0U);
        if (first_length > sizeof(first_line)) first_length = sizeof(first_line);
        if (first_length > 0U) {
            (void)tedit_document_copy(&editor->document, 0U, first_line, first_length);
        }
        editor->kind = editor->file.is_binary ? TEDIT_EDITOR_HEX : TEDIT_EDITOR_TEXT;
        editor->cursor = 0U; editor->anchor = 0U; editor->selection_active = false;
        editor->scroll_line = 0U; editor->scroll_column = 0U;
        editor->scroll_wrap_row = 0U;
        editor->viewport_detached = false;
        editor->hex_high_nibble = true; editor->hex_ascii_focus = false;
        editor->syntax_enabled = editor->kind == TEDIT_EDITOR_TEXT &&
                                 tedit_syntax_detect(editor->file.display_path, first_line, first_length,
                                                      &editor->syntax);
        editor->syntax_plugin = NULL;
        editor->syntax_valid_lines = 0U;
        tedit_editor_document_changed(editor);
        tedit_editor_set_status(editor, editor->kind == TEDIT_EDITOR_HEX ?
                                "Binary file opened in HEX mode." : "Text file opened.");
    }
    return result;
}

TeditFileResult tedit_editor_save(TeditEditor *editor, bool overwrite_conflict,
                                    char *error, size_t error_capacity) {
    TeditFileResult result;
    if (editor == NULL) return TEDIT_FILE_INVALID;
    result = tedit_file_save(&editor->document, &editor->file, overwrite_conflict,
                              error, error_capacity);
    if (result == TEDIT_FILE_OK) tedit_editor_set_status(editor, "File saved.");
    return result;
}

bool tedit_editor_has_selection(const TeditEditor *editor) {
    return editor != NULL && editor->selection_active && editor->cursor != editor->anchor;
}

void tedit_editor_selection_range(const TeditEditor *editor, size_t *start, size_t *end) {
    size_t low = 0U, high = 0U;
    if (editor != NULL && tedit_editor_has_selection(editor)) {
        low = editor->cursor < editor->anchor ? editor->cursor : editor->anchor;
        high = editor->cursor > editor->anchor ? editor->cursor : editor->anchor;
    }
    if (start != NULL) *start = low;
    if (end != NULL) *end = high;
}

void tedit_editor_clear_selection(TeditEditor *editor) {
    if (editor == NULL) return;
    editor->selection_active = false; editor->anchor = editor->cursor;
}

void tedit_editor_select_all(TeditEditor *editor) {
    if (editor == NULL) return;
    editor->anchor = 0U; editor->cursor = editor->document.length;
    editor->selection_active = editor->document.length > 0U;
    editor->preferred_column = SIZE_MAX;
}

bool tedit_editor_copy_selection(const TeditEditor *editor, uint8_t **data, size_t *length) {
    size_t start, end;
    uint8_t *copy;
    if (data == NULL || length == NULL || !tedit_editor_has_selection(editor)) return false;
    tedit_editor_selection_range(editor, &start, &end);
    copy = malloc(end - start);
    if (copy == NULL || tedit_document_copy(&editor->document, start, copy, end - start) != end - start) {
        free(copy); return false;
    }
    *data = copy; *length = end - start; return true;
}

size_t tedit_editor_selection_graphemes(TeditEditor *editor) {
    uint8_t buffer[8192U + TEDIT_EDITOR_GRAPHEME_CAPACITY];
    size_t start, end, document_offset, carry = 0U, count = 0U;
    if (editor == NULL || editor->kind != TEDIT_EDITOR_TEXT ||
        !tedit_editor_has_selection(editor)) return 0U;
    tedit_editor_selection_range(editor, &start, &end);
    if (editor->selection_metric_valid &&
        editor->selection_metric_state == editor->document.current_state &&
        editor->selection_metric_start == start &&
        editor->selection_metric_end == end) {
        return editor->selection_metric_graphemes;
    }
    document_offset = start;
    while (document_offset < end) {
        size_t take = end - document_offset, total, position = 0U;
        if (take > 8192U) take = 8192U;
        if (tedit_document_copy(&editor->document, document_offset,
                                 buffer + carry, take) != take) break;
        total = carry + take;
        while (position < total) {
            size_t next = tedit_utf8_next_grapheme(
                buffer, total, position);
            if (next <= position) next = position + 1U;
            if (next == total && document_offset + take < end) break;
            count++; position = next;
        }
        if (position < total) {
            carry = total - position;
            if (carry > TEDIT_EDITOR_GRAPHEME_CAPACITY) {
                count++;
                carry = 0U;
            } else {
                memmove(buffer, buffer + position, carry);
            }
        } else {
            carry = 0U;
        }
        document_offset += take;
    }
    if (carry > 0U) count++;
    editor->selection_metric_valid = true;
    editor->selection_metric_state = editor->document.current_state;
    editor->selection_metric_start = start;
    editor->selection_metric_end = end;
    editor->selection_metric_graphemes = count;
    return count;
}

bool tedit_editor_delete_selection(TeditEditor *editor) {
    size_t start, end;
    if (!tedit_editor_has_selection(editor)) return true;
    tedit_editor_selection_range(editor, &start, &end);
    if (!tedit_document_delete(&editor->document, start, end - start)) return false;
    editor->cursor = start; editor->anchor = start; editor->selection_active = false;
    editor->hex_high_nibble = true;
    tedit_editor_document_changed(editor);
    return true;
}

static size_t tedit_editor_next_grapheme(const TeditEditor *editor, size_t offset) {
    uint8_t text[TEDIT_EDITOR_GRAPHEME_CAPACITY];
    size_t available, copied, next;
    if (offset >= editor->document.length) return editor->document.length;
    available = editor->document.length - offset;
    if (available > sizeof(text)) available = sizeof(text);
    copied = tedit_document_copy(&editor->document, offset, text, available);
    next = tedit_utf8_next_grapheme(text, copied, 0U);
    if (next == 0U || next > copied) next = 1U;
    return offset + next;
}

static size_t tedit_editor_previous_grapheme(const TeditEditor *editor, size_t offset) {
    uint8_t text[TEDIT_EDITOR_GRAPHEME_CAPACITY];
    size_t start, copied, relative;
    uint8_t byte;
    if (offset == 0U) return 0U;
    start = offset > sizeof(text) ? offset - sizeof(text) : 0U;
    while (start < offset && tedit_document_byte_at(&editor->document, start, &byte) &&
           (byte & 0xc0U) == 0x80U) start++;
    copied = tedit_document_copy(&editor->document, start, text, offset - start);
    relative = tedit_utf8_previous_grapheme(text, copied, copied);
    return start + relative;
}

/*
 * Overwrite mode replaces the grapheme under the cursor.  In a text document
 * it never consumes a line break: typing at the end of a line inserts.
 */
static size_t tedit_editor_overwrite_length(const TeditEditor *editor) {
    uint8_t byte;
    if (editor->insert_mode || editor->cursor >= editor->document.length) return 0U;
    if (editor->kind != TEDIT_EDITOR_TEXT) return 1U;
    if (!tedit_document_byte_at(&editor->document, editor->cursor, &byte) ||
        byte == (uint8_t)'\r' || byte == (uint8_t)'\n') return 0U;
    return tedit_editor_next_grapheme(editor, editor->cursor) - editor->cursor;
}

static bool tedit_editor_replace_selection_or_insert(TeditEditor *editor,
                                                       const uint8_t *data, size_t length,
                                                       bool allow_overwrite) {
    size_t start, end, remove_length = 0U;
    if (tedit_editor_has_selection(editor)) {
        tedit_editor_selection_range(editor, &start, &end);
        remove_length = end - start;
    } else {
        start = editor->cursor;
        if (allow_overwrite) remove_length = tedit_editor_overwrite_length(editor);
    }
    if (!tedit_document_replace(&editor->document, start, remove_length, data, length)) return false;
    editor->cursor = start + length; editor->anchor = editor->cursor;
    editor->selection_active = false;
    tedit_editor_document_changed(editor);
    return true;
}

static bool tedit_editor_insert_mode(TeditEditor *editor, const uint8_t *data, size_t length,
                                      bool allow_overwrite) {
    if (editor == NULL || (data == NULL && length != 0U)) return false;
    if (editor->kind == TEDIT_EDITOR_TEXT && !tedit_utf8_validate(data, length)) {
        tedit_editor_set_status(editor, "Paste rejected: text is not valid UTF-8.");
        return false;
    }
    if (!tedit_editor_replace_selection_or_insert(editor, data, length, allow_overwrite)) {
        tedit_editor_set_status(editor, "Document limit or memory allocation prevented insertion.");
        return false;
    }
    return true;
}

bool tedit_editor_insert(TeditEditor *editor, const uint8_t *data, size_t length) {
    return tedit_editor_insert_mode(editor, data, length, true);
}

static size_t tedit_editor_utf8_expected(uint8_t byte) {
    if (byte <= 0x7fU) return 1U;
    if (byte >= 0xc2U && byte <= 0xdfU) return 2U;
    if (byte >= 0xe0U && byte <= 0xefU) return 3U;
    if (byte >= 0xf0U && byte <= 0xf4U) return 4U;
    return 0U;
}

bool tedit_editor_input_byte(TeditEditor *editor, uint8_t byte) {
    if (editor == NULL) return false;
    if (editor->kind == TEDIT_EDITOR_HEX) return tedit_editor_hex_input(editor, byte);
    if (editor->pending_utf8_length == 0U) {
        editor->pending_utf8_expected = tedit_editor_utf8_expected(byte);
        if (editor->pending_utf8_expected == 0U) {
            tedit_editor_set_status(editor, "Invalid UTF-8 input byte ignored."); return false;
        }
    } else if ((byte & 0xc0U) != 0x80U) {
        editor->pending_utf8_length = 0U; editor->pending_utf8_expected = 0U;
        tedit_editor_set_status(editor, "Incomplete UTF-8 input ignored."); return false;
    }
    editor->pending_utf8[editor->pending_utf8_length++] = byte;
    if (editor->pending_utf8_length < editor->pending_utf8_expected) return true;
    if (!tedit_utf8_validate(editor->pending_utf8, editor->pending_utf8_length)) {
        editor->pending_utf8_length = 0U; editor->pending_utf8_expected = 0U;
        tedit_editor_set_status(editor, "Invalid UTF-8 input ignored."); return false;
    }
    {
        bool result = tedit_editor_insert(editor, editor->pending_utf8, editor->pending_utf8_length);
        editor->pending_utf8_length = 0U; editor->pending_utf8_expected = 0U;
        return result;
    }
}

static void tedit_editor_detect_eol(const TeditEditor *editor, uint8_t output[2], size_t *length);

/*
 * Pasted text adopts the document's line-ending style, so pasting CRLF text
 * into an LF file (or the reverse) never produces mixed line endings.  HEX
 * documents keep pasted bytes verbatim.
 */
bool tedit_editor_paste(TeditEditor *editor, const uint8_t *data, size_t length) {
    uint8_t eol[2], *output;
    size_t eol_length, index, breaks = 0U, used = 0U, capacity;
    bool result;
    if (editor == NULL || (data == NULL && length != 0U)) return false;
    editor->paste_pending_cr = false;
    if (editor->kind != TEDIT_EDITOR_TEXT) return tedit_editor_insert(editor, data, length);
    for (index = 0U; index < length; index++) {
        if (data[index] == (uint8_t)'\r' || data[index] == (uint8_t)'\n') breaks++;
    }
    if (breaks == 0U) return tedit_editor_insert(editor, data, length);
    tedit_editor_detect_eol(editor, eol, &eol_length);
    /* Each break shrinks to at most two bytes, so length + breaks suffices. */
    if (breaks > SIZE_MAX - length) return false;
    capacity = length + breaks;
    output = malloc(capacity);
    if (output == NULL) {
        tedit_editor_set_status(editor, "Cannot allocate memory for the pasted text.");
        return false;
    }
    for (index = 0U; index < length; index++) {
        if (data[index] == (uint8_t)'\r' || data[index] == (uint8_t)'\n') {
            if (data[index] == (uint8_t)'\r' && index + 1U < length &&
                data[index + 1U] == (uint8_t)'\n') index++;
            memcpy(output + used, eol, eol_length); used += eol_length;
        } else {
            output[used++] = data[index];
        }
    }
    result = tedit_editor_insert(editor, output, used);
    free(output);
    return result;
}

/*
 * Bracketed paste arrives one byte at a time.  A CR is converted when it
 * arrives, and an LF directly after it is then dropped, so CRLF, CR and LF all
 * become one document line ending.
 */
bool tedit_editor_paste_byte(TeditEditor *editor, uint8_t byte) {
    uint8_t eol[2];
    size_t eol_length;
    bool after_cr;
    if (editor == NULL) return false;
    if (editor->kind != TEDIT_EDITOR_TEXT) {
        editor->paste_pending_cr = false;
        return tedit_editor_input_byte(editor, byte);
    }
    after_cr = editor->paste_pending_cr;
    editor->paste_pending_cr = byte == (uint8_t)'\r';
    if (byte == (uint8_t)'\n' && after_cr) return true;
    if (byte != (uint8_t)'\r' && byte != (uint8_t)'\n') return tedit_editor_input_byte(editor, byte);
    if (editor->pending_utf8_length > 0U) {
        editor->pending_utf8_length = 0U; editor->pending_utf8_expected = 0U;
        tedit_editor_set_status(editor, "Incomplete UTF-8 input ignored.");
    }
    tedit_editor_detect_eol(editor, eol, &eol_length);
    return tedit_editor_insert(editor, eol, eol_length);
}

static size_t tedit_editor_current_line(const TeditEditor *editor) {
    size_t line = 0U;
    tedit_document_offset_position(&editor->document, editor->cursor, &line, NULL);
    return line;
}

size_t tedit_editor_control_placeholder(const uint8_t *grapheme, size_t length,
                                         char placeholder[TEDIT_EDITOR_PLACEHOLDER_CAPACITY]) {
    static const char digits[] = "0123456789abcdef";
    unsigned value;
    if (grapheme == NULL || length == 0U) return 0U;
    if (grapheme[0] < 0x20U || grapheme[0] == 0x7fU) {
        placeholder[0] = '^';
        placeholder[1] = (char)(grapheme[0] ^ 0x40U);
        placeholder[2] = '\0';
        return 2U;
    }
    if (grapheme[0] < 0x80U && length == 1U) return 0U;
    if (length >= 2U && grapheme[0] == 0xc2U && grapheme[1] >= 0x80U && grapheme[1] <= 0x9fU) {
        value = grapheme[1];
    } else if (!tedit_utf8_validate(grapheme, length)) {
        value = grapheme[0];
    } else {
        return 0U;
    }
    placeholder[0] = '<';
    placeholder[1] = digits[value >> 4U];
    placeholder[2] = digits[value & 0x0fU];
    placeholder[3] = '>';
    placeholder[4] = '\0';
    return 4U;
}

size_t tedit_editor_grapheme_columns(const TeditEditor *editor, const uint8_t *grapheme,
                                      size_t length, size_t visual) {
    char placeholder[TEDIT_EDITOR_PLACEHOLDER_CAPACITY];
    size_t width;
    if (editor == NULL || grapheme == NULL || length == 0U) return 1U;
    if (grapheme[0] == (uint8_t)'\t') {
        unsigned tab_width = editor->tab_width > 0U ? editor->tab_width : 1U;
        return tab_width - visual % tab_width;
    }
    width = tedit_editor_control_placeholder(grapheme, length, placeholder);
    return width > 0U ? width : (size_t)tedit_utf8_grapheme_width(grapheme, length);
}

bool tedit_editor_grapheme_at(const TeditEditor *editor, size_t position, size_t end,
                               size_t visual, uint8_t buffer[TEDIT_EDITOR_GRAPHEME_CAPACITY],
                               size_t *length, size_t *columns) {
    size_t available, copied, next;
    if (editor == NULL || position >= end || end > editor->document.length) return false;
    available = end - position;
    if (available > TEDIT_EDITOR_GRAPHEME_CAPACITY) available = TEDIT_EDITOR_GRAPHEME_CAPACITY;
    copied = tedit_document_copy(&editor->document, position, buffer, available);
    if (copied == 0U) return false;
    next = buffer[0] == (uint8_t)'\t' ? 1U : tedit_utf8_next_grapheme(buffer, copied, 0U);
    if (next == 0U || next > copied) next = 1U;
    *length = next;
    *columns = tedit_editor_grapheme_columns(editor, buffer, next, visual);
    return true;
}

size_t tedit_editor_line_visual_column(const TeditEditor *editor, size_t line, size_t offset) {
    size_t position = tedit_document_line_start(&editor->document, line);
    size_t end = tedit_document_line_end(&editor->document, line), column = 0U;
    uint8_t buffer[TEDIT_EDITOR_GRAPHEME_CAPACITY];
    if (offset < end) end = offset;
    while (position < end) {
        size_t next, width;
        if (!tedit_editor_grapheme_at(editor, position, end, column, buffer, &next, &width)) break;
        column += width; position += next;
    }
    return column;
}

size_t tedit_editor_offset_for_column(const TeditEditor *editor, size_t line, size_t wanted) {
    size_t position = tedit_document_line_start(&editor->document, line);
    size_t end = tedit_document_line_end(&editor->document, line), column = 0U;
    uint8_t buffer[TEDIT_EDITOR_GRAPHEME_CAPACITY];
    while (position < end) {
        size_t next, width;
        if (!tedit_editor_grapheme_at(editor, position, end, column, buffer, &next, &width) ||
            column + width > wanted) break;
        column += width; position += next;
    }
    return position;
}

/*
 * Wrapped rows: a grapheme moves to the next row when it does not fit in the
 * rest of the current one.  A grapheme wider than a whole row (a tab or a
 * placeholder on a very narrow view) is shown clipped on its own row.
 */
static bool tedit_editor_wrap_step(const TeditEditor *editor, size_t columns, size_t end,
                                    size_t *position, size_t *visual, size_t *row_column,
                                    bool *new_row) {
    uint8_t buffer[TEDIT_EDITOR_GRAPHEME_CAPACITY];
    size_t next, width, shown;
    if (!tedit_editor_grapheme_at(editor, *position, end, *visual, buffer, &next, &width)) {
        return false;
    }
    shown = width > columns ? columns : width;
    *new_row = *row_column > 0U && shown > columns - *row_column;
    if (*new_row) { *row_column = 0U; return true; }
    *row_column += shown; *visual += width; *position += next;
    return true;
}

size_t tedit_editor_wrap_rows(const TeditEditor *editor, size_t line, size_t columns) {
    size_t position, end, visual = 0U, row_column = 0U, count = 1U;
    bool new_row;
    if (editor == NULL || columns < 1U) return 1U;
    position = tedit_document_line_start(&editor->document, line);
    end = tedit_document_line_end(&editor->document, line);
    while (position < end &&
           tedit_editor_wrap_step(editor, columns, end, &position, &visual, &row_column, &new_row)) {
        if (new_row) count++;
    }
    return count;
}

void tedit_editor_wrap_row_start(const TeditEditor *editor, size_t line, size_t columns,
                                  size_t row, size_t *position_out, size_t *visual_out) {
    size_t position, end, visual = 0U, row_column = 0U, current = 0U;
    bool new_row;
    position = tedit_document_line_start(&editor->document, line);
    end = tedit_document_line_end(&editor->document, line);
    while (columns > 0U && current < row && position < end &&
           tedit_editor_wrap_step(editor, columns, end, &position, &visual, &row_column, &new_row)) {
        if (new_row) current++;
    }
    if (position_out != NULL) *position_out = position;
    if (visual_out != NULL) *visual_out = visual;
}

size_t tedit_editor_wrap_row_of(const TeditEditor *editor, size_t line, size_t offset,
                                 size_t columns) {
    size_t position, end, visual = 0U, row_column = 0U, row = 0U;
    bool new_row;
    position = tedit_document_line_start(&editor->document, line);
    end = tedit_document_line_end(&editor->document, line);
    /* The row is the one the grapheme at offset is drawn on, so a grapheme
     * that wraps to the next row counts there. */
    while (columns > 0U && position < end && position <= offset) {
        size_t before = position;
        if (!tedit_editor_wrap_step(editor, columns, end, &position, &visual, &row_column,
                                    &new_row)) break;
        if (new_row) { row++; continue; }
        if (before == offset) break;
    }
    return row;
}

static void tedit_editor_detect_eol(const TeditEditor *editor, uint8_t output[2], size_t *length) {
    size_t offset;
    uint8_t byte, next;
    for (offset = 0U; offset < editor->document.length; offset++) {
        if (!tedit_document_byte_at(&editor->document, offset, &byte)) break;
        if (byte == (uint8_t)'\r') {
            if (offset + 1U < editor->document.length &&
                tedit_document_byte_at(&editor->document, offset + 1U, &next) &&
                next == (uint8_t)'\n') {
                output[0] = '\r'; output[1] = '\n'; *length = 2U; return;
            }
            output[0] = '\r'; *length = 1U; return;
        }
        if (byte == (uint8_t)'\n') { output[0] = '\n'; *length = 1U; return; }
    }
    output[0] = '\n'; *length = 1U;
}

static bool tedit_editor_ascii_equal(const char *left, const char *right) {
    while (*left != '\0' && *right != '\0') {
        if (tolower((unsigned char)*left) != tolower((unsigned char)*right)) return false;
        left++; right++;
    }
    return *left == *right;
}

/*
 * A trailing ':' opens an indented block only in languages where it does
 * (Python, and YAML through a loaded definition).  In Markdown, plain text and
 * C it is ordinary punctuation.
 */
static bool tedit_editor_colon_opens_block(const TeditEditor *editor) {
    if (!editor->syntax_enabled || editor->syntax_plugin != NULL) return false;
    return editor->syntax.flavor == TEDIT_SYNTAX_PYTHON ||
           tedit_editor_ascii_equal(editor->syntax.id, "python") ||
           tedit_editor_ascii_equal(editor->syntax.id, "yaml") ||
           tedit_editor_ascii_equal(editor->syntax.id, "yml");
}

bool tedit_editor_newline(TeditEditor *editor) {
    uint8_t insertion[4098], byte;
    size_t eol_length, indentation = 0U, line, start, position, used;
    bool extra = false;
    if (editor == NULL || editor->kind != TEDIT_EDITOR_TEXT) return false;
    tedit_editor_detect_eol(editor, insertion, &eol_length);
    used = eol_length;
    if (editor->auto_indent) {
        line = tedit_editor_current_line(editor);
        start = tedit_document_line_start(&editor->document, line);
        position = start;
        while (position < editor->cursor && indentation < sizeof(insertion) - used - editor->tab_width) {
            if (!tedit_document_byte_at(&editor->document, position, &byte) ||
                (byte != (uint8_t)' ' && byte != (uint8_t)'\t')) break;
            insertion[used + indentation++] = byte; position++;
        }
        position = editor->cursor;
        while (position > start) {
            if (!tedit_document_byte_at(&editor->document, --position, &byte)) break;
            if (byte == (uint8_t)' ' || byte == (uint8_t)'\t') continue;
            extra = byte == (uint8_t)'{' ||
                    (byte == (uint8_t)':' && tedit_editor_colon_opens_block(editor));
            break;
        }
        if (extra) {
            size_t count;
            for (count = 0U; count < editor->tab_width &&
                 indentation < sizeof(insertion) - used; count++) {
                insertion[used + indentation++] = (uint8_t)' ';
            }
        }
    }
    /* Enter splits the line even in overwrite mode; it never replaces text. */
    return tedit_editor_insert_mode(editor, insertion, used + indentation, false);
}

bool tedit_editor_backspace(TeditEditor *editor) {
    size_t previous;
    if (editor == NULL) return false;
    if (tedit_editor_has_selection(editor)) return tedit_editor_delete_selection(editor);
    if (editor->cursor == 0U) return true;
    previous = editor->kind == TEDIT_EDITOR_TEXT ?
               tedit_editor_previous_grapheme(editor, editor->cursor) : editor->cursor - 1U;
    if (!tedit_document_delete(&editor->document, previous, editor->cursor - previous)) return false;
    editor->cursor = previous; editor->anchor = previous; editor->hex_high_nibble = true;
    tedit_editor_document_changed(editor);
    return true;
}

bool tedit_editor_delete_forward(TeditEditor *editor) {
    size_t next;
    if (editor == NULL) return false;
    if (tedit_editor_has_selection(editor)) return tedit_editor_delete_selection(editor);
    if (editor->cursor >= editor->document.length) return true;
    next = editor->kind == TEDIT_EDITOR_TEXT ?
           tedit_editor_next_grapheme(editor, editor->cursor) : editor->cursor + 1U;
    if (!tedit_document_delete(&editor->document, editor->cursor,
                                next - editor->cursor)) return false;
    tedit_editor_document_changed(editor);
    return true;
}

static bool tedit_editor_indent_selection(TeditEditor *editor, bool reverse) {
    uint8_t *input = NULL, *output = NULL;
    size_t low, high, start_line, end_line, region_start, region_end;
    size_t input_length, output_capacity, input_offset = 0U, output_length = 0U;
    size_t line_count, count;
    tedit_editor_selection_range(editor, &low, &high);
    tedit_document_offset_position(&editor->document, low, &start_line, NULL);
    tedit_document_offset_position(&editor->document, high, &end_line, NULL);
    if (end_line > start_line &&
        high == tedit_document_line_start(&editor->document, end_line)) end_line--;
    region_start = tedit_document_line_start(&editor->document, start_line);
    region_end = end_line + 1U < tedit_document_line_count(&editor->document) ?
                 tedit_document_line_start(&editor->document, end_line + 1U) :
                 editor->document.length;
    input_length = region_end - region_start;
    line_count = end_line - start_line + 1U;
    if (!reverse &&
        (line_count > (editor->document.max_bytes - input_length) /
                      editor->tab_width)) return false;
    output_capacity = reverse ? input_length :
                      input_length + line_count * editor->tab_width;
    input = malloc(input_length > 0U ? input_length : 1U);
    output = malloc(output_capacity > 0U ? output_capacity : 1U);
    if (input == NULL || output == NULL ||
        (input_length > 0U &&
         tedit_document_copy(&editor->document, region_start, input,
                              input_length) != input_length)) {
        free(input); free(output); return false;
    }
    while (input_offset < input_length) {
        if (reverse) {
            if (input[input_offset] == (uint8_t)'\t') {
                input_offset++;
            } else {
                count = 0U;
                while (count < editor->tab_width &&
                       input_offset < input_length &&
                       input[input_offset] == (uint8_t)' ') {
                    input_offset++; count++;
                }
            }
        } else {
            memset(output + output_length, ' ', editor->tab_width);
            output_length += editor->tab_width;
        }
        while (input_offset < input_length) {
            uint8_t byte = input[input_offset++];
            output[output_length++] = byte;
            if (byte == (uint8_t)'\r') {
                if (input_offset < input_length &&
                    input[input_offset] == (uint8_t)'\n') {
                    output[output_length++] = input[input_offset++];
                }
                break;
            }
            if (byte == (uint8_t)'\n') break;
        }
    }
    if (!tedit_document_replace(&editor->document, region_start, input_length,
                                 output, output_length)) {
        free(input); free(output); return false;
    }
    editor->anchor = region_start;
    editor->cursor = region_start + output_length;
    editor->selection_active = output_length > 0U;
    tedit_editor_document_changed(editor);
    free(input); free(output);
    return true;
}

bool tedit_editor_tab(TeditEditor *editor, bool reverse) {
    uint8_t spaces[32];
    size_t line, column, count;
    if (editor == NULL || editor->kind != TEDIT_EDITOR_TEXT) return false;
    if (tedit_editor_has_selection(editor)) {
        return tedit_editor_indent_selection(editor, reverse);
    }
    if (reverse) {
        /* Same rule as an outdented selection: one leading tab, or up to one
         * indentation width of leading spaces. */
        size_t start;
        uint8_t byte;
        line = tedit_editor_current_line(editor);
        start = tedit_document_line_start(&editor->document, line);
        count = 0U;
        if (start < editor->document.length &&
            tedit_document_byte_at(&editor->document, start, &byte) &&
            byte == (uint8_t)'\t') {
            count = 1U;
        } else {
            while (count < editor->tab_width && start + count < editor->document.length &&
                   tedit_document_byte_at(&editor->document, start + count, &byte) &&
                   byte == (uint8_t)' ') {
                count++;
            }
        }
        if (count == 0U) return true;
        if (!tedit_document_delete(&editor->document, start, count)) return false;
        if (editor->cursor >= start + count) editor->cursor -= count;
        else if (editor->cursor > start) editor->cursor = start;
        editor->anchor = editor->cursor; editor->selection_active = false;
        tedit_editor_document_changed(editor);
        return true;
    }
    if (editor->tab_width > sizeof(spaces)) return false;
    line = tedit_editor_current_line(editor);
    column = tedit_editor_line_visual_column(editor, line, editor->cursor);
    count = editor->tab_width - column % editor->tab_width;
    memset(spaces, ' ', count);
    return tedit_editor_insert(editor, spaces, count);
}

static bool tedit_editor_codepoint_at(const TeditEditor *editor, size_t offset,
                                       uint32_t *value, size_t *next_offset) {
    uint8_t data[4];
    size_t available = editor->document.length - offset, copied;
    TeditUtf8Codepoint codepoint;
    if (offset >= editor->document.length) return false;
    if (available > sizeof(data)) available = sizeof(data);
    copied = tedit_document_copy(&editor->document, offset, data, available);
    codepoint = tedit_utf8_decode(data, copied);
    if (!codepoint.valid) return false;
    if (value != NULL) *value = codepoint.value;
    if (next_offset != NULL) *next_offset = offset + codepoint.length;
    return true;
}

static size_t tedit_editor_word_left(const TeditEditor *editor, size_t offset) {
    size_t position = offset, previous;
    uint32_t value;
    while (position > 0U) {
        previous = tedit_editor_previous_grapheme(editor, position);
        if (!tedit_editor_codepoint_at(editor, previous, &value, NULL) ||
            tedit_unicode_is_word(value)) break;
        position = previous;
    }
    while (position > 0U) {
        previous = tedit_editor_previous_grapheme(editor, position);
        if (!tedit_editor_codepoint_at(editor, previous, &value, NULL) ||
            !tedit_unicode_is_word(value)) break;
        position = previous;
    }
    return position;
}

static size_t tedit_editor_word_right(const TeditEditor *editor, size_t offset) {
    size_t position = offset, next;
    uint32_t value;
    while (position < editor->document.length) {
        if (!tedit_editor_codepoint_at(editor, position, &value, &next) ||
            !tedit_unicode_is_word(value)) break;
        position = next;
    }
    while (position < editor->document.length) {
        if (!tedit_editor_codepoint_at(editor, position, &value, &next) ||
            tedit_unicode_is_word(value)) break;
        position = next;
    }
    return position;
}

static bool tedit_editor_fold_reserve(TeditEditor *editor, size_t capacity) {
    size_t *lines;
    size_t next;
    if (capacity <= editor->folded_line_capacity) return true;
    next = editor->folded_line_capacity > 0U ? editor->folded_line_capacity : 8U;
    while (next < capacity) {
        if (next > SIZE_MAX / 2U) {
            next = capacity;
            break;
        }
        next *= 2U;
    }
    if (next > SIZE_MAX / sizeof(*lines)) return false;
    lines = realloc(editor->folded_lines, next * sizeof(*lines));
    if (lines == NULL) return false;
    editor->folded_lines = lines;
    editor->folded_line_capacity = next;
    return true;
}

typedef struct TeditEditorFoldReader {
    const TeditDocument *document;
    size_t base;
    size_t count;
    uint8_t data[4096];
} TeditEditorFoldReader;

/* Reads the document through a small window instead of one lookup a byte. */
static bool tedit_editor_fold_byte_at(TeditEditorFoldReader *reader, size_t offset,
                                       uint8_t *byte) {
    if (offset >= reader->document->length) return false;
    if (offset < reader->base || offset - reader->base >= reader->count) {
        reader->base = offset;
        reader->count = tedit_document_copy(reader->document, offset, reader->data,
                                            sizeof(reader->data));
        if (reader->count == 0U) return false;
    }
    *byte = reader->data[offset - reader->base];
    return true;
}

bool tedit_editor_fold_range(const TeditEditor *editor, size_t line,
                              size_t *end_line) {
    bool in_single = false, in_double = false, line_comment = false;
    bool block_comment = false, escaped = false, found_open = false;
    size_t position, line_start, line_end, depth = 0U;
    uint8_t byte, next;
    TeditEditorFoldReader reader;
    if (end_line != NULL) *end_line = line;
    if (editor == NULL || editor->kind != TEDIT_EDITOR_TEXT ||
        line >= tedit_document_line_count(&editor->document)) return false;
    line_start = tedit_document_line_start(&editor->document, line);
    line_end = tedit_document_line_end(&editor->document, line);
    reader.document = &editor->document; reader.base = 0U; reader.count = 0U;
    for (position = line_start; position < editor->document.length; position++) {
        /* The opening brace must be on the line, and the search for its match
         * is bounded so drawing a line never walks a whole large file. */
        if (position >= line_end &&
            (!found_open || position - line_end >= (size_t)TEDIT_EDITOR_FOLD_SCAN_BYTES)) return false;
        if (!tedit_editor_fold_byte_at(&reader, position, &byte)) return false;
        if (line_comment) {
            if (byte == (uint8_t)'\n' || byte == (uint8_t)'\r') line_comment = false;
            continue;
        }
        if (block_comment) {
            if (byte == (uint8_t)'*' &&
                tedit_editor_fold_byte_at(&reader, position + 1U, &next) &&
                next == (uint8_t)'/') {
                block_comment = false;
                position++;
            }
            continue;
        }
        if (in_single || in_double) {
            if (!escaped && ((in_single && byte == (uint8_t)'\'') ||
                             (in_double && byte == (uint8_t)'\"'))) {
                in_single = false;
                in_double = false;
            }
            escaped = !escaped && byte == (uint8_t)'\\';
            if (byte != (uint8_t)'\\') escaped = false;
            continue;
        }
        if (byte == (uint8_t)'/' &&
            tedit_editor_fold_byte_at(&reader, position + 1U, &next)) {
            if (next == (uint8_t)'/') {
                line_comment = true;
                position++;
                continue;
            }
            if (next == (uint8_t)'*') {
                block_comment = true;
                position++;
                continue;
            }
        }
        if (byte == (uint8_t)'\'') {
            in_single = true;
            escaped = false;
            continue;
        }
        if (byte == (uint8_t)'\"') {
            in_double = true;
            escaped = false;
            continue;
        }
        if (byte == (uint8_t)'{') {
            if (!found_open && position >= line_end) return false;
            found_open = true;
            depth++;
            continue;
        }
        if (byte == (uint8_t)'}' && found_open) {
            if (depth == 0U) return false;
            depth--;
            if (depth == 0U) {
                size_t closing_line = line;
                tedit_document_offset_position(&editor->document, position,
                                                &closing_line, NULL);
                if (closing_line <= line) return false;
                if (end_line != NULL) *end_line = closing_line;
                return true;
            }
        }
    }
    return false;
}

bool tedit_editor_line_is_folded(const TeditEditor *editor, size_t line) {
    size_t index;
    if (editor == NULL || !editor->folding_enabled) return false;
    for (index = 0U; index < editor->folded_line_count; index++) {
        if (editor->folded_lines[index] == line) return true;
    }
    return false;
}

bool tedit_editor_line_is_hidden(const TeditEditor *editor, size_t line) {
    size_t index;
    if (editor == NULL || !editor->folding_enabled) return false;
    for (index = 0U; index < editor->folded_line_count; index++) {
        size_t end_line;
        if (tedit_editor_fold_range(editor, editor->folded_lines[index],
                                     &end_line) &&
            line > editor->folded_lines[index] && line <= end_line) {
            return true;
        }
    }
    return false;
}

size_t tedit_editor_next_visible_line(const TeditEditor *editor, size_t line) {
    size_t line_count;
    if (editor == NULL) return 0U;
    line_count = tedit_document_line_count(&editor->document);
    if (line_count == 0U || line >= line_count - 1U) return line_count > 0U ? line_count - 1U : 0U;
    do {
        line++;
    } while (line + 1U < line_count && tedit_editor_line_is_hidden(editor, line));
    return tedit_editor_line_is_hidden(editor, line) ? line_count - 1U : line;
}

size_t tedit_editor_previous_visible_line(const TeditEditor *editor,
                                           size_t line) {
    size_t index;
    if (editor == NULL || line == 0U) return 0U;
    line--;
    for (index = 0U; index < editor->folded_line_count; index++) {
        size_t end_line;
        if (tedit_editor_fold_range(editor, editor->folded_lines[index],
                                     &end_line) &&
            line > editor->folded_lines[index] && line <= end_line) {
            return editor->folded_lines[index];
        }
    }
    return line;
}

void tedit_editor_clear_folds(TeditEditor *editor) {
    if (editor != NULL) editor->folded_line_count = 0U;
}

bool tedit_editor_toggle_fold(TeditEditor *editor, size_t line) {
    size_t index, end_line;
    if (editor == NULL || !editor->folding_enabled ||
        !tedit_editor_fold_range(editor, line, &end_line)) return false;
    for (index = 0U; index < editor->folded_line_count; index++) {
        if (editor->folded_lines[index] == line) {
            memmove(editor->folded_lines + index, editor->folded_lines + index + 1U,
                    (editor->folded_line_count - index - 1U) *
                    sizeof(*editor->folded_lines));
            editor->folded_line_count--;
            tedit_editor_set_status(editor, "Fold expanded.");
            return true;
        }
    }
    if (!tedit_editor_fold_reserve(editor, editor->folded_line_count + 1U)) {
        tedit_editor_set_status(editor, "Cannot store fold state.");
        return false;
    }
    editor->folded_lines[editor->folded_line_count++] = line;
    (void)end_line;
    tedit_editor_set_status(editor, "Fold collapsed.");
    return true;
}

static size_t tedit_editor_move_visible_line(const TeditEditor *editor,
                                              size_t line, size_t count,
                                              bool backwards) {
    while (count > 0U) {
        size_t next = backwards ?
                      tedit_editor_previous_visible_line(editor, line) :
                      tedit_editor_next_visible_line(editor, line);
        if (next == line) break;
        line = next;
        count--;
    }
    return line;
}

/*
 * With wrapping on, Up/Down move by displayed rows and PageUp/PageDown by one
 * screen of rows.  The preferred column is the column within the row, and the
 * target stays on its row: a cursor at the first grapheme of the next row
 * would be drawn there instead.
 */
static size_t tedit_editor_move_wrapped_rows(TeditEditor *editor, size_t line,
                                              size_t count, bool backwards) {
    size_t columns = editor->wrap_columns, row, row_count, row_start, row_visual, target;
    row = tedit_editor_wrap_row_of(editor, line, editor->cursor, columns);
    row_count = tedit_editor_wrap_rows(editor, line, columns);
    if (editor->preferred_column == SIZE_MAX) {
        tedit_editor_wrap_row_start(editor, line, columns, row, &row_start, &row_visual);
        editor->preferred_column =
            tedit_editor_line_visual_column(editor, line, editor->cursor) - row_visual;
    }
    while (count > 0U) {
        if (backwards && row > 0U) {
            row--;
        } else if (!backwards && row + 1U < row_count) {
            row++;
        } else {
            size_t next = backwards ? tedit_editor_previous_visible_line(editor, line) :
                          tedit_editor_next_visible_line(editor, line);
            if (next == line) break;
            line = next;
            row_count = tedit_editor_wrap_rows(editor, line, columns);
            row = backwards ? row_count - 1U : 0U;
        }
        count--;
    }
    tedit_editor_wrap_row_start(editor, line, columns, row, &row_start, &row_visual);
    target = tedit_editor_offset_for_column(editor, line, row_visual + editor->preferred_column);
    if (row + 1U < row_count) {
        size_t next_start;
        tedit_editor_wrap_row_start(editor, line, columns, row + 1U, &next_start, NULL);
        if (target >= next_start) target = tedit_editor_previous_grapheme(editor, next_start);
    }
    return target < row_start ? row_start : target;
}

void tedit_editor_move(TeditEditor *editor, TeditEditorMove movement, bool extend_selection) {
    size_t target = editor != NULL ? editor->cursor : 0U, line, lines, column;
    bool vertical;
    if (editor == NULL) return;
    vertical = movement == TEDIT_EDITOR_MOVE_UP ||
               movement == TEDIT_EDITOR_MOVE_DOWN ||
               movement == TEDIT_EDITOR_MOVE_PAGE_UP ||
               movement == TEDIT_EDITOR_MOVE_PAGE_DOWN;
    if (extend_selection && !editor->selection_active) {
        editor->anchor = editor->cursor; editor->selection_active = true;
    }
    switch (movement) {
    case TEDIT_EDITOR_MOVE_LEFT:
        target = editor->kind == TEDIT_EDITOR_TEXT ?
                 tedit_editor_previous_grapheme(editor, editor->cursor) :
                 (editor->cursor > 0U ? editor->cursor - 1U : 0U);
        break;
    case TEDIT_EDITOR_MOVE_RIGHT:
        target = editor->kind == TEDIT_EDITOR_TEXT ?
                 tedit_editor_next_grapheme(editor, editor->cursor) :
                 (editor->cursor < editor->document.length ? editor->cursor + 1U : editor->document.length);
        break;
    case TEDIT_EDITOR_MOVE_WORD_LEFT: target = tedit_editor_word_left(editor, editor->cursor); break;
    case TEDIT_EDITOR_MOVE_WORD_RIGHT: target = tedit_editor_word_right(editor, editor->cursor); break;
    case TEDIT_EDITOR_MOVE_HOME:
        line = tedit_editor_current_line(editor); target = tedit_document_line_start(&editor->document, line); break;
    case TEDIT_EDITOR_MOVE_END:
        line = tedit_editor_current_line(editor); target = tedit_document_line_end(&editor->document, line); break;
    case TEDIT_EDITOR_MOVE_DOCUMENT_HOME: target = 0U; break;
    case TEDIT_EDITOR_MOVE_DOCUMENT_END: target = editor->document.length; break;
    case TEDIT_EDITOR_MOVE_UP:
    case TEDIT_EDITOR_MOVE_DOWN:
    case TEDIT_EDITOR_MOVE_PAGE_UP:
    case TEDIT_EDITOR_MOVE_PAGE_DOWN:
        if (editor->kind == TEDIT_EDITOR_HEX) {
            size_t row = editor->cursor / 16U;
            size_t maximum = editor->document.length / 16U;
            size_t available;
            lines = movement == TEDIT_EDITOR_MOVE_PAGE_UP ||
                    movement == TEDIT_EDITOR_MOVE_PAGE_DOWN ?
                    (editor->page_rows > 0U ? editor->page_rows : 1U) : 1U;
            if (editor->preferred_column == SIZE_MAX) {
                editor->preferred_column = editor->cursor % 16U;
            }
            column = editor->preferred_column;
            if (movement == TEDIT_EDITOR_MOVE_UP ||
                movement == TEDIT_EDITOR_MOVE_PAGE_UP) {
                row = row > lines ? row - lines : 0U;
            } else {
                row = lines > maximum - row ? maximum : row + lines;
            }
            available = editor->document.length - row * 16U;
            if (available > 16U) available = 16U;
            if (column > available) column = available;
            target = row * 16U + column;
            break;
        }
        line = tedit_editor_current_line(editor);
        lines = movement == TEDIT_EDITOR_MOVE_PAGE_UP || movement == TEDIT_EDITOR_MOVE_PAGE_DOWN ?
                (editor->page_rows > 0U ? editor->page_rows : 1U) : 1U;
        if (editor->wrap_text && editor->wrap_columns > 0U) {
            target = tedit_editor_move_wrapped_rows(
                editor, line, lines,
                movement == TEDIT_EDITOR_MOVE_UP || movement == TEDIT_EDITOR_MOVE_PAGE_UP);
            break;
        }
        if (editor->preferred_column == SIZE_MAX) {
            editor->preferred_column =
                tedit_editor_line_visual_column(editor, line,
                                                 editor->cursor);
        }
        column = editor->preferred_column;
        line = tedit_editor_move_visible_line(
            editor, line, lines,
            movement == TEDIT_EDITOR_MOVE_UP ||
            movement == TEDIT_EDITOR_MOVE_PAGE_UP);
        target = tedit_editor_offset_for_column(editor, line, column);
        break;
    }
    editor->cursor = target;
    if (!vertical) editor->preferred_column = SIZE_MAX;
    if (!extend_selection) {
        editor->anchor = target; editor->selection_active = false;
    } else if (editor->cursor == editor->anchor) {
        editor->selection_active = false;
    }
    editor->hex_high_nibble = true;
}

/*
 * Returns the start of the grapheme containing offset, or offset itself when
 * it is already a boundary.  HEX documents have a boundary at every byte.
 */
static size_t tedit_editor_snap_boundary(const TeditEditor *editor, size_t offset) {
    size_t position;
    if (offset >= editor->document.length) return editor->document.length;
    if (editor->kind != TEDIT_EDITOR_TEXT || offset == 0U) return offset;
    position = tedit_editor_previous_grapheme(editor, offset);
    if (position >= offset) return offset;
    while (position < offset) {
        size_t next = tedit_editor_next_grapheme(editor, position);
        if (next >= offset) return next == offset ? offset : position;
        position = next;
    }
    return offset;
}

/*
 * Undo and redo place the cursor where the edit happened: after the restored
 * text in a text document, on the changed byte in a HEX document.  Any
 * selection, partial UTF-8 input and half-typed HEX byte are discarded.
 */
static void tedit_editor_history_applied(TeditEditor *editor, size_t offset,
                                          size_t length, const char *status) {
    size_t target = editor->kind == TEDIT_EDITOR_TEXT ? offset + length : offset;
    editor->cursor = tedit_editor_snap_boundary(editor, target);
    editor->anchor = editor->cursor;
    editor->selection_active = false;
    editor->hex_high_nibble = true;
    editor->pending_utf8_length = 0U;
    editor->pending_utf8_expected = 0U;
    tedit_editor_document_changed(editor);
    tedit_editor_set_status(editor, status);
}

bool tedit_editor_undo(TeditEditor *editor) {
    size_t offset, length;
    if (editor == NULL || !tedit_document_can_undo(&editor->document)) return false;
    offset = editor->document.history[editor->document.history_index - 1U].offset;
    length = editor->document.history[editor->document.history_index - 1U].before_length;
    if (!tedit_document_undo(&editor->document)) return false;
    tedit_editor_history_applied(editor, offset, length, "Undo.");
    return true;
}

bool tedit_editor_redo(TeditEditor *editor) {
    size_t offset, length;
    if (editor == NULL || !tedit_document_can_redo(&editor->document)) return false;
    offset = editor->document.history[editor->document.history_index].offset;
    length = editor->document.history[editor->document.history_index].after_length;
    if (!tedit_document_redo(&editor->document)) return false;
    tedit_editor_history_applied(editor, offset, length, "Redo.");
    return true;
}

static uint8_t tedit_editor_fold_ascii(uint8_t byte) {
    return byte >= (uint8_t)'A' && byte <= (uint8_t)'Z' ? (uint8_t)(byte + ('a' - 'A')) : byte;
}

static bool tedit_editor_match_at(const TeditEditor *editor, size_t offset) {
    size_t index, end;
    if (editor->search_length == 0U || offset > editor->document.length ||
        editor->search_length > editor->document.length - offset) return false;
    end = offset + editor->search_length;
    if (editor->kind == TEDIT_EDITOR_TEXT) {
        if (offset > 0U) {
            size_t previous =
                tedit_editor_previous_grapheme(editor, offset);
            if (tedit_editor_next_grapheme(editor, previous) != offset) {
                return false;
            }
        }
        if (end < editor->document.length) {
            size_t previous =
                tedit_editor_previous_grapheme(editor, end);
            if (tedit_editor_next_grapheme(editor, previous) != end) {
                return false;
            }
        }
    }
    for (index = 0U; index < editor->search_length; index++) {
        uint8_t byte;
        uint8_t wanted = (uint8_t)editor->search[index];
        if (!tedit_document_byte_at(&editor->document, offset + index, &byte)) return false;
        if (!editor->search_case_sensitive) {
            byte = tedit_editor_fold_ascii(byte); wanted = tedit_editor_fold_ascii(wanted);
        }
        if (byte != wanted) return false;
    }
    if (editor->search_whole_word) {
        uint32_t value;
        if (offset > 0U) {
            size_t previous = tedit_editor_previous_grapheme(editor, offset);
            if (tedit_editor_codepoint_at(editor, previous, &value, NULL) &&
                tedit_unicode_is_word(value)) return false;
        }
        if (offset + editor->search_length < editor->document.length &&
            tedit_editor_codepoint_at(editor, offset + editor->search_length, &value, NULL) &&
            tedit_unicode_is_word(value)) return false;
    }
    return true;
}

/* Both steps move strictly, so every scan below terminates. */
static size_t tedit_editor_search_step_forward(const TeditEditor *editor, size_t position) {
    if (position >= editor->document.length) return editor->document.length;
    return editor->kind == TEDIT_EDITOR_TEXT ?
           tedit_editor_next_grapheme(editor, position) : position + 1U;
}

static size_t tedit_editor_search_step_backward(const TeditEditor *editor, size_t position) {
    size_t previous;
    if (position == 0U) return 0U;
    if (editor->kind != TEDIT_EDITOR_TEXT) return position - 1U;
    previous = tedit_editor_previous_grapheme(editor, position);
    return previous < position ? previous : position - 1U;
}

static bool tedit_editor_search_found(TeditEditor *editor, size_t position) {
    editor->anchor = position; editor->cursor = position + editor->search_length;
    editor->selection_active = true;
    editor->preferred_column = SIZE_MAX;
    editor->hex_high_nibble = true;
    tedit_editor_set_status(editor, "Match found.");
    return true;
}

/*
 * Forward search starts at the cursor, or after the current selection, and
 * wraps to the start.  Backward search looks for a match starting before the
 * cursor or the current selection and wraps to the end, so repeating it walks
 * through earlier matches instead of finding the current one again.
 */
bool tedit_editor_find_next(TeditEditor *editor, bool backwards) {
    size_t position, limit, low, high, length;
    if (editor == NULL || editor->search_length == 0U) return false;
    length = editor->document.length;
    low = editor->cursor < editor->anchor ? editor->cursor : editor->anchor;
    high = editor->cursor > editor->anchor ? editor->cursor : editor->anchor;
    if (!tedit_editor_has_selection(editor)) low = high = editor->cursor;
    limit = tedit_editor_snap_boundary(editor, backwards ? low : high);
    if (backwards) {
        position = limit;
        while (position > 0U) {
            position = tedit_editor_search_step_backward(editor, position);
            if (tedit_editor_match_at(editor, position)) {
                return tedit_editor_search_found(editor, position);
            }
        }
        position = length;
        while (position > limit) {
            position = tedit_editor_search_step_backward(editor, position);
            if (position < limit) break;
            if (tedit_editor_match_at(editor, position)) {
                return tedit_editor_search_found(editor, position);
            }
        }
    } else {
        for (position = limit; position < length;
             position = tedit_editor_search_step_forward(editor, position)) {
            if (tedit_editor_match_at(editor, position)) {
                return tedit_editor_search_found(editor, position);
            }
        }
        for (position = 0U; position < limit;
             position = tedit_editor_search_step_forward(editor, position)) {
            if (tedit_editor_match_at(editor, position)) {
                return tedit_editor_search_found(editor, position);
            }
        }
    }
    tedit_editor_set_status(editor, "No match found."); return false;
}

void tedit_editor_search_prompt(const TeditEditor *editor, char *output, size_t capacity) {
    static const char digits[] = "0123456789ABCDEF";
    size_t used = 0U, index, length;
    if (output == NULL || capacity == 0U) return;
    output[0] = '\0';
    if (editor == NULL) return;
    length = editor->search_length < sizeof(editor->search) ?
             editor->search_length : sizeof(editor->search);
    if (!editor->search_is_binary) {
        if (length >= capacity) length = capacity - 1U;
        if (length > 0U) memcpy(output, editor->search, length);
        output[length] = '\0';
        return;
    }
    if (capacity < 5U) return;
    memcpy(output, "hex:", 4U); used = 4U;
    /* Each byte needs a separator and two digits; stop at the last that fits. */
    for (index = 0U; index < length && capacity - used > 3U; index++) {
        uint8_t byte = (uint8_t)editor->search[index];
        if (index > 0U) output[used++] = ' ';
        output[used++] = digits[byte >> 4U];
        output[used++] = digits[byte & 0x0fU];
    }
    output[used] = '\0';
}

bool tedit_editor_replace_current(TeditEditor *editor) {
    size_t start, end;
    if (editor == NULL || !tedit_editor_has_selection(editor)) return false;
    tedit_editor_selection_range(editor, &start, &end);
    if (end - start != editor->search_length || !tedit_editor_match_at(editor, start)) return false;
    if (!tedit_document_replace(&editor->document, start, end - start,
                                 (const uint8_t *)editor->replacement,
                                 editor->replacement_length)) return false;
    editor->cursor = start + editor->replacement_length; editor->anchor = editor->cursor;
    editor->selection_active = false;
    tedit_editor_document_changed(editor);
    return true;
}

size_t tedit_editor_replace_all(TeditEditor *editor) {
    uint8_t *output;
    size_t position = 0U, count = 0U, output_length = 0U;
    size_t capacity;
    if (editor == NULL || editor->search_length == 0U) return 0U;
    capacity = editor->document.length > 0U ? editor->document.length : 1U;
    output = malloc(capacity);
    if (output == NULL) {
        tedit_editor_set_status(editor, "Cannot allocate Replace All output.");
        return 0U;
    }
    while (position < editor->document.length) {
        if (tedit_editor_match_at(editor, position)) {
            size_t wanted;
            if (editor->replacement_length > editor->document.max_bytes ||
                output_length > editor->document.max_bytes -
                                editor->replacement_length) {
                free(output);
                tedit_editor_set_status(
                    editor, "Replace All would exceed the document limit.");
                return 0U;
            }
            wanted = output_length + editor->replacement_length;
            if (wanted > capacity) {
                size_t next = capacity;
                uint8_t *grown;
                while (next < wanted) {
                    if (next > editor->document.max_bytes / 2U) {
                        next = editor->document.max_bytes; break;
                    }
                    next *= 2U;
                }
                grown = realloc(output, next);
                if (grown == NULL) {
                    free(output);
                    tedit_editor_set_status(
                        editor, "Cannot allocate Replace All output.");
                    return 0U;
                }
                output = grown; capacity = next;
            }
            if (editor->replacement_length > 0U) {
                memcpy(output + output_length, editor->replacement,
                       editor->replacement_length);
            }
            output_length = wanted;
            position += editor->search_length; count++;
        } else {
            uint8_t byte;
            if (output_length == capacity) {
                size_t next = capacity > editor->document.max_bytes / 2U ?
                              editor->document.max_bytes : capacity * 2U;
                uint8_t *grown;
                if (next <= capacity) {
                    free(output);
                    tedit_editor_set_status(
                        editor, "Replace All would exceed the document limit.");
                    return 0U;
                }
                grown = realloc(output, next);
                if (grown == NULL) {
                    free(output);
                    tedit_editor_set_status(
                        editor, "Cannot allocate Replace All output.");
                    return 0U;
                }
                output = grown; capacity = next;
            }
            if (!tedit_document_byte_at(&editor->document, position, &byte)) {
                free(output);
                tedit_editor_set_status(editor, "Cannot read Replace All input.");
                return 0U;
            }
            output[output_length++] = byte;
            position++;
        }
    }
    if (count == 0U) {
        free(output); return 0U;
    }
    if (!tedit_document_replace(&editor->document, 0U,
                                 editor->document.length,
                                 output, output_length)) {
        free(output);
        tedit_editor_set_status(
            editor, "Cannot apply Replace All within document limits.");
        return 0U;
    }
    free(output);
    editor->cursor = output_length;
    tedit_editor_clear_selection(editor);
    tedit_editor_document_changed(editor);
    return count;
}

bool tedit_editor_goto_line(TeditEditor *editor, size_t one_based_line) {
    size_t count;
    if (editor == NULL || one_based_line == 0U) return false;
    count = tedit_document_line_count(&editor->document);
    if (one_based_line > count) return false;
    editor->cursor = tedit_document_line_start(&editor->document, one_based_line - 1U);
    editor->preferred_column = SIZE_MAX;
    tedit_editor_clear_selection(editor); return true;
}

void tedit_editor_select_word_at(TeditEditor *editor, size_t offset) {
    size_t start, end, next;
    uint32_t value;
    bool word;
    if (editor == NULL || editor->kind != TEDIT_EDITOR_TEXT ||
        offset >= editor->document.length) return;
    if (!tedit_editor_codepoint_at(editor, offset, &value, &next)) return;
    word = tedit_unicode_is_word(value);
    start = offset;
    while (start > 0U) {
        size_t previous = tedit_editor_previous_grapheme(editor, start);
        if (!tedit_editor_codepoint_at(editor, previous, &value, NULL)) break;
        if (tedit_unicode_is_word(value) != word) break;
        start = previous;
    }
    end = next;
    while (end < editor->document.length &&
           tedit_editor_codepoint_at(editor, end, &value, &next) &&
           tedit_unicode_is_word(value) == word) end = next;
    editor->anchor = start; editor->cursor = end; editor->selection_active = end > start;
    editor->preferred_column = SIZE_MAX;
}

void tedit_editor_select_line_at(TeditEditor *editor, size_t line) {
    size_t start, end, next;
    if (editor == NULL || line >= tedit_document_line_count(&editor->document)) return;
    start = tedit_document_line_start(&editor->document, line);
    end = tedit_document_line_end(&editor->document, line);
    next = line + 1U < tedit_document_line_count(&editor->document) ?
           tedit_document_line_start(&editor->document, line + 1U) : end;
    editor->anchor = start; editor->cursor = next; editor->selection_active = next > start;
    editor->preferred_column = SIZE_MAX;
}

static bool tedit_editor_bracket_pair(uint8_t byte, uint8_t *open,
                                       uint8_t *close, bool *forward) {
    switch (byte) {
    case '(': *open = '('; *close = ')'; *forward = true; return true;
    case '[': *open = '['; *close = ']'; *forward = true; return true;
    case '{': *open = '{'; *close = '}'; *forward = true; return true;
    case ')': *open = '('; *close = ')'; *forward = false; return true;
    case ']': *open = '['; *close = ']'; *forward = false; return true;
    case '}': *open = '{'; *close = '}'; *forward = false; return true;
    default: return false;
    }
}

static bool tedit_editor_scan_bracket(TeditEditor *editor, size_t at,
                                       uint8_t open, uint8_t close,
                                       bool forward, size_t *match) {
    uint8_t buffer[4096];
    size_t depth = 0U;
    if (forward) {
        size_t position = at;
        while (position < editor->document.length) {
            size_t length = editor->document.length - position, index;
            if (length > sizeof(buffer)) length = sizeof(buffer);
            if (tedit_document_copy(&editor->document, position, buffer,
                                     length) != length) return false;
            for (index = 0U; index < length; index++) {
                if (buffer[index] == open) depth++;
                else if (buffer[index] == close) {
                    if (depth == 0U) return false;
                    depth--;
                    if (depth == 0U) {
                        *match = position + index; return true;
                    }
                }
            }
            position += length;
        }
    } else {
        size_t position = at + 1U;
        while (position > 0U) {
            size_t start = position > sizeof(buffer) ?
                           position - sizeof(buffer) : 0U;
            size_t length = position - start, index;
            if (tedit_document_copy(&editor->document, start, buffer,
                                     length) != length) return false;
            index = length;
            while (index > 0U) {
                index--;
                if (buffer[index] == close) depth++;
                else if (buffer[index] == open) {
                    if (depth == 0U) return false;
                    depth--;
                    if (depth == 0U) {
                        *match = start + index; return true;
                    }
                }
            }
            position = start;
        }
    }
    return false;
}

bool tedit_editor_matching_bracket(TeditEditor *editor, size_t *at,
                                    size_t *match) {
    uint8_t byte = 0U, open = 0U, close = 0U;
    bool forward = true;
    size_t bracket_at = editor != NULL ? editor->cursor : 0U;
    if (editor == NULL || editor->kind != TEDIT_EDITOR_TEXT) return false;
    if (editor->bracket_cache_valid &&
        editor->bracket_document_state == editor->document.current_state &&
        editor->bracket_cursor == editor->cursor) {
        if (at != NULL) *at = editor->bracket_at;
        if (match != NULL) *match = editor->bracket_match;
        return editor->bracket_found;
    }
    editor->bracket_cache_valid = true;
    editor->bracket_document_state = editor->document.current_state;
    editor->bracket_cursor = editor->cursor; editor->bracket_found = false;
    if (bracket_at >= editor->document.length ||
        !tedit_document_byte_at(&editor->document, bracket_at, &byte) ||
        !tedit_editor_bracket_pair(byte, &open, &close, &forward)) {
        if (editor->cursor == 0U) return false;
        bracket_at = editor->cursor - 1U;
        if (!tedit_document_byte_at(&editor->document, bracket_at, &byte) ||
            !tedit_editor_bracket_pair(byte, &open, &close, &forward)) return false;
    }
    editor->bracket_at = bracket_at;
    editor->bracket_found = tedit_editor_scan_bracket(
        editor, bracket_at, open, close, forward, &editor->bracket_match);
    if (at != NULL) *at = editor->bracket_at;
    if (match != NULL) *match = editor->bracket_match;
    return editor->bracket_found;
}

static int tedit_editor_hex_value(uint8_t character) {
    if (character >= (uint8_t)'0' && character <= (uint8_t)'9') return (int)(character - (uint8_t)'0');
    if (character >= (uint8_t)'a' && character <= (uint8_t)'f') return (int)(character - (uint8_t)'a') + 10;
    if (character >= (uint8_t)'A' && character <= (uint8_t)'F') return (int)(character - (uint8_t)'A') + 10;
    return -1;
}

bool tedit_editor_hex_input(TeditEditor *editor, uint8_t character) {
    uint8_t value;
    int nibble;
    if (editor == NULL || editor->kind != TEDIT_EDITOR_HEX) return false;
    if (editor->hex_ascii_focus) return tedit_editor_insert(editor, &character, 1U);
    nibble = tedit_editor_hex_value(character);
    if (nibble < 0) return false;
    if (tedit_editor_has_selection(editor) && !tedit_editor_delete_selection(editor)) return false;
    if (editor->hex_high_nibble &&
        (editor->cursor >= editor->document.length || editor->insert_mode)) {
        value = (uint8_t)((unsigned)nibble << 4U);
        if (!tedit_document_insert(&editor->document, editor->cursor,
                                    &value, 1U)) return false;
    } else if (!tedit_document_byte_at(&editor->document, editor->cursor, &value)) {
        return false;
    } else {
        if (editor->hex_high_nibble) {
            value = (uint8_t)(((unsigned)nibble << 4U) | (value & 0x0fU));
        } else {
            value = (uint8_t)((value & 0xf0U) | (unsigned)nibble);
        }
        if (!tedit_document_replace(&editor->document, editor->cursor, 1U,
                                     &value, 1U)) return false;
    }
    tedit_editor_document_changed(editor);
    if (editor->hex_high_nibble) editor->hex_high_nibble = false;
    else {
        editor->hex_high_nibble = true;
        if (editor->cursor < editor->document.length) editor->cursor++;
        editor->anchor = editor->cursor;
    }
    return true;
}

bool tedit_editor_hex_toggle_column(TeditEditor *editor) {
    if (editor == NULL || editor->kind != TEDIT_EDITOR_HEX) return false;
    editor->hex_ascii_focus = !editor->hex_ascii_focus; editor->hex_high_nibble = true;
    return true;
}
