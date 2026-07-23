#include "tuicon/unicode.h"

typedef enum TuiconGraphemeProperty {
    TUICON_GCB_OTHER,
    TUICON_GCB_CR,
    TUICON_GCB_LF,
    TUICON_GCB_CONTROL,
    TUICON_GCB_EXTEND,
    TUICON_GCB_ZWJ,
    TUICON_GCB_REGIONAL_INDICATOR,
    TUICON_GCB_PREPEND,
    TUICON_GCB_SPACING_MARK,
    TUICON_GCB_L,
    TUICON_GCB_V,
    TUICON_GCB_T,
    TUICON_GCB_LV,
    TUICON_GCB_LVT
} TuiconGraphemeProperty;

typedef enum TuiconIndicConjunctProperty {
    TUICON_INCB_NONE,
    TUICON_INCB_LINKER,
    TUICON_INCB_CONSONANT,
    TUICON_INCB_EXTEND
} TuiconIndicConjunctProperty;

typedef struct TuiconUnicodeRange {
    uint32_t first;
    uint32_t last;
} TuiconUnicodeRange;

typedef struct TuiconUnicodePropertyRange {
    uint32_t first;
    uint32_t last;
    uint8_t property;
} TuiconUnicodePropertyRange;

#include "unicode_tables.generated.h"

static bool tuicon_unicode_is_continuation(uint8_t byte) {
    return (byte & 0xc0U) == 0x80U;
}

TuiconUtf8Codepoint tuicon_utf8_decode(const uint8_t *text, size_t length) {
    TuiconUtf8Codepoint result = {
        .value = 0xfffdU, .length = length > 0U ? 1U : 0U, .valid = false
    };
    uint8_t first;
    if (text == NULL || length == 0U) return result;
    first = text[0];
    if (first <= 0x7fU) {
        result.value = first; result.length = 1U; result.valid = true;
        return result;
    }
    if (first >= 0xc2U && first <= 0xdfU && length >= 2U &&
        tuicon_unicode_is_continuation(text[1])) {
        result.value = ((uint32_t)(first & 0x1fU) << 6U) |
                       (uint32_t)(text[1] & 0x3fU);
        result.length = 2U; result.valid = true; return result;
    }
    if (first >= 0xe0U && first <= 0xefU && length >= 3U &&
        tuicon_unicode_is_continuation(text[1]) &&
        tuicon_unicode_is_continuation(text[2])) {
        uint32_t value = ((uint32_t)(first & 0x0fU) << 12U) |
                         ((uint32_t)(text[1] & 0x3fU) << 6U) |
                         (uint32_t)(text[2] & 0x3fU);
        if (value >= 0x800U && (value < 0xd800U || value > 0xdfffU)) {
            result.value = value; result.length = 3U; result.valid = true;
        }
        return result;
    }
    if (first >= 0xf0U && first <= 0xf4U && length >= 4U &&
        tuicon_unicode_is_continuation(text[1]) &&
        tuicon_unicode_is_continuation(text[2]) &&
        tuicon_unicode_is_continuation(text[3])) {
        uint32_t value = ((uint32_t)(first & 0x07U) << 18U) |
                         ((uint32_t)(text[1] & 0x3fU) << 12U) |
                         ((uint32_t)(text[2] & 0x3fU) << 6U) |
                         (uint32_t)(text[3] & 0x3fU);
        if (value >= 0x10000U && value <= 0x10ffffU) {
            result.value = value; result.length = 4U; result.valid = true;
        }
    }
    return result;
}

bool tuicon_utf8_validate(const uint8_t *text, size_t length) {
    size_t offset = 0U;
    if (text == NULL && length != 0U) return false;
    while (offset < length) {
        TuiconUtf8Codepoint codepoint =
            tuicon_utf8_decode(text + offset, length - offset);
        if (!codepoint.valid) return false;
        offset += codepoint.length;
    }
    return true;
}

size_t tuicon_utf8_encode(uint32_t value, uint8_t output[4]) {
    if (output == NULL || value > 0x10ffffU ||
        (value >= 0xd800U && value <= 0xdfffU)) return 0U;
    if (value <= 0x7fU) {
        output[0] = (uint8_t)value; return 1U;
    }
    if (value <= 0x7ffU) {
        output[0] = (uint8_t)(0xc0U | (value >> 6U));
        output[1] = (uint8_t)(0x80U | (value & 0x3fU));
        return 2U;
    }
    if (value <= 0xffffU) {
        output[0] = (uint8_t)(0xe0U | (value >> 12U));
        output[1] = (uint8_t)(0x80U | ((value >> 6U) & 0x3fU));
        output[2] = (uint8_t)(0x80U | (value & 0x3fU));
        return 3U;
    }
    output[0] = (uint8_t)(0xf0U | (value >> 18U));
    output[1] = (uint8_t)(0x80U | ((value >> 12U) & 0x3fU));
    output[2] = (uint8_t)(0x80U | ((value >> 6U) & 0x3fU));
    output[3] = (uint8_t)(0x80U | (value & 0x3fU));
    return 4U;
}

