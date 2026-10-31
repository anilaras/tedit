#include "tedit/unicode.h"

typedef enum TeditGraphemeProperty {
    TEDIT_GCB_OTHER,
    TEDIT_GCB_CR,
    TEDIT_GCB_LF,
    TEDIT_GCB_CONTROL,
    TEDIT_GCB_EXTEND,
    TEDIT_GCB_ZWJ,
    TEDIT_GCB_REGIONAL_INDICATOR,
    TEDIT_GCB_PREPEND,
    TEDIT_GCB_SPACING_MARK,
    TEDIT_GCB_L,
    TEDIT_GCB_V,
    TEDIT_GCB_T,
    TEDIT_GCB_LV,
    TEDIT_GCB_LVT
} TeditGraphemeProperty;

typedef enum TeditIndicConjunctProperty {
    TEDIT_INCB_NONE,
    TEDIT_INCB_LINKER,
    TEDIT_INCB_CONSONANT,
    TEDIT_INCB_EXTEND
} TeditIndicConjunctProperty;

typedef struct TeditUnicodeRange {
    uint32_t first;
    uint32_t last;
} TeditUnicodeRange;

typedef struct TeditUnicodePropertyRange {
    uint32_t first;
    uint32_t last;
    uint8_t property;
} TeditUnicodePropertyRange;

#include "unicode_tables.generated.h"

static bool tedit_unicode_is_continuation(uint8_t byte) {
    return (byte & 0xc0U) == 0x80U;
}

