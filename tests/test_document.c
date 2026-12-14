#include "tedit/document.h"
#include "tedit/unicode.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

bool test_document(void);

static bool document_equals(const TeditDocument *document, const uint8_t *expected, size_t length) {
    uint8_t *copy;
    bool equal;
    if (tedit_document_length(document) != length) return false;
    if (length == 0U) return true;
    copy = malloc(length);
    if (copy == NULL) return false;
    equal = tedit_document_copy(document, 0U, copy, length) == length &&
            memcmp(copy, expected, length) == 0;
    free(copy);
    return equal;
}

static bool test_document_edits(void) {
    TeditDocument document;
    static const uint8_t initial[] = "alpha\nbeta\n";
    static const uint8_t inserted[] = "XY";
    uint8_t expected[64] = "alpha\nbeta\n";
    size_t expected_length = sizeof(initial) - 1U;
    tedit_document_init(&document, 1024U, 512U);
    if (!tedit_document_set(&document, initial, sizeof(initial) - 1U) ||
        tedit_document_line_count(&document) != 3U ||
        tedit_document_line_start(&document, 1U) != 6U ||
        tedit_document_line_end(&document, 1U) != 10U) {
        tedit_document_destroy(&document); return false;
    }
    memmove(expected + 5U + sizeof(inserted), expected + 5U, expected_length - 5U);
    memcpy(expected + 5U, inserted, sizeof(inserted)); expected_length += sizeof(inserted);
    if (!tedit_document_insert(&document, 5U, inserted, sizeof(inserted)) ||
        !document_equals(&document, expected, expected_length) ||
        !tedit_document_is_dirty(&document)) {
        tedit_document_destroy(&document); return false;
    }
    memmove(expected + 2U, expected + 7U, expected_length - 7U); expected_length -= 5U;
    if (!tedit_document_delete(&document, 2U, 5U) ||
        !document_equals(&document, expected, expected_length) ||
        !tedit_document_undo(&document)) {
        tedit_document_destroy(&document); return false;
    }
    expected_length += 5U;
    memmove(expected + 7U, expected + 2U, expected_length - 7U);
    memcpy(expected + 2U, "phaXY", 5U);
    if (!document_equals(&document, expected, expected_length) ||
        !tedit_document_undo(&document) ||
        !document_equals(&document, initial, sizeof(initial) - 1U) ||
        tedit_document_is_dirty(&document) ||
        !tedit_document_redo(&document) ||
        !tedit_document_is_dirty(&document)) {
        tedit_document_destroy(&document); return false;
    }
    tedit_document_mark_clean(&document);
    if (tedit_document_is_dirty(&document) || !tedit_document_undo(&document) ||
        !tedit_document_is_dirty(&document) || !tedit_document_redo(&document) ||
        tedit_document_is_dirty(&document)) {
        tedit_document_destroy(&document); return false;
    }
    tedit_document_destroy(&document);
    return true;
}

static uint32_t test_random_next(uint32_t *state) {
    *state = *state * 1664525U + 1013904223U;
    return *state;
}

static bool test_document_random(void) {
    TeditDocument document;
    uint8_t reference[4096];
    size_t length = 0U, iteration;
    uint32_t random = 0x12345678U;
    tedit_document_init(&document, sizeof(reference), 4096U);
    if (!tedit_document_set(&document, NULL, 0U)) return false;
    for (iteration = 0U; iteration < 1000U; iteration++) {
        bool insert = length == 0U || (test_random_next(&random) & 1U) == 0U;
        if (insert && length < sizeof(reference)) {
            size_t offset = (size_t)(test_random_next(&random) % (uint32_t)(length + 1U));
            uint8_t value = (uint8_t)('a' + test_random_next(&random) % 26U);
            memmove(reference + offset + 1U, reference + offset, length - offset);
            reference[offset] = value; length++;
            if (!tedit_document_insert(&document, offset, &value, 1U)) {
                tedit_document_destroy(&document); return false;
            }
        } else {
            size_t offset = (size_t)(test_random_next(&random) % (uint32_t)length);
            memmove(reference + offset, reference + offset + 1U, length - offset - 1U); length--;
            if (!tedit_document_delete(&document, offset, 1U)) {
                tedit_document_destroy(&document); return false;
            }
        }
        if (!document_equals(&document, reference, length)) {
            tedit_document_destroy(&document); return false;
        }
    }
    tedit_document_destroy(&document);
    return true;
}

