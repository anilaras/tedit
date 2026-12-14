#include "tedit/document.h"
#include "tedit/util.h"

#include <stdlib.h>
#include <string.h>

/*
 * Piece table with a small index.  Every piece is at most
 * TEDIT_DOCUMENT_PIECE_BYTES long and records its logical offset and the
 * number of line breaks before it, so offset and line lookups are a binary
 * search over the pieces plus a scan of at most one piece.  Edits re-index the
 * pieces after the changed one; that work is proportional to the piece count,
 * never to the document size.
 */

static const uint8_t *tedit_document_piece_data(const TeditDocument *document,
                                                  const TeditDocumentPiece *piece) {
    return piece->source == TEDIT_DOCUMENT_ORIGINAL ?
           document->original + piece->offset : document->added + piece->offset;
}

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

/* Whether the byte after position `within` of piece `index` is a LF. */
static bool tedit_document_lf_follows(const TeditDocument *document, size_t index, size_t within) {
    const TeditDocumentPiece *piece = &document->pieces[index];
    if (within + 1U < piece->length) {
        return tedit_document_piece_data(document, piece)[within + 1U] == (uint8_t)'\n';
    }
    return index + 1U < document->piece_count && document->pieces[index + 1U].length > 0U &&
           tedit_document_piece_data(document, &document->pieces[index + 1U])[0] == (uint8_t)'\n';
}

/*
 * Line breaks that end inside a piece.  A CR closing one piece and a LF
 * opening the next form one break, which is counted with the LF.
 */
static size_t tedit_document_piece_breaks(const TeditDocument *document, size_t index) {
    const TeditDocumentPiece *piece = &document->pieces[index];
    size_t breaks = piece->newline_count;
    if (breaks > 0U && piece->length > 0U &&
        tedit_document_piece_data(document, piece)[piece->length - 1U] == (uint8_t)'\r' &&
        tedit_document_lf_follows(document, index, piece->length - 1U)) breaks--;
    return breaks;
}

/*
 * Recomputes the index from piece `from - 1` onwards.  The pieces before it
 * must be unchanged, so the recorded start of piece `from - 1` is still exact.
 */
static void tedit_document_reindex(TeditDocument *document, size_t from) {
    size_t index = from > 0U ? from - 1U : 0U, offset = 0U, lines = 0U;
    if (index > 0U && index < document->piece_count) {
        offset = document->pieces[index].logical_offset;
        lines = document->pieces[index].lines_before;
    } else {
        index = 0U;
    }
    for (; index < document->piece_count; index++) {
        document->pieces[index].logical_offset = offset;
        document->pieces[index].lines_before = lines;
        offset += document->pieces[index].length;
        lines += tedit_document_piece_breaks(document, index);
    }
    document->newline_count = lines;
}

/* Index of the piece holding `offset`; requires offset < document->length. */
static size_t tedit_document_find_piece(const TeditDocument *document, size_t offset) {
    size_t low = 0U, high = document->piece_count;
    while (high - low > 1U) {
        size_t middle = low + (high - low) / 2U;
        if (document->pieces[middle].logical_offset <= offset) low = middle; else high = middle;
    }
    return low;
}

/* Index of the piece in which line break number `line` (1-based) ends. */
static size_t tedit_document_find_line_piece(const TeditDocument *document, size_t line) {
    size_t low = 0U, high = document->piece_count;
    while (high - low > 1U) {
        size_t middle = low + (high - low) / 2U;
        if (document->pieces[middle].lines_before < line) low = middle; else high = middle;
    }
    return low;
}

/* Splits `data` into bounded original pieces; the caller owns *pieces. */
static bool tedit_document_chunk_pieces(const uint8_t *data, size_t length,
                                         TeditDocumentPiece **pieces, size_t *count) {
    size_t chunks, bytes, index;
    TeditDocumentPiece *result;
    *pieces = NULL; *count = 0U;
    if (length == 0U) return true;
    chunks = length / TEDIT_DOCUMENT_PIECE_BYTES + (length % TEDIT_DOCUMENT_PIECE_BYTES != 0U ? 1U : 0U);
    if (!tedit_size_multiply(chunks, sizeof(*result), &bytes)) return false;
    result = malloc(bytes);
    if (result == NULL) return false;
    for (index = 0U; index < chunks; index++) {
        size_t offset = index * TEDIT_DOCUMENT_PIECE_BYTES;
        size_t piece_length = length - offset < TEDIT_DOCUMENT_PIECE_BYTES ?
                              length - offset : TEDIT_DOCUMENT_PIECE_BYTES;
        result[index] = (TeditDocumentPiece){
            .source = TEDIT_DOCUMENT_ORIGINAL, .offset = offset, .length = piece_length,
            .newline_count = tedit_document_count_newlines(data + offset, piece_length)
        };
    }
    *pieces = result; *count = chunks;
    return true;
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
    document->edit_low = SIZE_MAX;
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
    TeditDocumentPiece *pieces;
    size_t piece_count;
    if (document == NULL || (data == NULL && length != 0U) || length > document->max_bytes) return false;
    if (length > 0U) {
        original = malloc(length);
        if (original == NULL) return false;
        memcpy(original, data, length);
    }
    if (!tedit_document_chunk_pieces(original, length, &pieces, &piece_count)) {
        free(original); return false;
    }
    free(document->original); free(document->added); free(document->pieces);
    tedit_document_clear_history(document);
    document->original = original; document->original_length = length;
    document->added = NULL; document->added_length = 0U; document->added_capacity = 0U;
    document->pieces = pieces; document->piece_count = piece_count; document->piece_capacity = piece_count;
    document->length = length;
    document->current_state = 0U; document->clean_state = 0U; document->next_state = 1U;
    document->undo_truncated = false;
    document->edit_low = 0U;
    tedit_document_reindex(document, 0U);
    return true;
}

