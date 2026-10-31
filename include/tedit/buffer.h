#ifndef TEDIT_BUFFER_H
#define TEDIT_BUFFER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct TeditBuffer {
    uint8_t *data;
    size_t capacity;
    size_t head;
    size_t length;
    size_t dropped;
} TeditBuffer;

/* The caller owns the buffer and must later call tedit_buffer_destroy. */
bool tedit_buffer_init(TeditBuffer *buffer, size_t capacity);
void tedit_buffer_destroy(TeditBuffer *buffer);
size_t tedit_buffer_write(TeditBuffer *buffer, const uint8_t *data, size_t length);
size_t tedit_buffer_read(TeditBuffer *buffer, uint8_t *data, size_t length);
size_t tedit_buffer_peek(const TeditBuffer *buffer, size_t offset, uint8_t *data, size_t length);
void tedit_buffer_clear(TeditBuffer *buffer);

#endif
