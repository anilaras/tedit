#ifndef TUICON_BUFFER_H
#define TUICON_BUFFER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct TuiconBuffer {
    uint8_t *data;
    size_t capacity;
    size_t head;
    size_t length;
    size_t dropped;
} TuiconBuffer;

/* The caller owns the buffer and must later call tuicon_buffer_destroy. */
bool tuicon_buffer_init(TuiconBuffer *buffer, size_t capacity);
void tuicon_buffer_destroy(TuiconBuffer *buffer);
size_t tuicon_buffer_write(TuiconBuffer *buffer, const uint8_t *data, size_t length);
size_t tuicon_buffer_read(TuiconBuffer *buffer, uint8_t *data, size_t length);
size_t tuicon_buffer_peek(const TuiconBuffer *buffer, size_t offset, uint8_t *data, size_t length);
void tuicon_buffer_clear(TuiconBuffer *buffer);

#endif