size_t tedit_document_copy(const TeditDocument *document, size_t offset,
                            uint8_t *destination, size_t length) {
    size_t copied = 0U, index;
    if (document == NULL || destination == NULL || offset >= document->length) return 0U;
    if (length > document->length - offset) length = document->length - offset;
    for (index = tedit_document_find_piece(document, offset);
         index < document->piece_count && copied < length; index++) {
        const TeditDocumentPiece *piece = &document->pieces[index];
        size_t within = offset - piece->logical_offset, take = piece->length - within;
        if (take > length - copied) take = length - copied;
        memcpy(destination + copied, tedit_document_piece_data(document, piece) + within, take);
        copied += take; offset += take;
    }
    return copied;
}

bool tedit_document_byte_at(const TeditDocument *document, size_t offset, uint8_t *value) {
    const TeditDocumentPiece *piece;
    if (document == NULL || value == NULL || offset >= document->length) return false;
    piece = &document->pieces[tedit_document_find_piece(document, offset)];
    *value = tedit_document_piece_data(document, piece)[offset - piece->logical_offset];
    return true;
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
    TeditDocumentPiece *pieces;
    size_t piece_count;
    if (!tedit_document_flatten(document, &data)) return false;
    if (!tedit_document_chunk_pieces(data, document->length, &pieces, &piece_count)) {
        free(data); return false;
    }
    free(document->original); free(document->added); free(document->pieces);
    document->original = data; document->original_length = document->length;
    document->added = NULL; document->added_length = 0U; document->added_capacity = 0U;
    document->pieces = pieces; document->piece_count = piece_count;
    document->piece_capacity = piece_count;
    tedit_document_reindex(document, 0U);
    return true;
}

/*
 * Makes `offset` a piece boundary and returns the index of the piece that
 * starts there (piece_count at the end).  The index stays exact.
 */
static size_t tedit_document_split_at(TeditDocument *document, size_t offset) {
    TeditDocumentPiece piece;
    const uint8_t *piece_data;
    size_t index, left_length;
    if (offset == document->length) return document->piece_count;
    if (offset > document->length) return SIZE_MAX;
    index = tedit_document_find_piece(document, offset);
    piece = document->pieces[index];
    if (offset == piece.logical_offset) return index;
    left_length = offset - piece.logical_offset;
    piece_data = tedit_document_piece_data(document, &piece);
    if (!tedit_document_reserve_pieces(document, document->piece_count + 1U)) return SIZE_MAX;
    memmove(&document->pieces[index + 2U], &document->pieces[index + 1U],
            (document->piece_count - index - 1U) * sizeof(document->pieces[0]));
    document->pieces[index] = piece;
    document->pieces[index].length = left_length;
    document->pieces[index].newline_count = tedit_document_count_newlines(piece_data, left_length);
    document->pieces[index + 1U] = piece;
    document->pieces[index + 1U].offset += left_length;
    document->pieces[index + 1U].length -= left_length;
    document->pieces[index + 1U].newline_count =
        tedit_document_count_newlines(piece_data + left_length, piece.length - left_length);
    document->pieces[index + 1U].logical_offset = offset;
    document->piece_count++;
    document->pieces[index + 1U].lines_before =
        piece.lines_before + tedit_document_piece_breaks(document, index);
    return index + 1U;
}

