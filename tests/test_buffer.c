#include "tuicon/buffer.h"

#include <stdbool.h>
#include <stdint.h>

bool test_buffer(void);

bool test_buffer(void) {
    TuiconBuffer buffer; uint8_t input[] = { 0U, 1U, 2U, 3U, 4U }; uint8_t output[5];
    if (!tuicon_buffer_init(&buffer, 4U)) return false;
    if (tuicon_buffer_write(&buffer, input, 4U) != 4U || tuicon_buffer_write(&buffer, input + 4U, 1U) != 0U || buffer.dropped != 1U) return false;
    if (tuicon_buffer_read(&buffer, output, 2U) != 2U || output[0] != 0U || output[1] != 1U) return false;
    if (tuicon_buffer_write(&buffer, input + 4U, 1U) != 1U || tuicon_buffer_read(&buffer, output, 3U) != 3U || output[0] != 2U || output[2] != 4U) return false;
    tuicon_buffer_destroy(&buffer); return true;
}
