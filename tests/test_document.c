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
           test_unicode();
}