static bool tedit_document_replace_raw(TeditDocument *document, size_t offset, size_t remove_length,
                                        const uint8_t *data, size_t data_length) {
    size_t end_index, start_index, new_length, accumulation_limit, chunks = 0U, index;
    TeditDocumentPiece *previous;
    bool merge;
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
    if (data_length > 0U) {
        chunks = data_length / TEDIT_DOCUMENT_PIECE_BYTES +
                 (data_length % TEDIT_DOCUMENT_PIECE_BYTES != 0U ? 1U : 0U);
    }
    /* Splitting adds at most two pieces; reserve everything up front so no
     * allocation can fail once the table is being rewritten. */
    if (document->piece_count > SIZE_MAX - 2U - chunks ||
        !tedit_document_reserve_pieces(document, document->piece_count + 2U + chunks)) return false;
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
    if (end_index > start_index) {
        memmove(&document->pieces[start_index], &document->pieces[end_index],
                (document->piece_count - end_index) * sizeof(document->pieces[0]));
        document->piece_count -= end_index - start_index;
    }
    previous = start_index > 0U ? &document->pieces[start_index - 1U] : NULL;
    /* Consecutive typing appends to the previous added piece. */
    merge = data_length > 0U && data_length <= TEDIT_DOCUMENT_PIECE_BYTES && previous != NULL &&
            previous->source == TEDIT_DOCUMENT_ADDED &&
            previous->offset + previous->length == document->added_length &&
            previous->length <= TEDIT_DOCUMENT_PIECE_BYTES - data_length;
    if (data_length > 0U) memcpy(document->added + document->added_length, data, data_length);
    if (merge) {
        bool crlf = previous->length > 0U &&
                    document->added[previous->offset + previous->length - 1U] == (uint8_t)'\r' &&
                    data[0] == (uint8_t)'\n';
        previous->newline_count += tedit_document_count_newlines(data, data_length) - (crlf ? 1U : 0U);
        previous->length += data_length;
    } else if (chunks > 0U) {
        memmove(&document->pieces[start_index + chunks], &document->pieces[start_index],
                (document->piece_count - start_index) * sizeof(document->pieces[0]));
        for (index = 0U; index < chunks; index++) {
            size_t within = index * TEDIT_DOCUMENT_PIECE_BYTES;
            size_t piece_length = data_length - within < TEDIT_DOCUMENT_PIECE_BYTES ?
                                  data_length - within : TEDIT_DOCUMENT_PIECE_BYTES;
            document->pieces[start_index + index] = (TeditDocumentPiece){
                .source = TEDIT_DOCUMENT_ADDED, .offset = document->added_length + within,
                .length = piece_length,
                .newline_count = tedit_document_count_newlines(data + within, piece_length)
            };
        }
        document->piece_count += chunks;
    }
    document->added_length += data_length;
    document->length = new_length;
    tedit_document_reindex(document, start_index);
    if (offset < document->edit_low) document->edit_low = offset;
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
    const TeditDocumentPiece *piece;
    const uint8_t *data;
    size_t index, within, count;
    if (document == NULL || line == 0U) return 0U;
    if (line > document->newline_count) return document->length;
    index = tedit_document_find_line_piece(document, line);
    piece = &document->pieces[index];
    data = tedit_document_piece_data(document, piece);
    count = piece->lines_before;
    for (within = 0U; within < piece->length; within++) {
        if (data[within] == (uint8_t)'\r' && tedit_document_lf_follows(document, index, within)) continue;
        if (data[within] == (uint8_t)'\n' || data[within] == (uint8_t)'\r') {
            if (++count == line) return piece->logical_offset + within + 1U;
        }
    }
    return document->length;
}

size_t tedit_document_line_end(const TeditDocument *document, size_t line) {
    size_t start, index;
    if (document == NULL) return 0U;
    start = tedit_document_line_start(document, line);
    if (start >= document->length) return document->length;
    for (index = tedit_document_find_piece(document, start); index < document->piece_count; index++) {
        const TeditDocumentPiece *piece = &document->pieces[index];
        const uint8_t *data = tedit_document_piece_data(document, piece);
        size_t within = start > piece->logical_offset ? start - piece->logical_offset : 0U;
        for (; within < piece->length; within++) {
            if (data[within] == (uint8_t)'\n' || data[within] == (uint8_t)'\r') {
                return piece->logical_offset + within;
            }
        }
    }
    return document->length;
}

/*
 * An offset between the CR and LF of a CRLF pair reports the following line,
 * column zero, as a byte-by-byte walk that stops at the CR would.
 */
void tedit_document_offset_position(const TeditDocument *document, size_t offset,
                                     size_t *line, size_t *column) {
    const TeditDocumentPiece *piece;
    const uint8_t *data;
    size_t index, within, last, count, line_start = SIZE_MAX;
    if (document == NULL) return;
    if (offset > document->length) offset = document->length;
    if (offset == 0U) {
        if (line != NULL) *line = 0U;
        if (column != NULL) *column = 0U;
        return;
    }
    index = tedit_document_find_piece(document, offset - 1U);
    piece = &document->pieces[index];
    data = tedit_document_piece_data(document, piece);
    count = piece->lines_before;
    last = offset - 1U - piece->logical_offset;
    for (within = 0U; within <= last; within++) {
        if (data[within] == (uint8_t)'\r' && within < last && data[within + 1U] == (uint8_t)'\n') continue;
        if (data[within] == (uint8_t)'\n' || data[within] == (uint8_t)'\r') {
            count++;
            line_start = piece->logical_offset + within + 1U;
        }
    }
    if (line_start == SIZE_MAX) line_start = tedit_document_line_start(document, count);
    if (line != NULL) *line = count;
    if (column != NULL) *column = offset > line_start ? offset - line_start : 0U;
}