static bool test_document_limits(void) {
    TeditDocument document;
    static const uint8_t initial[] = "1234";
    static const uint8_t too_large[] = "56";
    static const uint8_t replacement[] = "abcdefgh";
    bool ok;
    tedit_document_init(&document, 5U, 4U);
    ok = tedit_document_set(&document, initial, sizeof(initial) - 1U) &&
         !tedit_document_insert(&document, document.length, too_large,
                                 sizeof(too_large) - 1U) &&
         document_equals(&document, initial, sizeof(initial) - 1U) &&
         tedit_document_replace(&document, 0U, sizeof(initial) - 1U,
                                 replacement, 4U) &&
         document.undo_truncated &&
         !tedit_document_can_undo(&document);
    tedit_document_destroy(&document);
    return ok;
}

/*
 * Repeated undo/redo appends to the added buffer until the piece table is
 * compacted.  Compaction used to free the history entry that undo/redo was
 * still reading; it must keep both the history and its index intact.
 */
/* Reference line arithmetic: the byte-by-byte walk the index replaced. */
static size_t naive_line_start(const uint8_t *data, size_t length, size_t line) {
    size_t offset = 0U, current = 0U;
    if (line == 0U) return 0U;
    while (offset < length) {
        if (data[offset] == (uint8_t)'\r') {
            offset++;
            if (offset < length && data[offset] == (uint8_t)'\n') offset++;
            if (++current == line) return offset;
        } else if (data[offset++] == (uint8_t)'\n') {
            if (++current == line) return offset;
        }
    }
    return length;
}

static size_t naive_line_end(const uint8_t *data, size_t length, size_t line) {
    size_t offset;
    for (offset = naive_line_start(data, length, line); offset < length; offset++) {
        if (data[offset] == (uint8_t)'\n' || data[offset] == (uint8_t)'\r') return offset;
    }
    return length;
}

static void naive_position(const uint8_t *data, size_t length, size_t offset,
                           size_t *line, size_t *column) {
    size_t logical = 0U;
    *line = 0U; *column = 0U;
    if (offset > length) offset = length;
    while (logical < offset) {
        if (data[logical] == (uint8_t)'\r') {
            logical++;
            if (logical < offset && data[logical] == (uint8_t)'\n') logical++;
            (*line)++; *column = 0U;
        } else if (data[logical++] == (uint8_t)'\n') {
            (*line)++; *column = 0U;
        } else {
            (*column)++;
        }
    }
}

/*
 * Compares every index query with the reference walk over the flattened
 * content.  With `step` > 1 only every step-th line and offset is checked.
 */
static bool document_index_matches(const TeditDocument *document, size_t step) {
    size_t length = tedit_document_length(document), lines = 1U, line, offset;
    uint8_t *data = malloc(length > 0U ? length : 1U);
    bool ok = data != NULL && (length == 0U || tedit_document_copy(document, 0U, data, length) == length);
    for (offset = 0U; ok && offset < length; offset++) {
        if (data[offset] == (uint8_t)'\n' ||
            (data[offset] == (uint8_t)'\r' && (offset + 1U >= length || data[offset + 1U] != (uint8_t)'\n'))) lines++;
    }
    ok = ok && tedit_document_line_count(document) == lines;
    for (line = 0U; ok && line <= lines; line += step) {
        ok = tedit_document_line_start(document, line) == naive_line_start(data, length, line) &&
             tedit_document_line_end(document, line) == naive_line_end(data, length, line);
    }
    for (offset = 0U; ok && offset <= length; offset += step) {
        size_t got_line = SIZE_MAX, got_column = SIZE_MAX, want_line, want_column;
        uint8_t byte = 0U;
        tedit_document_offset_position(document, offset, &got_line, &got_column);
        naive_position(data, length, offset, &want_line, &want_column);
        ok = got_line == want_line && got_column == want_column &&
             (offset == length ? !tedit_document_byte_at(document, offset, &byte) :
              tedit_document_byte_at(document, offset, &byte) && byte == data[offset]);
    }
    free(data);
    return ok;
}

/* Small random edits full of CR, LF and CRLF pairs, with undo, redo and the
 * compaction that a small undo limit forces. */
