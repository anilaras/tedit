#include "tedit/document.h"
#include "tedit/util.h"

#include <stdlib.h>
#include <string.h>

static const uint8_t *tedit_document_piece_data(const TeditDocument *document,
                                                  const TeditDocumentPiece *piece);

static size_t tedit_document_count_newlines(const uint8_t *data, size_t length) {
    size_t count = 0U, index;
    for (index = 0U; index < length; index++) {
        if (data[index] == (uint8_t)'\r') {
            count++;
            if (index + 1U < length && data[index + 1U] == (uint8_t)'\n') index++;
        } else if (data[index] == (uint8_t)'\n') {
            count++;
        }
    }
    return count;
}

static size_t tedit_document_recount_newlines(const TeditDocument *document) {
    size_t count = 0U, index;
    bool previous_cr = false;
    for (index = 0U; index < document->piece_count; index++) {
        const TeditDocumentPiece *piece = &document->pieces[index];
        const uint8_t *data = tedit_document_piece_data(document, piece);
        if (piece->length == 0U) continue;
        count += piece->newline_count;
        if (previous_cr && data[0] == (uint8_t)'\n') count--;
        previous_cr = data[piece->length - 1U] == (uint8_t)'\r';
    }
    return count;
}

static void tedit_document_edit_destroy(TeditDocumentEdit *edit) {
    if (edit == NULL) return;
    free(edit->before); free(edit->after); memset(edit, 0, sizeof(*edit));
}

static void tedit_document_clear_history(TeditDocument *document) {
    size_t index;
    for (index = 0U; index < document->history_count; index++) {
        tedit_document_edit_destroy(&document->history[index]);
    }
    free(document->history);
    document->history = NULL;
    document->history_count = 0U;
    document->history_index = 0U;
    document->history_capacity = 0U;
    document->history_bytes = 0U;
}

void tedit_document_init(TeditDocument *document, size_t max_bytes, size_t undo_limit) {
    if (document == NULL) return;
    memset(document, 0, sizeof(*document));
    document->max_bytes = max_bytes > 0U ? max_bytes : (size_t)TEDIT_DOCUMENT_DEFAULT_MAX_BYTES;
    document->undo_limit = undo_limit > 0U ? undo_limit : (size_t)TEDIT_DOCUMENT_DEFAULT_UNDO_BYTES;
    document->next_state = 1U;
}

void tedit_document_destroy(TeditDocument *document) {
    if (document == NULL) return;
    free(document->original); free(document->added); free(document->pieces);
    tedit_document_clear_history(document);
    memset(document, 0, sizeof(*document));
}

static bool tedit_document_reserve_pieces(TeditDocument *document, size_t capacity) {
    TeditDocumentPiece *pieces;
    size_t bytes, next;
    if (capacity <= document->piece_capacity) return true;
    next = document->piece_capacity > 0U ? document->piece_capacity : 8U;
    while (next < capacity) {
        if (next > SIZE_MAX / 2U) { next = capacity; break; }
        next *= 2U;
    }
    if (!tedit_size_multiply(next, sizeof(*pieces), &bytes)) return false;
    pieces = realloc(document->pieces, bytes);
    if (pieces == NULL) return false;
    document->pieces = pieces; document->piece_capacity = next;
    return true;
}

static bool tedit_document_reserve_added(TeditDocument *document, size_t capacity) {
    uint8_t *added;
    size_t next;
    if (capacity <= document->added_capacity) return true;
    next = document->added_capacity > 0U ? document->added_capacity : 256U;
    while (next < capacity) {
        if (next > SIZE_MAX / 2U) { next = capacity; break; }
        next *= 2U;
    }
    added = realloc(document->added, next);
    if (added == NULL) return false;
    document->added = added; document->added_capacity = next;
    return true;
}

bool tedit_document_set(TeditDocument *document, const uint8_t *data, size_t length) {
    uint8_t *original = NULL;
    if (document == NULL || (data == NULL && length != 0U) || length > document->max_bytes) return false;
    if (length > 0U) {
        original = malloc(length);
        if (original == NULL) return false;
        memcpy(original, data, length);
    }
    free(document->original); free(document->added); free(document->pieces);
    tedit_document_clear_history(document);
    document->original = original; document->original_length = length;
    document->added = NULL; document->added_length = 0U; document->added_capacity = 0U;
    document->pieces = NULL; document->piece_count = 0U; document->piece_capacity = 0U;
    document->length = length; document->newline_count = tedit_document_count_newlines(data, length);
    document->current_state = 0U; document->clean_state = 0U; document->next_state = 1U;
    document->undo_truncated = false;
    if (length > 0U) {
        if (!tedit_document_reserve_pieces(document, 1U)) {
            free(document->original); document->original = NULL; document->original_length = 0U;
            document->length = 0U; document->newline_count = 0U; return false;
        }
        document->pieces[0] = (TeditDocumentPiece){
            .source = TEDIT_DOCUMENT_ORIGINAL, .offset = 0U, .length = length,
            .newline_count = document->newline_count
        };
        document->piece_count = 1U;
    }
    return true;
}