static uint8_t tuicon_unicode_property_lookup(
    const TuiconUnicodePropertyRange *ranges, size_t count, uint32_t value,
    uint8_t fallback) {
    size_t low = 0U, high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2U;
        if (value < ranges[middle].first) {
            high = middle;
        } else if (value > ranges[middle].last) {
            low = middle + 1U;
        } else {
            return ranges[middle].property;
        }
    }
    return fallback;
}

static bool tuicon_unicode_range_lookup(const TuiconUnicodeRange *ranges,
                                        size_t count, uint32_t value) {
    size_t low = 0U, high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2U;
        if (value < ranges[middle].first) {
            high = middle;
        } else if (value > ranges[middle].last) {
            low = middle + 1U;
        } else {
            return true;
        }
    }
    return false;
}

static TuiconGraphemeProperty tuicon_unicode_grapheme_property(
    uint32_t value) {
    return (TuiconGraphemeProperty)tuicon_unicode_property_lookup(
        tuicon_unicode_grapheme_ranges,
        sizeof(tuicon_unicode_grapheme_ranges) /
        sizeof(tuicon_unicode_grapheme_ranges[0]),
        value, (uint8_t)TUICON_GCB_OTHER);
}

static TuiconIndicConjunctProperty tuicon_unicode_incb_property(
    uint32_t value) {
    return (TuiconIndicConjunctProperty)tuicon_unicode_property_lookup(
        tuicon_unicode_incb_ranges,
        sizeof(tuicon_unicode_incb_ranges) /
        sizeof(tuicon_unicode_incb_ranges[0]),
        value, (uint8_t)TUICON_INCB_NONE);
}

static bool tuicon_unicode_is_extended_pictographic(uint32_t value) {
    return tuicon_unicode_range_lookup(
        tuicon_unicode_extended_pictographic_ranges,
        sizeof(tuicon_unicode_extended_pictographic_ranges) /
        sizeof(tuicon_unicode_extended_pictographic_ranges[0]), value);
}

static bool tuicon_unicode_grapheme_no_break(
    TuiconGraphemeProperty previous, TuiconGraphemeProperty current,
    bool previous_zwj_after_pictographic, bool incb_has_consonant,
    bool incb_has_linker, TuiconIndicConjunctProperty current_incb,
    unsigned regional_count, uint32_t current_value) {
    if (previous == TUICON_GCB_CR && current == TUICON_GCB_LF) return true;
    if (previous == TUICON_GCB_CR || previous == TUICON_GCB_LF ||
        previous == TUICON_GCB_CONTROL ||
        current == TUICON_GCB_CR || current == TUICON_GCB_LF ||
        current == TUICON_GCB_CONTROL) return false;
    if (previous == TUICON_GCB_L &&
        (current == TUICON_GCB_L || current == TUICON_GCB_V ||
         current == TUICON_GCB_LV || current == TUICON_GCB_LVT)) return true;
    if ((previous == TUICON_GCB_LV || previous == TUICON_GCB_V) &&
        (current == TUICON_GCB_V || current == TUICON_GCB_T)) return true;
    if ((previous == TUICON_GCB_LVT || previous == TUICON_GCB_T) &&
        current == TUICON_GCB_T) return true;
    if (current == TUICON_GCB_EXTEND || current == TUICON_GCB_ZWJ ||
        current == TUICON_GCB_SPACING_MARK) return true;
    if (previous == TUICON_GCB_PREPEND) return true;
    if (current_incb == TUICON_INCB_CONSONANT && incb_has_consonant &&
        incb_has_linker) return true;
    if (previous == TUICON_GCB_ZWJ && previous_zwj_after_pictographic &&
        tuicon_unicode_is_extended_pictographic(current_value)) return true;
    return previous == TUICON_GCB_REGIONAL_INDICATOR &&
           current == TUICON_GCB_REGIONAL_INDICATOR &&
           regional_count % 2U == 1U;
}

