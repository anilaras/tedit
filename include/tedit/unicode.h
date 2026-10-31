#ifndef TEDIT_UNICODE_H
#define TEDIT_UNICODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TEDIT_UNICODE_VERSION "17.0.0"

typedef struct TeditUtf8Codepoint {
    uint32_t value;
    size_t length;
    bool valid;
} TeditUtf8Codepoint;

TeditUtf8Codepoint tedit_utf8_decode(const uint8_t *text, size_t length);
bool tedit_utf8_validate(const uint8_t *text, size_t length);
size_t tedit_utf8_encode(uint32_t value, uint8_t output[4]);
size_t tedit_utf8_next_grapheme(const uint8_t *text, size_t length, size_t offset);
size_t tedit_utf8_previous_grapheme(const uint8_t *text, size_t length, size_t offset);
int tedit_unicode_width(uint32_t value);
int tedit_utf8_grapheme_width(const uint8_t *text, size_t length);
bool tedit_unicode_is_word(uint32_t value);

#endif