static bool test_document_line_index_random(void) {
    static const uint8_t alphabet[] = { 'a', 'b', '\r', '\n', '\r', '\n', 'c' };
    TeditDocument document;
    uint8_t reference[2048], chunk[8];
    size_t length = 0U, iteration, index;
    uint32_t random = 0x2468aceU;
    bool ok = true;
    tedit_document_init(&document, sizeof(reference), 2048U);
    if (!tedit_document_set(&document, (const uint8_t *)"a\r\nb\rc\n", 7U)) return false;
    memcpy(reference, "a\r\nb\rc\n", 7U); length = 7U;
    for (iteration = 0U; ok && iteration < 3000U; iteration++) {
        uint32_t choice = test_random_next(&random) % 10U;
        size_t count = 1U + test_random_next(&random) % 8U;
        if (choice < 5U && length + count <= 1200U) {
            size_t offset = (size_t)(test_random_next(&random) % (uint32_t)(length + 1U));
            for (index = 0U; index < count; index++) {
                chunk[index] = alphabet[test_random_next(&random) % sizeof(alphabet)];
            }
            memmove(reference + offset + count, reference + offset, length - offset);
            memcpy(reference + offset, chunk, count); length += count;
            ok = tedit_document_insert(&document, offset, chunk, count);
        } else if (choice < 9U && length > 0U) {
            size_t offset = (size_t)(test_random_next(&random) % (uint32_t)length);
            if (count > length - offset) count = length - offset;
            memmove(reference + offset, reference + offset + count, length - offset - count);
            length -= count;
            ok = tedit_document_delete(&document, offset, count);
        } else if (tedit_document_can_undo(&document)) {
            ok = tedit_document_undo(&document) && document_index_matches(&document, 7U) &&
                 tedit_document_redo(&document);
        }
        ok = ok && document_equals(&document, reference, length) &&
             document_index_matches(&document, iteration % 50U == 0U ? 1U : 13U);
    }
    tedit_document_destroy(&document);
    return ok;
}

/* Multi-piece content: loads, pastes and deletions larger than one piece. */
static bool test_document_line_index_large(void) {
    enum { BASE = 200000, BLOCK = 150000 };
    TeditDocument document;
    uint8_t *base = malloc(BASE), *block = malloc(BLOCK);
    size_t index;
    bool ok = base != NULL && block != NULL;
    tedit_document_init(&document, 0U, 0U);
    for (index = 0U; ok && index < BASE; index++) {
        base[index] = index % 61U == 60U ? (uint8_t)'\n' : (uint8_t)('a' + index % 26U);
    }
    for (index = 0U; ok && index < BLOCK; index++) {
        block[index] = index % 37U == 35U ? (uint8_t)'\r' : index % 37U == 36U ? (uint8_t)'\n' :
                       (uint8_t)('A' + index % 26U);
    }
    /* A CR at a piece boundary followed by a LF in the next piece. */
    if (ok) base[TEDIT_DOCUMENT_PIECE_BYTES - 1U] = (uint8_t)'\r';
    if (ok) base[TEDIT_DOCUMENT_PIECE_BYTES] = (uint8_t)'\n';
    ok = ok && tedit_document_set(&document, base, BASE) && document_index_matches(&document, 997U) &&
         tedit_document_line_start(&document, 1U) == 61U &&
         tedit_document_insert(&document, 1000U, block, BLOCK) && document_index_matches(&document, 997U) &&
         tedit_document_delete(&document, 500U, 220000U) && document_index_matches(&document, 997U) &&
         tedit_document_insert(&document, TEDIT_DOCUMENT_PIECE_BYTES, (const uint8_t *)"\n", 1U) &&
         tedit_document_insert(&document, 3U, (const uint8_t *)"\r", 1U) &&
         document_index_matches(&document, 991U) &&
         tedit_document_undo(&document) && tedit_document_undo(&document) &&
         tedit_document_undo(&document) && document_index_matches(&document, 997U) &&
         tedit_document_undo(&document) && document_equals(&document, base, BASE) &&
         document_index_matches(&document, 997U) &&
         tedit_document_redo(&document) && document_index_matches(&document, 997U);
    for (index = 0U; ok && index < document.piece_count; index++) {
        ok = document.pieces[index].length > 0U &&
             document.pieces[index].length <= TEDIT_DOCUMENT_PIECE_BYTES;
    }
    tedit_document_destroy(&document);
    free(base); free(block);
    return ok;
}

static bool test_document_undo_rebase(void) {
    TeditDocument document;
    static const uint8_t initial[] = "0123456789012345678901234567890123456789";
    size_t round;
    bool ok = true;
    tedit_document_init(&document, 64U, 64U);
    if (!tedit_document_set(&document, initial, sizeof(initial) - 1U) ||
        !tedit_document_delete(&document, 0U, sizeof(initial) - 1U)) {
        tedit_document_destroy(&document); return false;
    }
    for (round = 0U; round < 10U && ok; round++) {
        ok = tedit_document_undo(&document) &&
             document_equals(&document, initial, sizeof(initial) - 1U) &&
             document.history_index == 0U && document.history_count == 1U &&
             !tedit_document_is_dirty(&document) &&
             tedit_document_line_count(&document) == 1U &&
             tedit_document_redo(&document) &&
             document.length == 0U && document.history_index == 1U &&
             tedit_document_is_dirty(&document);
    }
    ok = ok && document.added_length <= document.max_bytes + document.undo_limit &&
         tedit_document_can_undo(&document) && !tedit_document_can_redo(&document);
    tedit_document_destroy(&document);
    return ok;
}

