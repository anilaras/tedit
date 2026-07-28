#include "tuicon/editor.h"
#include "tuicon/unicode.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void tuicon_editor_set_status(TuiconEditor *editor, const char *status) {
    if (editor != NULL && status != NULL) {
        (void)snprintf(editor->status, sizeof(editor->status), "%s", status);
    }
}

static void tuicon_editor_document_changed(TuiconEditor *editor) {
    if (editor == NULL) return;
    tuicon_lint_invalidate(&editor->lint);
    editor->syntax_valid_lines = 0U;
    editor->bracket_cache_valid = false;
    editor->selection_metric_valid = false;
    editor->preferred_column = SIZE_MAX;
    /* Line numbers cease to identify the same regions after an edit.  Clear
     * local fold state rather than risking a stale range hiding new text. */
    editor->folded_line_count = 0U;
    if (editor->document.undo_truncated) {
        tuicon_editor_set_status(
            editor,
            "Edit applied; the undo-history limit discarded older entries.");
        editor->document.undo_truncated = false;
    }
}

void tuicon_editor_init(TuiconEditor *editor, TuiconEditorKind kind) {
    if (editor == NULL) return;
    memset(editor, 0, sizeof(*editor));
    tuicon_document_init(&editor->document, TUICON_DOCUMENT_DEFAULT_MAX_BYTES,
                         TUICON_DOCUMENT_DEFAULT_UNDO_BYTES);
    tuicon_file_info_init(&editor->file);
    tuicon_lint_init(&editor->lint);
    editor->kind = kind; editor->line_numbers = true; editor->insert_mode = true;
    editor->auto_indent = true; editor->wrap_text = true;
    editor->folding_enabled = true;
    editor->hex_high_nibble = true; editor->tab_width = 4U;
    editor->page_rows = 20U; editor->preferred_column = SIZE_MAX;
    editor->pending_fold_line = SIZE_MAX;
    editor->viewport_detached = false;
    editor->search_case_sensitive = true;
    tuicon_editor_set_status(editor, kind == TUICON_EDITOR_HEX ?
                            "HEX editor ready." : "Text editor ready.");
}

void tuicon_editor_destroy(TuiconEditor *editor) {
    if (editor == NULL) return;
    tuicon_lint_destroy(&editor->lint);
    tuicon_document_destroy(&editor->document);
    free(editor->syntax_states); free(editor->syntax_line_buffer);
    free(editor->folded_lines);
    memset(editor, 0, sizeof(*editor));
}

bool tuicon_editor_new_text(TuiconEditor *editor, const uint8_t *text, size_t length,
                            bool dirty) {
    if (editor == NULL || (text == NULL && length != 0U) || !tuicon_utf8_validate(text, length)) return false;
    editor->kind = TUICON_EDITOR_TEXT;
    editor->syntax_plugin = NULL;
    editor->syntax_enabled = false;
    editor->syntax_valid_lines = 0U;
    tuicon_file_info_init(&editor->file);
    if (!tuicon_document_set(&editor->document, text, length)) return false;
    if (dirty) {
        tuicon_document_mark_dirty(&editor->document);
    } else {
        tuicon_document_mark_clean(&editor->document);
    }
    editor->cursor = length; editor->anchor = length; editor->selection_active = false;
    editor->scroll_line = 0U; editor->scroll_column = 0U;
    editor->scroll_wrap_row = 0U;
    editor->viewport_detached = false;
    tuicon_editor_document_changed(editor);
    tuicon_editor_set_status(editor, dirty ? "Unsaved text opened." : "New text document.");
    return true;
}

TuiconFileResult tuicon_editor_open(TuiconEditor *editor, const char *path,
                                    const char *encoding, char *error, size_t error_capacity) {
    TuiconFileResult result;
    if (editor == NULL) return TUICON_FILE_INVALID;
    result = tuicon_file_load(path, encoding, &editor->document, &editor->file,
                              error, error_capacity);
    if (result == TUICON_FILE_OK) {
        uint8_t first_line[256];
        size_t first_length = tuicon_document_line_end(&editor->document, 0U);
        if (first_length > sizeof(first_line)) first_length = sizeof(first_line);
        if (first_length > 0U) {
            (void)tuicon_document_copy(&editor->document, 0U, first_line, first_length);
        }
        editor->kind = editor->file.is_binary ? TUICON_EDITOR_HEX : TUICON_EDITOR_TEXT;
        editor->cursor = 0U; editor->anchor = 0U; editor->selection_active = false;
        editor->scroll_line = 0U; editor->scroll_column = 0U;
        editor->scroll_wrap_row = 0U;
        editor->viewport_detached = false;
        editor->hex_high_nibble = true; editor->hex_ascii_focus = false;
        editor->syntax_enabled = editor->kind == TUICON_EDITOR_TEXT &&
                                 tuicon_syntax_detect(editor->file.display_path, first_line, first_length,
                                                      &editor->syntax);
        editor->syntax_plugin = NULL;
        editor->syntax_valid_lines = 0U;
        tuicon_editor_document_changed(editor);
        tuicon_editor_set_status(editor, editor->kind == TUICON_EDITOR_HEX ?
                                "Binary file opened in HEX mode." : "Text file opened.");
    }
    return result;
}

TuiconFileResult tuicon_editor_save(TuiconEditor *editor, bool overwrite_conflict,
                                    char *error, size_t error_capacity) {
    TuiconFileResult result;
    if (editor == NULL) return TUICON_FILE_INVALID;
    result = tuicon_file_save(&editor->document, &editor->file, overwrite_conflict,
                              error, error_capacity);
    if (result == TUICON_FILE_OK) tuicon_editor_set_status(editor, "File saved.");
    return result;
}