static const uint8_t *tedit_document_piece_data(const TeditDocument *document,
                                                  const TeditDocumentPiece *piece) {
    return piece->source == TEDIT_DOCUMENT_ORIGINAL ?
           document->original + piece->offset : document->added + piece->offset;
}

size_t tedit_document_copy(const TeditDocument *document, size_t offset,
                            uint8_t *destination, size_t length) {
    size_t logical = 0U, copied = 0U, index;
    if (document == NULL || destination == NULL || offset >= document->length) return 0U;
    if (length > document->length - offset) length = document->length - offset;
    for (index = 0U; index < document->piece_count && copied < length; index++) {
        const TeditDocumentPiece *piece = &document->pieces[index];
        size_t within, take;
        if (logical + piece->length <= offset) { logical += piece->length; continue; }
        within = offset > logical ? offset - logical : 0U;
        take = piece->length - within;
        if (take > length - copied) take = length - copied;
        memcpy(destination + copied, tedit_document_piece_data(document, piece) + within, take);
        copied += take; offset += take; logical += piece->length;
    }
    return copied;
}

bool tedit_document_byte_at(const TeditDocument *document, size_t offset, uint8_t *value) {
    return value != NULL && tedit_document_copy(document, offset, value, 1U) == 1U;
}

static bool tedit_document_flatten(const TeditDocument *document, uint8_t **data) {
    uint8_t *copy = NULL;
    if (document->length > 0U) {
        copy = malloc(document->length);
        if (copy == NULL || tedit_document_copy(document, 0U, copy, document->length) != document->length) {
            free(copy); return false;
        }
    }
    *data = copy;
    return true;
}

/*
 * Compacts the piece table into one original buffer so the append-only added
 * buffer stays bounded.  Undo history stores its own copies of the changed
 * bytes at logical offsets, so it stays valid and is kept: undo and redo run
 * this while they still reference a history entry.  Everything is allocated
 * before the old state is released, so a failure leaves the document intact.
 */
static bool tedit_document_rebase(TeditDocument *document) {
    uint8_t *data;
    TeditDocumentPiece *pieces = NULL;
    if (!tedit_document_flatten(document, &data)) return false;
    if (document->length > 0U) {
        pieces = malloc(sizeof(*pieces));
        if (pieces == NULL) { free(data); return false; }
        pieces[0] = (TeditDocumentPiece){
            .source = TEDIT_DOCUMENT_ORIGINAL, .offset = 0U, .length = document->length,
            .newline_count = document->newline_count
        };
    }
    free(document->original); free(document->added); free(document->pieces);
    document->original = data; document->original_length = document->length;
    document->added = NULL; document->added_length = 0U; document->added_capacity = 0U;
    document->pieces = pieces; document->piece_count = pieces != NULL ? 1U : 0U;
    document->piece_capacity = document->piece_count;
    return true;
}

static size_t tedit_document_split_at(TeditDocument *document, size_t offset) {
    size_t logical = 0U, index;
    if (offset == document->length) return document->piece_count;
    for (index = 0U; index < document->piece_count; index++) {
        TeditDocumentPiece piece = document->pieces[index];
        if (offset == logical) return index;
        if (offset > logical && offset < logical + piece.length) {
            size_t left_length = offset - logical;
            const uint8_t *piece_data = tedit_document_piece_data(document, &piece);
            if (!tedit_document_reserve_pieces(document, document->piece_count + 1U)) return SIZE_MAX;
            memmove(&document->pieces[index + 2U], &document->pieces[index + 1U],
                    (document->piece_count - index - 1U) * sizeof(document->pieces[0]));
            document->pieces[index] = piece;
            document->pieces[index].length = left_length;
            document->pieces[index].newline_count =
                tedit_document_count_newlines(piece_data, left_length);
            document->pieces[index + 1U] = piece;
            document->pieces[index + 1U].offset += left_length;
            document->pieces[index + 1U].length -= left_length;
            document->pieces[index + 1U].newline_count =
                tedit_document_count_newlines(piece_data + left_length, piece.length - left_length);
            document->piece_count++;
            return index + 1U;
        }
        logical += piece.length;
    }
    return SIZE_MAX;
}