static bool test_unicode(void) {
    static const uint8_t text[] = {
        'A', 0x65U, 0xccU, 0x81U, 0xf0U, 0x9fU, 0x91U, 0xa9U,
        0xe2U, 0x80U, 0x8dU, 0xf0U, 0x9fU, 0x92U, 0xbbU
    };
    size_t first = tedit_utf8_next_grapheme(text, sizeof(text), 0U);
    size_t second = tedit_utf8_next_grapheme(text, sizeof(text), first);
    size_t third = tedit_utf8_next_grapheme(text, sizeof(text), second);
    static const uint8_t crlf[] = { 'a', '\r', '\n', 'b' };
    static const uint8_t hangul[] = {
        0xe1U, 0x84U, 0x80U, 0xe1U, 0x85U, 0xa1U,
        0xe1U, 0x86U, 0xa8U
    };
    static const uint8_t regional[] = {
        0xf0U, 0x9fU, 0x87U, 0xbaU, 0xf0U, 0x9fU, 0x87U, 0xb8U,
        0xf0U, 0x9fU, 0x87U, 0xa6U
    };
    static const uint8_t family[] = {
        0xf0U, 0x9fU, 0x91U, 0xa9U, 0xe2U, 0x80U, 0x8dU,
        0xf0U, 0x9fU, 0x91U, 0xa9U, 0xe2U, 0x80U, 0x8dU,
        0xf0U, 0x9fU, 0x91U, 0xa7U, 0xe2U, 0x80U, 0x8dU,
        0xf0U, 0x9fU, 0x91U, 0xa6U
    };
    static const uint8_t indic[] = {
        0xe0U, 0xa4U, 0x95U, 0xe0U, 0xa5U, 0x8dU,
        0xe0U, 0xa4U, 0xb7U
    };
    static const uint8_t prepend[] = { 0xd8U, 0x80U, 'A' };
    static const uint8_t spacing_mark[] = {
        0xe0U, 0xa4U, 0x95U, 0xe0U, 0xa4U, 0xbeU
    };
    static const uint8_t copyright_text[] = { 0xc2U, 0xa9U };
    static const uint8_t copyright_emoji[] = {
        0xc2U, 0xa9U, 0xefU, 0xb8U, 0x8fU
    };
    size_t crlf_first = tedit_utf8_next_grapheme(crlf, sizeof(crlf), 0U);
    size_t crlf_second =
        tedit_utf8_next_grapheme(crlf, sizeof(crlf), crlf_first);
    size_t regional_first =
        tedit_utf8_next_grapheme(regional, sizeof(regional), 0U);
    return strcmp(TEDIT_UNICODE_VERSION, "17.0.0") == 0 &&
           tedit_utf8_validate(text, sizeof(text)) && first == 1U && second == 4U &&
           third == sizeof(text) &&
           tedit_utf8_previous_grapheme(text, sizeof(text), third) == second &&
           tedit_utf8_grapheme_width(text + second, third - second) == 2 &&
           crlf_first == 1U && crlf_second == 3U &&
           tedit_utf8_next_grapheme(crlf, sizeof(crlf), crlf_second) ==
           sizeof(crlf) &&
           tedit_utf8_next_grapheme(hangul, sizeof(hangul), 0U) ==
           sizeof(hangul) &&
           regional_first == 8U &&
           tedit_utf8_next_grapheme(regional, sizeof(regional),
                                     regional_first) == sizeof(regional) &&
           tedit_utf8_next_grapheme(family, sizeof(family), 0U) ==
           sizeof(family) &&
           tedit_utf8_next_grapheme(indic, sizeof(indic), 0U) ==
           sizeof(indic) &&
           tedit_utf8_next_grapheme(prepend, sizeof(prepend), 0U) ==
           sizeof(prepend) &&
           tedit_utf8_next_grapheme(spacing_mark, sizeof(spacing_mark), 0U) ==
           sizeof(spacing_mark) &&
           tedit_utf8_grapheme_width(copyright_text,
                                      sizeof(copyright_text)) == 1 &&
           tedit_utf8_grapheme_width(copyright_emoji,
                                      sizeof(copyright_emoji)) == 2 &&
           tedit_unicode_width(0x4f60U) == 2 &&
           tedit_unicode_width(0x0301U) == 0 &&
           tedit_unicode_is_word(0x015fU) &&
           !tedit_unicode_is_word(0x3001U);
}

bool test_document(void) {
    return test_document_edits() && test_document_random() &&
           test_document_limits() && test_document_undo_rebase() &&
           test_document_line_index_random() && test_document_line_index_large() &&
           test_unicode();
}