bool tuicon_editor_has_selection(const TuiconEditor *editor) {
    return editor != NULL && editor->selection_active && editor->cursor != editor->anchor;
}

void tuicon_editor_selection_range(const TuiconEditor *editor, size_t *start, size_t *end) {
    size_t low = 0U, high = 0U;
    if (editor != NULL && tuicon_editor_has_selection(editor)) {
        low = editor->cursor < editor->anchor ? editor->cursor : editor->anchor;
        high = editor->cursor > editor->anchor ? editor->cursor : editor->anchor;
    }
    if (start != NULL) *start = low;
    if (end != NULL) *end = high;
}

void tuicon_editor_clear_selection(TuiconEditor *editor) {
    if (editor == NULL) return;
    editor->selection_active = false; editor->anchor = editor->cursor;
}

void tuicon_editor_select_all(TuiconEditor *editor) {
    if (editor == NULL) return;
    editor->anchor = 0U; editor->cursor = editor->document.length;
    editor->selection_active = editor->document.length > 0U;
    editor->preferred_column = SIZE_MAX;
}

bool tuicon_editor_copy_selection(const TuiconEditor *editor, uint8_t **data, size_t *length) {
    size_t start, end;
    uint8_t *copy;
    if (data == NULL || length == NULL || !tuicon_editor_has_selection(editor)) return false;
    tuicon_editor_selection_range(editor, &start, &end);
    copy = malloc(end - start);
    if (copy == NULL || tuicon_document_copy(&editor->document, start, copy, end - start) != end - start) {
        free(copy); return false;
    }
    *data = copy; *length = end - start; return true;
}

