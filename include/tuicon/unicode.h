#ifndef TUICON_UNICODE_H
#define TUICON_UNICODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TUICON_UNICODE_VERSION "17.0.0"

typedef struct TuiconUtf8Codepoint {
    uint32_t value;
    size_t length;
    bool valid;
} TuiconUtf8Codepoint;

TuiconUtf8Codepoint tuicon_utf8_decode(const uint8_t *text, size_t length);
bool tuicon_utf8_validate(const uint8_t *text, size_t length);
size_t tuicon_utf8_encode(uint32_t value, uint8_t output[4]);
size_t tuicon_utf8_next_grapheme(const uint8_t *text, size_t length, size_t offset);
size_t tuicon_utf8_previous_grapheme(const uint8_t *text, size_t length, size_t offset);
int tuicon_unicode_width(uint32_t value);
int tuicon_utf8_grapheme_width(const uint8_t *text, size_t length);
bool tuicon_unicode_is_word(uint32_t value);

#endif