static bool tedit_document_replace_raw(TeditDocument *document, size_t offset, size_t remove_length,
                                        const uint8_t *data, size_t data_length) {
    size_t end_index, start_index, new_length, accumulation_limit;
    TeditDocumentPiece inserted;
    if (offset > document->length || remove_length > document->length - offset ||
        data_length > document->max_bytes ||
        document->length - remove_length > document->max_bytes - data_length) return false;
    new_length = document->length - remove_length + data_length;
    accumulation_limit =
        document->max_bytes > SIZE_MAX - document->undo_limit ?
        SIZE_MAX : document->max_bytes + document->undo_limit;
    if (data_length > 0U &&
        (document->added_length > SIZE_MAX - data_length ||
         document->added_length + data_length > accumulation_limit)) {
        if (!tedit_document_rebase(document)) return false;
    }
    if (data_length > 0U &&
        !tedit_document_reserve_added(document, document->added_length + data_length)) return false;
    end_index = tedit_document_split_at(document, offset + remove_length);
    if (end_index == SIZE_MAX) return false;
    start_index = tedit_document_split_at(document, offset);
    if (start_index == SIZE_MAX) return false;
    /*
     * Splitting the start can shift the end boundary one slot to the right.
     * Recompute it from the now exact logical boundaries.
     */
    end_index = tedit_document_split_at(document, offset + remove_length);
    if (end_index == SIZE_MAX || end_index < start_index) return false;
    if (data_length > 0U) {
        inserted = (TeditDocumentPiece){
            .source = TEDIT_DOCUMENT_ADDED, .offset = document->added_length,
            .length = data_length, .newline_count = tedit_document_count_newlines(data, data_length)
        };
        memcpy(document->added + document->added_length, data, data_length);
        document->added_length += data_length;
    } else {
        memset(&inserted, 0, sizeof(inserted));
    }
    if (end_index > start_index) {
        memmove(&document->pieces[start_index], &document->pieces[end_index],
                (document->piece_count - end_index) * sizeof(document->pieces[0]));
        document->piece_count -= end_index - start_index;
    }
    if (data_length > 0U) {
        if (!tedit_document_reserve_pieces(document, document->piece_count + 1U)) return false;
        memmove(&document->pieces[start_index + 1U], &document->pieces[start_index],
                (document->piece_count - start_index) * sizeof(document->pieces[0]));
        document->pieces[start_index] = inserted;
        document->piece_count++;
    }
    document->length = new_length;
    document->newline_count = tedit_document_recount_newlines(document);
    return true;
}

static bool tedit_document_reserve_history(TeditDocument *document, size_t capacity) {
    TeditDocumentEdit *history;
    size_t next, bytes;
    if (capacity <= document->history_capacity) return true;
    next = document->history_capacity > 0U ? document->history_capacity * 2U : 16U;
    if (next < capacity) next = capacity;
    if (!tedit_size_multiply(next, sizeof(*history), &bytes)) return false;
    history = realloc(document->history, bytes);
    if (history == NULL) return false;
    document->history = history; document->history_capacity = next;
    return true;
}

static void tedit_document_drop_history_front(TeditDocument *document) {
    size_t bytes;
    if (document->history_count == 0U) return;
    bytes = document->history[0].before_length + document->history[0].after_length;
    tedit_document_edit_destroy(&document->history[0]);
    memmove(&document->history[0], &document->history[1],
            (document->history_count - 1U) * sizeof(document->history[0]));
    document->history_count--;
    if (document->history_index > 0U) document->history_index--;
    document->history_bytes -= bytes;
    document->undo_truncated = true;
}

bool tedit_document_replace(TeditDocument *document, size_t offset, size_t remove_length,
                             const uint8_t *data, size_t data_length) {
    TeditDocumentEdit edit;
    size_t operation_bytes, index;
    uint64_t state_after;
    if (document == NULL || (data == NULL && data_length != 0U) ||
        offset > document->length || remove_length > document->length - offset) return false;
    if (remove_length == 0U && data_length == 0U) return true;
    memset(&edit, 0, sizeof(edit));
    edit.offset = offset; edit.before_length = remove_length; edit.after_length = data_length;
    edit.state_before = document->current_state; edit.state_after = document->next_state++;
    state_after = edit.state_after;
    if (remove_length > 0U) {
        edit.before = malloc(remove_length);
        if (edit.before == NULL ||
            tedit_document_copy(document, offset, edit.before, remove_length) != remove_length) {
            tedit_document_edit_destroy(&edit); return false;
        }
    }
    if (data_length > 0U) {
        edit.after = malloc(data_length);
        if (edit.after == NULL) { tedit_document_edit_destroy(&edit); return false; }
        memcpy(edit.after, data, data_length);
    }
    if (!tedit_document_replace_raw(document, offset, remove_length, data, data_length)) {
        tedit_document_edit_destroy(&edit); return false;
    }
    for (index = document->history_index; index < document->history_count; index++) {
        document->history_bytes -= document->history[index].before_length +
                                   document->history[index].after_length;
        tedit_document_edit_destroy(&document->history[index]);
    }
    document->history_count = document->history_index;
    operation_bytes = remove_length + data_length;
    if (operation_bytes > document->undo_limit ||
        !tedit_document_reserve_history(document, document->history_count + 1U)) {
        tedit_document_clear_history(document);
        tedit_document_edit_destroy(&edit);
        document->undo_truncated = true;
    } else {
        document->history[document->history_count++] = edit;
        document->history_index = document->history_count;
        document->history_bytes += operation_bytes;
        while (document->history_bytes > document->undo_limit && document->history_count > 0U) {
            tedit_document_drop_history_front(document);
        }
    }
    document->current_state = state_after;
    return true;
}