TeditUtf8Codepoint tedit_utf8_decode(const uint8_t *text, size_t length) {
    TeditUtf8Codepoint result = {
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
        tedit_unicode_is_continuation(text[1])) {
        result.value = ((uint32_t)(first & 0x1fU) << 6U) |
                       (uint32_t)(text[1] & 0x3fU);
        result.length = 2U; result.valid = true; return result;
    }
    if (first >= 0xe0U && first <= 0xefU && length >= 3U &&
        tedit_unicode_is_continuation(text[1]) &&
        tedit_unicode_is_continuation(text[2])) {
        uint32_t value = ((uint32_t)(first & 0x0fU) << 12U) |
                         ((uint32_t)(text[1] & 0x3fU) << 6U) |
                         (uint32_t)(text[2] & 0x3fU);
        if (value >= 0x800U && (value < 0xd800U || value > 0xdfffU)) {
            result.value = value; result.length = 3U; result.valid = true;
        }
        return result;
    }
    if (first >= 0xf0U && first <= 0xf4U && length >= 4U &&
        tedit_unicode_is_continuation(text[1]) &&
        tedit_unicode_is_continuation(text[2]) &&
        tedit_unicode_is_continuation(text[3])) {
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

bool tedit_utf8_validate(const uint8_t *text, size_t length) {
    size_t offset = 0U;
    if (text == NULL && length != 0U) return false;
    while (offset < length) {
        TeditUtf8Codepoint codepoint =
            tedit_utf8_decode(text + offset, length - offset);
        if (!codepoint.valid) return false;
        offset += codepoint.length;
    }
    return true;
}

size_t tedit_utf8_encode(uint32_t value, uint8_t output[4]) {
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

static uint8_t tedit_unicode_property_lookup(
    const TeditUnicodePropertyRange *ranges, size_t count, uint32_t value,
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

static bool tedit_unicode_range_lookup(const TeditUnicodeRange *ranges,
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

static TeditGraphemeProperty tedit_unicode_grapheme_property(
    uint32_t value) {
    return (TeditGraphemeProperty)tedit_unicode_property_lookup(
        tedit_unicode_grapheme_ranges,
        sizeof(tedit_unicode_grapheme_ranges) /
        sizeof(tedit_unicode_grapheme_ranges[0]),
        value, (uint8_t)TEDIT_GCB_OTHER);
}

static TeditIndicConjunctProperty tedit_unicode_incb_property(
    uint32_t value) {
    return (TeditIndicConjunctProperty)tedit_unicode_property_lookup(
        tedit_unicode_incb_ranges,
        sizeof(tedit_unicode_incb_ranges) /
        sizeof(tedit_unicode_incb_ranges[0]),
        value, (uint8_t)TEDIT_INCB_NONE);
}

static bool tedit_unicode_is_extended_pictographic(uint32_t value) {
    return tedit_unicode_range_lookup(
        tedit_unicode_extended_pictographic_ranges,
        sizeof(tedit_unicode_extended_pictographic_ranges) /
        sizeof(tedit_unicode_extended_pictographic_ranges[0]), value);
}

static bool tedit_unicode_grapheme_no_break(
    TeditGraphemeProperty previous, TeditGraphemeProperty current,
    bool previous_zwj_after_pictographic, bool incb_has_consonant,
    bool incb_has_linker, TeditIndicConjunctProperty current_incb,
    unsigned regional_count, uint32_t current_value) {
    if (previous == TEDIT_GCB_CR && current == TEDIT_GCB_LF) return true;
    if (previous == TEDIT_GCB_CR || previous == TEDIT_GCB_LF ||
        previous == TEDIT_GCB_CONTROL ||
        current == TEDIT_GCB_CR || current == TEDIT_GCB_LF ||
        current == TEDIT_GCB_CONTROL) return false;
    if (previous == TEDIT_GCB_L &&
        (current == TEDIT_GCB_L || current == TEDIT_GCB_V ||
         current == TEDIT_GCB_LV || current == TEDIT_GCB_LVT)) return true;
    if ((previous == TEDIT_GCB_LV || previous == TEDIT_GCB_V) &&
        (current == TEDIT_GCB_V || current == TEDIT_GCB_T)) return true;
    if ((previous == TEDIT_GCB_LVT || previous == TEDIT_GCB_T) &&
        current == TEDIT_GCB_T) return true;
    if (current == TEDIT_GCB_EXTEND || current == TEDIT_GCB_ZWJ ||
        current == TEDIT_GCB_SPACING_MARK) return true;
    if (previous == TEDIT_GCB_PREPEND) return true;
    if (current_incb == TEDIT_INCB_CONSONANT && incb_has_consonant &&
        incb_has_linker) return true;
    if (previous == TEDIT_GCB_ZWJ && previous_zwj_after_pictographic &&
        tedit_unicode_is_extended_pictographic(current_value)) return true;
    return previous == TEDIT_GCB_REGIONAL_INDICATOR &&
           current == TEDIT_GCB_REGIONAL_INDICATOR &&
           regional_count % 2U == 1U;
}

size_t tedit_utf8_next_grapheme(const uint8_t *text, size_t length,
                                 size_t offset) {
    TeditUtf8Codepoint first;
    TeditGraphemeProperty previous;
    TeditIndicConjunctProperty first_incb;
    size_t position;
    unsigned regional_count;
    bool pictographic_extend_chain;
    bool previous_zwj_after_pictographic = false;
    bool incb_has_consonant, incb_has_linker = false;
    if (text == NULL || offset >= length) return length;
    first = tedit_utf8_decode(text + offset, length - offset);
    if (!first.valid) return offset + 1U;
    position = offset + first.length;
    previous = tedit_unicode_grapheme_property(first.value);
    first_incb = tedit_unicode_incb_property(first.value);
    incb_has_consonant = first_incb == TEDIT_INCB_CONSONANT;
    pictographic_extend_chain =
        tedit_unicode_is_extended_pictographic(first.value);
    regional_count = previous == TEDIT_GCB_REGIONAL_INDICATOR ? 1U : 0U;
    while (position < length) {
        TeditUtf8Codepoint next =
            tedit_utf8_decode(text + position, length - position);
        TeditGraphemeProperty current;
        TeditIndicConjunctProperty current_incb;
        bool current_zwj_after_pictographic;
        if (!next.valid) break;
        current = tedit_unicode_grapheme_property(next.value);
        current_incb = tedit_unicode_incb_property(next.value);
        if (!tedit_unicode_grapheme_no_break(
                previous, current, previous_zwj_after_pictographic,
                incb_has_consonant, incb_has_linker, current_incb,
                regional_count, next.value)) break;

        current_zwj_after_pictographic =
            current == TEDIT_GCB_ZWJ && pictographic_extend_chain;
        if (tedit_unicode_is_extended_pictographic(next.value)) {
            pictographic_extend_chain = true;
        } else if (current != TEDIT_GCB_EXTEND) {
            pictographic_extend_chain = false;
        }
        if (current_incb == TEDIT_INCB_CONSONANT) {
            incb_has_consonant = true; incb_has_linker = false;
        } else if (current_incb == TEDIT_INCB_LINKER) {
            if (incb_has_consonant) incb_has_linker = true;
        } else if (current_incb != TEDIT_INCB_EXTEND) {
            incb_has_consonant = false; incb_has_linker = false;
        }
        if (current == TEDIT_GCB_REGIONAL_INDICATOR) {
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

size_t tedit_utf8_previous_grapheme(const uint8_t *text, size_t length,
                                     size_t offset) {
    size_t position = 0U;
    if (text == NULL || offset == 0U) return 0U;
    if (offset > length) offset = length;
    while (position < offset) {
        size_t next = tedit_utf8_next_grapheme(text, length, position);
        if (next >= offset || next <= position) return position;
        position = next;
    }
    return position;
}

int tedit_unicode_width(uint32_t value) {
    TeditGraphemeProperty property =
        tedit_unicode_grapheme_property(value);
    if (value == 0U || property == TEDIT_GCB_CR ||
        property == TEDIT_GCB_LF || property == TEDIT_GCB_CONTROL ||
        property == TEDIT_GCB_EXTEND || property == TEDIT_GCB_ZWJ) {
        return 0;
    }
    if (tedit_unicode_range_lookup(
            tedit_unicode_wide_ranges,
            sizeof(tedit_unicode_wide_ranges) /
            sizeof(tedit_unicode_wide_ranges[0]), value) ||
        tedit_unicode_range_lookup(
            tedit_unicode_emoji_presentation_ranges,
            sizeof(tedit_unicode_emoji_presentation_ranges) /
            sizeof(tedit_unicode_emoji_presentation_ranges[0]), value)) {
        return 2;
    }
    return 1;
}

int tedit_utf8_grapheme_width(const uint8_t *text, size_t length) {
    size_t offset = 0U;
    int width = 0;
    bool variation_emoji = false, has_joiner = false;
    bool has_pictographic = false;
    while (offset < length) {
        TeditUtf8Codepoint codepoint =
            tedit_utf8_decode(text + offset, length - offset);
        int current;
        if (!codepoint.valid) return width > 0 ? width : 1;
        current = tedit_unicode_width(codepoint.value);
        if (current > width) width = current;
        if (codepoint.value == 0xfe0fU) variation_emoji = true;
        if (codepoint.value == 0x200dU) has_joiner = true;
        if (tedit_unicode_is_extended_pictographic(codepoint.value)) {
            has_pictographic = true;
        }
        offset += codepoint.length;
    }
    if ((variation_emoji || has_joiner) && has_pictographic && width < 2) {
        width = 2;
    }
    return width > 0 ? width : 1;
}

bool tedit_unicode_is_word(uint32_t value) {
    return tedit_unicode_range_lookup(
        tedit_unicode_xid_continue_ranges,
        sizeof(tedit_unicode_xid_continue_ranges) /
        sizeof(tedit_unicode_xid_continue_ranges[0]), value);
}
