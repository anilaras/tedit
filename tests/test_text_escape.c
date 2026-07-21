#include "tuicon/buffer.h"

#include <stdbool.h>
#include <stdint.h>

bool test_text_escape(void);

bool test_text_escape(void) {
    TuiconBuffer buffer; uint8_t bytes[] = { 0U, 0x1bU, 0xffU, '\r', '\n' }; uint8_t copy[5];
    if (!tuicon_buffer_init(&buffer, 8U)) return false;
    if (tuicon_buffer_write(&buffer, bytes, sizeof(bytes)) != sizeof(bytes) || tuicon_buffer_peek(&buffer, 0U, copy, sizeof(copy)) != sizeof(copy)) return false;
    tuicon_buffer_destroy(&buffer);
    return copy[0] == 0U && copy[1] == 0x1bU && copy[2] == 0xffU;
}