bool tedit_document_insert(TeditDocument *document, size_t offset,
                            const uint8_t *data, size_t length) {
    return tedit_document_replace(document, offset, 0U, data, length);
}

bool tedit_document_delete(TeditDocument *document, size_t offset, size_t length) {
    return tedit_document_replace(document, offset, length, NULL, 0U);
}

bool tedit_document_undo(TeditDocument *document) {
    const TeditDocumentEdit *edit;
    size_t index;
    if (document == NULL || document->history_index == 0U) return false;
    index = document->history_index - 1U;
    edit = &document->history[index];
    if (!tedit_document_replace_raw(document, edit->offset, edit->after_length,
                                     edit->before, edit->before_length)) return false;
    document->history_index = index;
    document->current_state = document->history[index].state_before;
    return true;
}

bool tedit_document_redo(TeditDocument *document) {
    const TeditDocumentEdit *edit;
    size_t index;
    if (document == NULL || document->history_index >= document->history_count) return false;
    index = document->history_index;
    edit = &document->history[index];
    if (!tedit_document_replace_raw(document, edit->offset, edit->before_length,
                                     edit->after, edit->after_length)) return false;
    document->history_index = index + 1U;
    document->current_state = document->history[index].state_after;
    return true;
}

bool tedit_document_can_undo(const TeditDocument *document) {
    return document != NULL && document->history_index > 0U;
}

bool tedit_document_can_redo(const TeditDocument *document) {
    return document != NULL && document->history_index < document->history_count;
}

bool tedit_document_is_dirty(const TeditDocument *document) {
    return document != NULL && document->current_state != document->clean_state;
}

void tedit_document_mark_clean(TeditDocument *document) {
    if (document != NULL) document->clean_state = document->current_state;
}

void tedit_document_mark_dirty(TeditDocument *document) {
    if (document != NULL && document->current_state == document->clean_state) {
        document->current_state = document->next_state++;
    }
}

size_t tedit_document_length(const TeditDocument *document) {
    return document != NULL ? document->length : 0U;
}

size_t tedit_document_line_count(const TeditDocument *document) {
    return document != NULL ? document->newline_count + 1U : 0U;
}

size_t tedit_document_line_start(const TeditDocument *document, size_t line) {
    size_t offset = 0U, current_line = 0U;
    uint8_t byte, next;
    if (document == NULL || line == 0U) return 0U;
    while (offset < document->length && tedit_document_byte_at(document, offset, &byte)) {
        if (byte == (uint8_t)'\r') {
            offset++;
            if (offset < document->length && tedit_document_byte_at(document, offset, &next) &&
                next == (uint8_t)'\n') offset++;
            if (++current_line == line) return offset;
        } else if (byte == (uint8_t)'\n') {
            offset++;
            if (++current_line == line) return offset;
        } else {
            offset++;
        }
    }
    return document->length;
}

size_t tedit_document_line_end(const TeditDocument *document, size_t line) {
    size_t start = tedit_document_line_start(document, line), offset;
    uint8_t byte;
    if (document == NULL) return 0U;
    for (offset = start; offset < document->length; offset++) {
        if (tedit_document_byte_at(document, offset, &byte) &&
            (byte == (uint8_t)'\n' || byte == (uint8_t)'\r')) return offset;
    }
    return document->length;
}

void tedit_document_offset_position(const TeditDocument *document, size_t offset,
                                     size_t *line, size_t *column) {
    size_t logical = 0U, current_line = 0U, current_column = 0U;
    uint8_t byte, next;
    if (document == NULL) return;
    if (offset > document->length) offset = document->length;
    while (logical < offset && tedit_document_byte_at(document, logical, &byte)) {
        if (byte == (uint8_t)'\r') {
            logical++;
            if (logical < offset && tedit_document_byte_at(document, logical, &next) &&
                next == (uint8_t)'\n') logical++;
            current_line++; current_column = 0U;
        } else if (byte == (uint8_t)'\n') {
            logical++; current_line++; current_column = 0U;
        } else {
            logical++; current_column++;
        }
    }
    if (line != NULL) *line = current_line;
    if (column != NULL) *column = current_column;
}