size_t tuicon_utf8_next_grapheme(const uint8_t *text, size_t length,
                                 size_t offset) {
    TuiconUtf8Codepoint first;
    TuiconGraphemeProperty previous;
    TuiconIndicConjunctProperty first_incb;
    size_t position;
    unsigned regional_count;
    bool pictographic_extend_chain;
    bool previous_zwj_after_pictographic = false;
    bool incb_has_consonant, incb_has_linker = false;
    if (text == NULL || offset >= length) return length;
    first = tuicon_utf8_decode(text + offset, length - offset);
    if (!first.valid) return offset + 1U;
    position = offset + first.length;
    previous = tuicon_unicode_grapheme_property(first.value);
    first_incb = tuicon_unicode_incb_property(first.value);
    incb_has_consonant = first_incb == TUICON_INCB_CONSONANT;
    pictographic_extend_chain =
        tuicon_unicode_is_extended_pictographic(first.value);
    regional_count = previous == TUICON_GCB_REGIONAL_INDICATOR ? 1U : 0U;
    while (position < length) {
        TuiconUtf8Codepoint next =
            tuicon_utf8_decode(text + position, length - position);
        TuiconGraphemeProperty current;
        TuiconIndicConjunctProperty current_incb;
        bool current_zwj_after_pictographic;
        if (!next.valid) break;
        current = tuicon_unicode_grapheme_property(next.value);
        current_incb = tuicon_unicode_incb_property(next.value);
        if (!tuicon_unicode_grapheme_no_break(
                previous, current, previous_zwj_after_pictographic,
                incb_has_consonant, incb_has_linker, current_incb,
                regional_count, next.value)) break;

        current_zwj_after_pictographic =
            current == TUICON_GCB_ZWJ && pictographic_extend_chain;
        if (tuicon_unicode_is_extended_pictographic(next.value)) {
            pictographic_extend_chain = true;
        } else if (current != TUICON_GCB_EXTEND) {
            pictographic_extend_chain = false;
        }
        if (current_incb == TUICON_INCB_CONSONANT) {
            incb_has_consonant = true; incb_has_linker = false;
        } else if (current_incb == TUICON_INCB_LINKER) {
            if (incb_has_consonant) incb_has_linker = true;
        } else if (current_incb != TUICON_INCB_EXTEND) {
            incb_has_consonant = false; incb_has_linker = false;
        }
        if (current == TUICON_GCB_REGIONAL_INDICATOR) {
            regional_count++;
        } else {
            regional_count = 0U;
        }
        previous_zwj_after_pictographic = current_zwj_after_pictographic;
        previous = current;
        position += next.length;
    }
    return position;
}

size_t tuicon_utf8_previous_grapheme(const uint8_t *text, size_t length,
                                     size_t offset) {
    size_t position = 0U;
    if (text == NULL || offset == 0U) return 0U;
    if (offset > length) offset = length;
    while (position < offset) {
        size_t next = tuicon_utf8_next_grapheme(text, length, position);
        if (next >= offset || next <= position) return position;
        position = next;
    }
    return position;
}

int tuicon_unicode_width(uint32_t value) {
    TuiconGraphemeProperty property =
        tuicon_unicode_grapheme_property(value);
    if (value == 0U || property == TUICON_GCB_CR ||
        property == TUICON_GCB_LF || property == TUICON_GCB_CONTROL ||
        property == TUICON_GCB_EXTEND || property == TUICON_GCB_ZWJ) {
        return 0;
    }
    if (tuicon_unicode_range_lookup(
            tuicon_unicode_wide_ranges,
            sizeof(tuicon_unicode_wide_ranges) /
            sizeof(tuicon_unicode_wide_ranges[0]), value) ||
        tuicon_unicode_range_lookup(
            tuicon_unicode_emoji_presentation_ranges,
            sizeof(tuicon_unicode_emoji_presentation_ranges) /
            sizeof(tuicon_unicode_emoji_presentation_ranges[0]), value)) {
        return 2;
    }
    return 1;
}

int tuicon_utf8_grapheme_width(const uint8_t *text, size_t length) {
    size_t offset = 0U;
    int width = 0;
    bool variation_emoji = false, has_joiner = false;
    bool has_pictographic = false;
    while (offset < length) {
        TuiconUtf8Codepoint codepoint =
            tuicon_utf8_decode(text + offset, length - offset);
        int current;
        if (!codepoint.valid) return width > 0 ? width : 1;
        current = tuicon_unicode_width(codepoint.value);
        if (current > width) width = current;
        if (codepoint.value == 0xfe0fU) variation_emoji = true;
        if (codepoint.value == 0x200dU) has_joiner = true;
        if (tuicon_unicode_is_extended_pictographic(codepoint.value)) {
            has_pictographic = true;
        }
        offset += codepoint.length;
    }
    if ((variation_emoji || has_joiner) && has_pictographic && width < 2) {
        width = 2;
    }
    return width > 0 ? width : 1;
}

bool tuicon_unicode_is_word(uint32_t value) {
    return tuicon_unicode_range_lookup(
        tuicon_unicode_xid_continue_ranges,
        sizeof(tuicon_unicode_xid_continue_ranges) /
        sizeof(tuicon_unicode_xid_continue_ranges[0]), value);
}