size_t tuicon_editor_selection_graphemes(TuiconEditor *editor) {
    uint8_t buffer[8192U + TUICON_EDITOR_GRAPHEME_CAPACITY];
    size_t start, end, document_offset, carry = 0U, count = 0U;
    if (editor == NULL || editor->kind != TUICON_EDITOR_TEXT ||
        !tuicon_editor_has_selection(editor)) return 0U;
    tuicon_editor_selection_range(editor, &start, &end);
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
        if (tuicon_document_copy(&editor->document, document_offset,
                                 buffer + carry, take) != take) break;
        total = carry + take;
        while (position < total) {
            size_t next = tuicon_utf8_next_grapheme(
                buffer, total, position);
            if (next <= position) next = position + 1U;
            if (next == total && document_offset + take < end) break;
            count++; position = next;
        }
        if (position < total) {
            carry = total - position;
            if (carry > TUICON_EDITOR_GRAPHEME_CAPACITY) {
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

bool tuicon_editor_delete_selection(TuiconEditor *editor) {
    size_t start, end;
    if (!tuicon_editor_has_selection(editor)) return true;
    tuicon_editor_selection_range(editor, &start, &end);
    if (!tuicon_document_delete(&editor->document, start, end - start)) return false;
    editor->cursor = start; editor->anchor = start; editor->selection_active = false;
    editor->hex_high_nibble = true;
    tuicon_editor_document_changed(editor);
    return true;
}

static size_t tuicon_editor_next_grapheme(const TuiconEditor *editor, size_t offset) {
    uint8_t text[TUICON_EDITOR_GRAPHEME_CAPACITY];
    size_t available, copied, next;
    if (offset >= editor->document.length) return editor->document.length;
    available = editor->document.length - offset;
    if (available > sizeof(text)) available = sizeof(text);
    copied = tuicon_document_copy(&editor->document, offset, text, available);
    next = tuicon_utf8_next_grapheme(text, copied, 0U);
    if (next == 0U || next > copied) next = 1U;
    return offset + next;
}

static size_t tuicon_editor_previous_grapheme(const TuiconEditor *editor, size_t offset) {
    uint8_t text[TUICON_EDITOR_GRAPHEME_CAPACITY];
    size_t start, copied, relative;
    uint8_t byte;
    if (offset == 0U) return 0U;
    start = offset > sizeof(text) ? offset - sizeof(text) : 0U;
    while (start < offset && tuicon_document_byte_at(&editor->document, start, &byte) &&
           (byte & 0xc0U) == 0x80U) start++;
    copied = tuicon_document_copy(&editor->document, start, text, offset - start);
    relative = tuicon_utf8_previous_grapheme(text, copied, copied);
    return start + relative;
}

static bool tuicon_editor_replace_selection_or_insert(TuiconEditor *editor,
                                                       const uint8_t *data, size_t length) {
    size_t start, end, remove_length = 0U;
    if (tuicon_editor_has_selection(editor)) {
        tuicon_editor_selection_range(editor, &start, &end);
        remove_length = end - start;
    } else {
        start = editor->cursor;
        if (!editor->insert_mode && editor->cursor < editor->document.length) {
            end = editor->kind == TUICON_EDITOR_TEXT ?
                  tuicon_editor_next_grapheme(editor, editor->cursor) : editor->cursor + 1U;
            remove_length = end - editor->cursor;
        }
    }
    if (!tuicon_document_replace(&editor->document, start, remove_length, data, length)) return false;
    editor->cursor = start + length; editor->anchor = editor->cursor;
    editor->selection_active = false;
    tuicon_editor_document_changed(editor);
    return true;
}

bool tuicon_editor_insert(TuiconEditor *editor, const uint8_t *data, size_t length) {
    if (editor == NULL || (data == NULL && length != 0U)) return false;
    if (editor->kind == TUICON_EDITOR_TEXT && !tuicon_utf8_validate(data, length)) {
        tuicon_editor_set_status(editor, "Paste rejected: text is not valid UTF-8.");
        return false;
    }
    if (!tuicon_editor_replace_selection_or_insert(editor, data, length)) {
        tuicon_editor_set_status(editor, "Document limit or memory allocation prevented insertion.");
        return false;
    }
    return true;
}

static size_t tuicon_editor_utf8_expected(uint8_t byte) {
    if (byte <= 0x7fU) return 1U;
    if (byte >= 0xc2U && byte <= 0xdfU) return 2U;
    if (byte >= 0xe0U && byte <= 0xefU) return 3U;
    if (byte >= 0xf0U && byte <= 0xf4U) return 4U;
    return 0U;
}

bool tuicon_editor_input_byte(TuiconEditor *editor, uint8_t byte) {
    if (editor == NULL) return false;
    if (editor->kind == TUICON_EDITOR_HEX) return tuicon_editor_hex_input(editor, byte);
    if (editor->pending_utf8_length == 0U) {
        editor->pending_utf8_expected = tuicon_editor_utf8_expected(byte);
        if (editor->pending_utf8_expected == 0U) {
            tuicon_editor_set_status(editor, "Invalid UTF-8 input byte ignored."); return false;
        }
    } else if ((byte & 0xc0U) != 0x80U) {
        editor->pending_utf8_length = 0U; editor->pending_utf8_expected = 0U;
        tuicon_editor_set_status(editor, "Incomplete UTF-8 input ignored."); return false;
    }
    editor->pending_utf8[editor->pending_utf8_length++] = byte;
    if (editor->pending_utf8_length < editor->pending_utf8_expected) return true;
    if (!tuicon_utf8_validate(editor->pending_utf8, editor->pending_utf8_length)) {
        editor->pending_utf8_length = 0U; editor->pending_utf8_expected = 0U;
        tuicon_editor_set_status(editor, "Invalid UTF-8 input ignored."); return false;
    }
    {
        bool result = tuicon_editor_insert(editor, editor->pending_utf8, editor->pending_utf8_length);
        editor->pending_utf8_length = 0U; editor->pending_utf8_expected = 0U;
        return result;
    }
}

static size_t tuicon_editor_current_line(const TuiconEditor *editor) {
    size_t line = 0U;
    tuicon_document_offset_position(&editor->document, editor->cursor, &line, NULL);
    return line;
}

size_t tuicon_editor_line_visual_column(const TuiconEditor *editor, size_t line, size_t offset) {
    size_t position = tuicon_document_line_start(&editor->document, line), column = 0U;
    uint8_t buffer[TUICON_EDITOR_GRAPHEME_CAPACITY], byte;
    while (position < offset && position < editor->document.length) {
        size_t take, next, copied;
        if (!tuicon_document_byte_at(&editor->document, position, &byte) ||
            byte == (uint8_t)'\r' || byte == (uint8_t)'\n') break;
        if (byte == (uint8_t)'\t') {
            column += editor->tab_width - column % editor->tab_width; position++; continue;
        }
        take = editor->document.length - position;
        if (take > sizeof(buffer)) take = sizeof(buffer);
        copied = tuicon_document_copy(&editor->document, position, buffer, take);
        next = tuicon_utf8_next_grapheme(buffer, copied, 0U);
        if (next == 0U || position + next > offset) break;
        column += (size_t)tuicon_utf8_grapheme_width(buffer, next); position += next;
    }
    return column;
}

size_t tuicon_editor_offset_for_column(const TuiconEditor *editor, size_t line, size_t wanted) {
    size_t position = tuicon_document_line_start(&editor->document, line);
    size_t end = tuicon_document_line_end(&editor->document, line), column = 0U;
    uint8_t buffer[TUICON_EDITOR_GRAPHEME_CAPACITY], byte;
    while (position < end) {
        size_t width, next, copied, take;
        if (!tuicon_document_byte_at(&editor->document, position, &byte)) break;
        if (byte == (uint8_t)'\t') {
            width = editor->tab_width - column % editor->tab_width; next = 1U;
        } else {
            take = end - position; if (take > sizeof(buffer)) take = sizeof(buffer);
            copied = tuicon_document_copy(&editor->document, position, buffer, take);
            next = tuicon_utf8_next_grapheme(buffer, copied, 0U);
            if (next == 0U) next = 1U;
            width = (size_t)tuicon_utf8_grapheme_width(buffer, next);
        }
        if (column + width > wanted) break;
        column += width; position += next;
    }
    return position;
}

static void tuicon_editor_detect_eol(const TuiconEditor *editor, uint8_t output[2], size_t *length) {
    size_t offset;
    uint8_t byte, next;
    for (offset = 0U; offset < editor->document.length; offset++) {
        if (!tuicon_document_byte_at(&editor->document, offset, &byte)) break;
        if (byte == (uint8_t)'\r') {
            if (offset + 1U < editor->document.length &&
                tuicon_document_byte_at(&editor->document, offset + 1U, &next) &&
                next == (uint8_t)'\n') {
                output[0] = '\r'; output[1] = '\n'; *length = 2U; return;
            }
            output[0] = '\r'; *length = 1U; return;
        }
        if (byte == (uint8_t)'\n') { output[0] = '\n'; *length = 1U; return; }
    }
    output[0] = '\n'; *length = 1U;
}

bool tuicon_editor_newline(TuiconEditor *editor) {
    uint8_t insertion[4098], byte;
    size_t eol_length, indentation = 0U, line, start, position, used;
    bool extra = false;
    if (editor == NULL || editor->kind != TUICON_EDITOR_TEXT) return false;
    tuicon_editor_detect_eol(editor, insertion, &eol_length);
    used = eol_length;
    if (editor->auto_indent) {
        line = tuicon_editor_current_line(editor);
        start = tuicon_document_line_start(&editor->document, line);
        position = start;
        while (position < editor->cursor && indentation < sizeof(insertion) - used - editor->tab_width) {
            if (!tuicon_document_byte_at(&editor->document, position, &byte) ||
                (byte != (uint8_t)' ' && byte != (uint8_t)'\t')) break;
            insertion[used + indentation++] = byte; position++;
        }
        position = editor->cursor;
        while (position > start) {
            if (!tuicon_document_byte_at(&editor->document, --position, &byte)) break;
            if (byte == (uint8_t)' ' || byte == (uint8_t)'\t') continue;
            extra = byte == (uint8_t)'{' || byte == (uint8_t)':';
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
    return tuicon_editor_insert(editor, insertion, used + indentation);
}

bool tuicon_editor_backspace(TuiconEditor *editor) {
    size_t previous;
    if (editor == NULL) return false;
    if (tuicon_editor_has_selection(editor)) return tuicon_editor_delete_selection(editor);
    if (editor->cursor == 0U) return true;
    previous = editor->kind == TUICON_EDITOR_TEXT ?
               tuicon_editor_previous_grapheme(editor, editor->cursor) : editor->cursor - 1U;
    if (!tuicon_document_delete(&editor->document, previous, editor->cursor - previous)) return false;
    editor->cursor = previous; editor->anchor = previous; editor->hex_high_nibble = true;
    tuicon_editor_document_changed(editor);
    return true;
}

bool tuicon_editor_delete_forward(TuiconEditor *editor) {
    size_t next;
    if (editor == NULL) return false;
    if (tuicon_editor_has_selection(editor)) return tuicon_editor_delete_selection(editor);
    if (editor->cursor >= editor->document.length) return true;
    next = editor->kind == TUICON_EDITOR_TEXT ?
           tuicon_editor_next_grapheme(editor, editor->cursor) : editor->cursor + 1U;
    if (!tuicon_document_delete(&editor->document, editor->cursor,
                                next - editor->cursor)) return false;
    tuicon_editor_document_changed(editor);
    return true;
}

static bool tuicon_editor_indent_selection(TuiconEditor *editor, bool reverse) {
    uint8_t *input = NULL, *output = NULL;
    size_t low, high, start_line, end_line, region_start, region_end;
    size_t input_length, output_capacity, input_offset = 0U, output_length = 0U;
    size_t line_count, count;
    tuicon_editor_selection_range(editor, &low, &high);
    tuicon_document_offset_position(&editor->document, low, &start_line, NULL);
    tuicon_document_offset_position(&editor->document, high, &end_line, NULL);
    if (end_line > start_line &&
        high == tuicon_document_line_start(&editor->document, end_line)) end_line--;
    region_start = tuicon_document_line_start(&editor->document, start_line);
    region_end = end_line + 1U < tuicon_document_line_count(&editor->document) ?
                 tuicon_document_line_start(&editor->document, end_line + 1U) :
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
         tuicon_document_copy(&editor->document, region_start, input,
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
    if (!tuicon_document_replace(&editor->document, region_start, input_length,
                                 output, output_length)) {
        free(input); free(output); return false;
    }
    editor->anchor = region_start;
    editor->cursor = region_start + output_length;
    editor->selection_active = output_length > 0U;
    tuicon_editor_document_changed(editor);
    free(input); free(output);
    return true;
}

bool tuicon_editor_tab(TuiconEditor *editor, bool reverse) {
    uint8_t spaces[32];
    size_t line, column, count;
    if (editor == NULL || editor->kind != TUICON_EDITOR_TEXT) return false;
    if (tuicon_editor_has_selection(editor)) {
        return tuicon_editor_indent_selection(editor, reverse);
    }
    if (reverse) {
        size_t start;
        line = tuicon_editor_current_line(editor);
        start = tuicon_document_line_start(&editor->document, line);
        count = 0U;
        while (count < editor->tab_width && start + count < editor->document.length) {
            uint8_t byte;
            if (!tuicon_document_byte_at(&editor->document, start + count, &byte) ||
                byte != (uint8_t)' ') break;
            count++;
        }
        if (count == 0U) return true;
        if (!tuicon_document_delete(&editor->document, start, count)) return false;
        if (editor->cursor >= start + count) editor->cursor -= count;
        else if (editor->cursor > start) editor->cursor = start;
        editor->anchor = editor->cursor; editor->selection_active = false;
        tuicon_editor_document_changed(editor);
        return true;
    }
    if (editor->tab_width > sizeof(spaces)) return false;
    line = tuicon_editor_current_line(editor);
    column = tuicon_editor_line_visual_column(editor, line, editor->cursor);
    count = editor->tab_width - column % editor->tab_width;
    memset(spaces, ' ', count);
    return tuicon_editor_insert(editor, spaces, count);
}

static bool tuicon_editor_codepoint_at(const TuiconEditor *editor, size_t offset,
                                       uint32_t *value, size_t *next_offset) {
    uint8_t data[4];
    size_t available = editor->document.length - offset, copied;
    TuiconUtf8Codepoint codepoint;
    if (offset >= editor->document.length) return false;
    if (available > sizeof(data)) available = sizeof(data);
    copied = tuicon_document_copy(&editor->document, offset, data, available);
    codepoint = tuicon_utf8_decode(data, copied);
    if (!codepoint.valid) return false;
    if (value != NULL) *value = codepoint.value;
    if (next_offset != NULL) *next_offset = offset + codepoint.length;
    return true;
}

static size_t tuicon_editor_word_left(const TuiconEditor *editor, size_t offset) {
    size_t position = offset, previous;
    uint32_t value;
    while (position > 0U) {
        previous = tuicon_editor_previous_grapheme(editor, position);
        if (!tuicon_editor_codepoint_at(editor, previous, &value, NULL) ||
            tuicon_unicode_is_word(value)) break;
        position = previous;
    }
    while (position > 0U) {
        previous = tuicon_editor_previous_grapheme(editor, position);
        if (!tuicon_editor_codepoint_at(editor, previous, &value, NULL) ||
            !tuicon_unicode_is_word(value)) break;
        position = previous;
    }
    return position;
}

static size_t tuicon_editor_word_right(const TuiconEditor *editor, size_t offset) {
    size_t position = offset, next;
    uint32_t value;
    while (position < editor->document.length) {
        if (!tuicon_editor_codepoint_at(editor, position, &value, &next) ||
            !tuicon_unicode_is_word(value)) break;
        position = next;
    }
    while (position < editor->document.length) {
        if (!tuicon_editor_codepoint_at(editor, position, &value, &next) ||
            tuicon_unicode_is_word(value)) break;
        position = next;
    }
    return position;
}

static bool tuicon_editor_fold_reserve(TuiconEditor *editor, size_t capacity) {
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

static bool tuicon_editor_fold_byte_at(const TuiconEditor *editor, size_t offset,
                                       uint8_t *byte) {
    return editor != NULL && byte != NULL && offset < editor->document.length &&
           tuicon_document_byte_at(&editor->document, offset, byte);
}

bool tuicon_editor_fold_range(const TuiconEditor *editor, size_t line,
                              size_t *end_line) {
    bool in_single = false, in_double = false, line_comment = false;
    bool block_comment = false, escaped = false, found_open = false;
    size_t position, line_start, line_end, depth = 0U;
    uint8_t byte, next;
    if (end_line != NULL) *end_line = line;
    if (editor == NULL || editor->kind != TUICON_EDITOR_TEXT ||
        line >= tuicon_document_line_count(&editor->document)) return false;
    line_start = tuicon_document_line_start(&editor->document, line);
    line_end = tuicon_document_line_end(&editor->document, line);
    for (position = line_start; position < editor->document.length; position++) {
        if (!tuicon_editor_fold_byte_at(editor, position, &byte)) return false;
        if (line_comment) {
            if (byte == (uint8_t)'\n' || byte == (uint8_t)'\r') line_comment = false;
            continue;
        }
        if (block_comment) {
            if (byte == (uint8_t)'*' &&
                tuicon_editor_fold_byte_at(editor, position + 1U, &next) &&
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
            tuicon_editor_fold_byte_at(editor, position + 1U, &next)) {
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
                tuicon_document_offset_position(&editor->document, position,
                                                &closing_line, NULL);
                if (closing_line <= line) return false;
                if (end_line != NULL) *end_line = closing_line;
                return true;
            }
        }
    }
    return false;
}

bool tuicon_editor_line_is_folded(const TuiconEditor *editor, size_t line) {
    size_t index;
    if (editor == NULL || !editor->folding_enabled) return false;
    for (index = 0U; index < editor->folded_line_count; index++) {
        if (editor->folded_lines[index] == line) return true;
    }
    return false;
}

bool tuicon_editor_line_is_hidden(const TuiconEditor *editor, size_t line) {
    size_t index;
    if (editor == NULL || !editor->folding_enabled) return false;
    for (index = 0U; index < editor->folded_line_count; index++) {
        size_t end_line;
        if (tuicon_editor_fold_range(editor, editor->folded_lines[index],
                                     &end_line) &&
            line > editor->folded_lines[index] && line <= end_line) {
            return true;
        }
    }
    return false;
}

size_t tuicon_editor_next_visible_line(const TuiconEditor *editor, size_t line) {
    size_t line_count;
    if (editor == NULL) return 0U;
    line_count = tuicon_document_line_count(&editor->document);
    if (line_count == 0U || line >= line_count - 1U) return line_count > 0U ? line_count - 1U : 0U;
    do {
        line++;
    } while (line + 1U < line_count && tuicon_editor_line_is_hidden(editor, line));
    return tuicon_editor_line_is_hidden(editor, line) ? line_count - 1U : line;
}

size_t tuicon_editor_previous_visible_line(const TuiconEditor *editor,
                                           size_t line) {
    size_t index;
    if (editor == NULL || line == 0U) return 0U;
    line--;
    for (index = 0U; index < editor->folded_line_count; index++) {
        size_t end_line;
        if (tuicon_editor_fold_range(editor, editor->folded_lines[index],
                                     &end_line) &&
            line > editor->folded_lines[index] && line <= end_line) {
            return editor->folded_lines[index];
        }
    }
    return line;
}

void tuicon_editor_clear_folds(TuiconEditor *editor) {
    if (editor != NULL) editor->folded_line_count = 0U;
}

bool tuicon_editor_toggle_fold(TuiconEditor *editor, size_t line) {
    size_t index, end_line;
    if (editor == NULL || !editor->folding_enabled ||
        !tuicon_editor_fold_range(editor, line, &end_line)) return false;
    for (index = 0U; index < editor->folded_line_count; index++) {
        if (editor->folded_lines[index] == line) {
            memmove(editor->folded_lines + index, editor->folded_lines + index + 1U,
                    (editor->folded_line_count - index - 1U) *
                    sizeof(*editor->folded_lines));
            editor->folded_line_count--;
            tuicon_editor_set_status(editor, "Fold expanded.");
            return true;
        }
    }
    if (!tuicon_editor_fold_reserve(editor, editor->folded_line_count + 1U)) {
        tuicon_editor_set_status(editor, "Cannot store fold state.");
        return false;
    }
    editor->folded_lines[editor->folded_line_count++] = line;
    (void)end_line;
    tuicon_editor_set_status(editor, "Fold collapsed.");
    return true;
}

static size_t tuicon_editor_move_visible_line(const TuiconEditor *editor,
                                              size_t line, size_t count,
                                              bool backwards) {
    while (count > 0U) {
        size_t next = backwards ?
                      tuicon_editor_previous_visible_line(editor, line) :
                      tuicon_editor_next_visible_line(editor, line);
        if (next == line) break;
        line = next;
        count--;
    }
    return line;
}

void tuicon_editor_move(TuiconEditor *editor, TuiconEditorMove movement, bool extend_selection) {
    size_t target = editor != NULL ? editor->cursor : 0U, line, lines, column;
    bool vertical;
    if (editor == NULL) return;
    vertical = movement == TUICON_EDITOR_MOVE_UP ||
               movement == TUICON_EDITOR_MOVE_DOWN ||
               movement == TUICON_EDITOR_MOVE_PAGE_UP ||
               movement == TUICON_EDITOR_MOVE_PAGE_DOWN;
    if (extend_selection && !editor->selection_active) {
        editor->anchor = editor->cursor; editor->selection_active = true;
    }
    switch (movement) {
    case TUICON_EDITOR_MOVE_LEFT:
        target = editor->kind == TUICON_EDITOR_TEXT ?
                 tuicon_editor_previous_grapheme(editor, editor->cursor) :
                 (editor->cursor > 0U ? editor->cursor - 1U : 0U);
        break;
    case TUICON_EDITOR_MOVE_RIGHT:
        target = editor->kind == TUICON_EDITOR_TEXT ?
                 tuicon_editor_next_grapheme(editor, editor->cursor) :
                 (editor->cursor < editor->document.length ? editor->cursor + 1U : editor->document.length);
        break;
    case TUICON_EDITOR_MOVE_WORD_LEFT: target = tuicon_editor_word_left(editor, editor->cursor); break;
    case TUICON_EDITOR_MOVE_WORD_RIGHT: target = tuicon_editor_word_right(editor, editor->cursor); break;
    case TUICON_EDITOR_MOVE_HOME:
        line = tuicon_editor_current_line(editor); target = tuicon_document_line_start(&editor->document, line); break;
    case TUICON_EDITOR_MOVE_END:
        line = tuicon_editor_current_line(editor); target = tuicon_document_line_end(&editor->document, line); break;
    case TUICON_EDITOR_MOVE_DOCUMENT_HOME: target = 0U; break;
    case TUICON_EDITOR_MOVE_DOCUMENT_END: target = editor->document.length; break;
    case TUICON_EDITOR_MOVE_UP:
    case TUICON_EDITOR_MOVE_DOWN:
    case TUICON_EDITOR_MOVE_PAGE_UP:
    case TUICON_EDITOR_MOVE_PAGE_DOWN:
        if (editor->kind == TUICON_EDITOR_HEX) {
            size_t row = editor->cursor / 16U;
            size_t maximum = editor->document.length / 16U;
            size_t available;
            lines = movement == TUICON_EDITOR_MOVE_PAGE_UP ||
                    movement == TUICON_EDITOR_MOVE_PAGE_DOWN ?
                    (editor->page_rows > 0U ? editor->page_rows : 1U) : 1U;
            if (editor->preferred_column == SIZE_MAX) {
                editor->preferred_column = editor->cursor % 16U;
            }
            column = editor->preferred_column;
            if (movement == TUICON_EDITOR_MOVE_UP ||
                movement == TUICON_EDITOR_MOVE_PAGE_UP) {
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
        line = tuicon_editor_current_line(editor);
        lines = movement == TUICON_EDITOR_MOVE_PAGE_UP || movement == TUICON_EDITOR_MOVE_PAGE_DOWN ?
                (editor->page_rows > 0U ? editor->page_rows : 1U) : 1U;
        if (editor->preferred_column == SIZE_MAX) {
            editor->preferred_column =
                tuicon_editor_line_visual_column(editor, line,
                                                 editor->cursor);
        }
        column = editor->preferred_column;
        line = tuicon_editor_move_visible_line(
            editor, line, lines,
            movement == TUICON_EDITOR_MOVE_UP ||
            movement == TUICON_EDITOR_MOVE_PAGE_UP);
        target = tuicon_editor_offset_for_column(editor, line, column);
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

bool tuicon_editor_undo(TuiconEditor *editor) {
    if (editor == NULL || !tuicon_document_undo(&editor->document)) return false;
    if (editor->cursor > editor->document.length) editor->cursor = editor->document.length;
    tuicon_editor_document_changed(editor);
    tuicon_editor_clear_selection(editor); tuicon_editor_set_status(editor, "Undo.");
    return true;
}

bool tuicon_editor_redo(TuiconEditor *editor) {
    if (editor == NULL || !tuicon_document_redo(&editor->document)) return false;
    if (editor->cursor > editor->document.length) editor->cursor = editor->document.length;
    tuicon_editor_document_changed(editor);
    tuicon_editor_clear_selection(editor); tuicon_editor_set_status(editor, "Redo.");
    return true;
}

static uint8_t tuicon_editor_fold_ascii(uint8_t byte) {
    return byte >= (uint8_t)'A' && byte <= (uint8_t)'Z' ? (uint8_t)(byte + ('a' - 'A')) : byte;
}

static bool tuicon_editor_match_at(const TuiconEditor *editor, size_t offset) {
    size_t index, end;
    if (editor->search_length == 0U || offset > editor->document.length ||
        editor->search_length > editor->document.length - offset) return false;
    end = offset + editor->search_length;
    if (editor->kind == TUICON_EDITOR_TEXT) {
        if (offset > 0U) {
            size_t previous =
                tuicon_editor_previous_grapheme(editor, offset);
            if (tuicon_editor_next_grapheme(editor, previous) != offset) {
                return false;
            }
        }
        if (end < editor->document.length) {
            size_t previous =
                tuicon_editor_previous_grapheme(editor, end);
            if (tuicon_editor_next_grapheme(editor, previous) != end) {
                return false;
            }
        }
    }
    for (index = 0U; index < editor->search_length; index++) {
        uint8_t byte;
        uint8_t wanted = (uint8_t)editor->search[index];
        if (!tuicon_document_byte_at(&editor->document, offset + index, &byte)) return false;
        if (!editor->search_case_sensitive) {
            byte = tuicon_editor_fold_ascii(byte); wanted = tuicon_editor_fold_ascii(wanted);
        }
        if (byte != wanted) return false;
    }
    if (editor->search_whole_word) {
        uint32_t value;
        if (offset > 0U) {
            size_t previous = tuicon_editor_previous_grapheme(editor, offset);
            if (tuicon_editor_codepoint_at(editor, previous, &value, NULL) &&
                tuicon_unicode_is_word(value)) return false;
        }
        if (offset + editor->search_length < editor->document.length &&
            tuicon_editor_codepoint_at(editor, offset + editor->search_length, &value, NULL) &&
            tuicon_unicode_is_word(value)) return false;
    }
    return true;
}

bool tuicon_editor_find_next(TuiconEditor *editor, bool backwards) {
    size_t position, start;
    if (editor == NULL || editor->search_length == 0U) return false;
    start = backwards ?
                       (editor->cursor > 0U ?
                        (editor->kind == TUICON_EDITOR_TEXT ?
                         tuicon_editor_previous_grapheme(editor,
                                                        editor->cursor) :
                         editor->cursor - 1U) :
                        editor->document.length) :
                       (tuicon_editor_has_selection(editor) ?
                        (editor->cursor > editor->anchor ? editor->cursor : editor->anchor) : editor->cursor);
    position = start;
    for (;;) {
        if (tuicon_editor_match_at(editor, position)) {
            editor->anchor = position; editor->cursor = position + editor->search_length;
            editor->selection_active = true;
            editor->preferred_column = SIZE_MAX;
            tuicon_editor_set_status(editor, "Match found."); return true;
        }
        if (backwards) {
            if (position == 0U) position = editor->document.length;
            else {
                position = editor->kind == TUICON_EDITOR_TEXT ?
                           tuicon_editor_previous_grapheme(editor, position) :
                           position - 1U;
            }
        } else {
            if (position >= editor->document.length) {
                position = 0U;
            } else {
                position = editor->kind == TUICON_EDITOR_TEXT ?
                           tuicon_editor_next_grapheme(editor, position) :
                           position + 1U;
                if (position > editor->document.length) position = 0U;
            }
        }
        if (position == start) break;
    }
    tuicon_editor_set_status(editor, "No match found."); return false;
}

bool tuicon_editor_replace_current(TuiconEditor *editor) {
    size_t start, end;
    if (editor == NULL || !tuicon_editor_has_selection(editor)) return false;
    tuicon_editor_selection_range(editor, &start, &end);
    if (end - start != editor->search_length || !tuicon_editor_match_at(editor, start)) return false;
    if (!tuicon_document_replace(&editor->document, start, end - start,
                                 (const uint8_t *)editor->replacement,
                                 editor->replacement_length)) return false;
    editor->cursor = start + editor->replacement_length; editor->anchor = editor->cursor;
    editor->selection_active = false;
    tuicon_editor_document_changed(editor);
    return true;
}

size_t tuicon_editor_replace_all(TuiconEditor *editor) {
    uint8_t *output;
    size_t position = 0U, count = 0U, output_length = 0U;
    size_t capacity;
    if (editor == NULL || editor->search_length == 0U) return 0U;
    capacity = editor->document.length > 0U ? editor->document.length : 1U;
    output = malloc(capacity);
    if (output == NULL) {
        tuicon_editor_set_status(editor, "Cannot allocate Replace All output.");
        return 0U;
    }
    while (position < editor->document.length) {
        if (tuicon_editor_match_at(editor, position)) {
            size_t wanted;
            if (editor->replacement_length > editor->document.max_bytes ||
                output_length > editor->document.max_bytes -
                                editor->replacement_length) {
                free(output);
                tuicon_editor_set_status(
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
                    tuicon_editor_set_status(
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
                    tuicon_editor_set_status(
                        editor, "Replace All would exceed the document limit.");
                    return 0U;
                }
                grown = realloc(output, next);
                if (grown == NULL) {
                    free(output);
                    tuicon_editor_set_status(
                        editor, "Cannot allocate Replace All output.");
                    return 0U;
                }
                output = grown; capacity = next;
            }
            if (!tuicon_document_byte_at(&editor->document, position, &byte)) {
                free(output);
                tuicon_editor_set_status(editor, "Cannot read Replace All input.");
                return 0U;
            }
            output[output_length++] = byte;
            position++;
        }
    }
    if (count == 0U) {
        free(output); return 0U;
    }
    if (!tuicon_document_replace(&editor->document, 0U,
                                 editor->document.length,
                                 output, output_length)) {
        free(output);
        tuicon_editor_set_status(
            editor, "Cannot apply Replace All within document limits.");
        return 0U;
    }
    free(output);
    editor->cursor = output_length;
    tuicon_editor_clear_selection(editor);
    tuicon_editor_document_changed(editor);
    return count;
}

bool tuicon_editor_goto_line(TuiconEditor *editor, size_t one_based_line) {
    size_t count;
    if (editor == NULL || one_based_line == 0U) return false;
    count = tuicon_document_line_count(&editor->document);
    if (one_based_line > count) return false;
    editor->cursor = tuicon_document_line_start(&editor->document, one_based_line - 1U);
    editor->preferred_column = SIZE_MAX;
    tuicon_editor_clear_selection(editor); return true;
}

void tuicon_editor_select_word_at(TuiconEditor *editor, size_t offset) {
    size_t start, end, next;
    uint32_t value;
    bool word;
    if (editor == NULL || editor->kind != TUICON_EDITOR_TEXT ||
        offset >= editor->document.length) return;
    if (!tuicon_editor_codepoint_at(editor, offset, &value, &next)) return;
    word = tuicon_unicode_is_word(value);
    start = offset;
    while (start > 0U) {
        size_t previous = tuicon_editor_previous_grapheme(editor, start);
        if (!tuicon_editor_codepoint_at(editor, previous, &value, NULL)) break;
        if (tuicon_unicode_is_word(value) != word) break;
        start = previous;
    }
    end = next;
    while (end < editor->document.length &&
           tuicon_editor_codepoint_at(editor, end, &value, &next) &&
           tuicon_unicode_is_word(value) == word) end = next;
    editor->anchor = start; editor->cursor = end; editor->selection_active = end > start;
    editor->preferred_column = SIZE_MAX;
}

void tuicon_editor_select_line_at(TuiconEditor *editor, size_t line) {
    size_t start, end, next;
    if (editor == NULL || line >= tuicon_document_line_count(&editor->document)) return;
    start = tuicon_document_line_start(&editor->document, line);
    end = tuicon_document_line_end(&editor->document, line);
    next = line + 1U < tuicon_document_line_count(&editor->document) ?
           tuicon_document_line_start(&editor->document, line + 1U) : end;
    editor->anchor = start; editor->cursor = next; editor->selection_active = next > start;
    editor->preferred_column = SIZE_MAX;
}

static bool tuicon_editor_bracket_pair(uint8_t byte, uint8_t *open,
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

static bool tuicon_editor_scan_bracket(TuiconEditor *editor, size_t at,
                                       uint8_t open, uint8_t close,
                                       bool forward, size_t *match) {
    uint8_t buffer[4096];
    size_t depth = 0U;
    if (forward) {
        size_t position = at;
        while (position < editor->document.length) {
            size_t length = editor->document.length - position, index;
            if (length > sizeof(buffer)) length = sizeof(buffer);
            if (tuicon_document_copy(&editor->document, position, buffer,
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
            if (tuicon_document_copy(&editor->document, start, buffer,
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

bool tuicon_editor_matching_bracket(TuiconEditor *editor, size_t *at,
                                    size_t *match) {
    uint8_t byte = 0U, open = 0U, close = 0U;
    bool forward = true;
    size_t bracket_at = editor != NULL ? editor->cursor : 0U;
    if (editor == NULL || editor->kind != TUICON_EDITOR_TEXT) return false;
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
        !tuicon_document_byte_at(&editor->document, bracket_at, &byte) ||
        !tuicon_editor_bracket_pair(byte, &open, &close, &forward)) {
        if (editor->cursor == 0U) return false;
        bracket_at = editor->cursor - 1U;
        if (!tuicon_document_byte_at(&editor->document, bracket_at, &byte) ||
            !tuicon_editor_bracket_pair(byte, &open, &close, &forward)) return false;
    }
    editor->bracket_at = bracket_at;
    editor->bracket_found = tuicon_editor_scan_bracket(
        editor, bracket_at, open, close, forward, &editor->bracket_match);
    if (at != NULL) *at = editor->bracket_at;
    if (match != NULL) *match = editor->bracket_match;
    return editor->bracket_found;
}

static int tuicon_editor_hex_value(uint8_t character) {
    if (character >= (uint8_t)'0' && character <= (uint8_t)'9') return (int)(character - (uint8_t)'0');
    if (character >= (uint8_t)'a' && character <= (uint8_t)'f') return (int)(character - (uint8_t)'a') + 10;
    if (character >= (uint8_t)'A' && character <= (uint8_t)'F') return (int)(character - (uint8_t)'A') + 10;
    return -1;
}

bool tuicon_editor_hex_input(TuiconEditor *editor, uint8_t character) {
    uint8_t value;
    int nibble;
    if (editor == NULL || editor->kind != TUICON_EDITOR_HEX) return false;
    if (editor->hex_ascii_focus) return tuicon_editor_insert(editor, &character, 1U);
    nibble = tuicon_editor_hex_value(character);
    if (nibble < 0) return false;
    if (tuicon_editor_has_selection(editor) && !tuicon_editor_delete_selection(editor)) return false;
    if (editor->hex_high_nibble &&
        (editor->cursor >= editor->document.length || editor->insert_mode)) {
        value = (uint8_t)((unsigned)nibble << 4U);
        if (!tuicon_document_insert(&editor->document, editor->cursor,
                                    &value, 1U)) return false;
    } else if (!tuicon_document_byte_at(&editor->document, editor->cursor, &value)) {
        return false;
    } else {
        if (editor->hex_high_nibble) {
            value = (uint8_t)(((unsigned)nibble << 4U) | (value & 0x0fU));
        } else {
            value = (uint8_t)((value & 0xf0U) | (unsigned)nibble);
        }
        if (!tuicon_document_replace(&editor->document, editor->cursor, 1U,
                                     &value, 1U)) return false;
    }
    tuicon_editor_document_changed(editor);
    if (editor->hex_high_nibble) editor->hex_high_nibble = false;
    else {
        editor->hex_high_nibble = true;
        if (editor->cursor < editor->document.length) editor->cursor++;
        editor->anchor = editor->cursor;
    }
    return true;
}

bool tuicon_editor_hex_toggle_column(TuiconEditor *editor) {
    if (editor == NULL || editor->kind != TUICON_EDITOR_HEX) return false;
    editor->hex_ascii_focus = !editor->hex_ascii_focus; editor->hex_high_nibble = true;
    return true;
}
