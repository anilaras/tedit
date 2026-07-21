#include "tuicon/buffer.h"

#include <stdlib.h>
#include <string.h>

bool tuicon_buffer_init(TuiconBuffer *buffer, size_t capacity) {
    if (buffer == NULL || capacity == 0U) return false;
    memset(buffer, 0, sizeof(*buffer));
    buffer->data = malloc(capacity);
    if (buffer->data == NULL) return false;
    buffer->capacity = capacity;
    return true;
}

void tuicon_buffer_destroy(TuiconBuffer *buffer) {
    if (buffer == NULL) return;
    free(buffer->data);
    memset(buffer, 0, sizeof(*buffer));
}

size_t tuicon_buffer_write(TuiconBuffer *buffer, const uint8_t *data, size_t length) {
    size_t written = 0U;
    if (buffer == NULL || data == NULL || buffer->data == NULL) return 0U;
    while (written < length && buffer->length < buffer->capacity) {
        size_t index = (buffer->head + buffer->length) % buffer->capacity;
        buffer->data[index] = data[written++];
        buffer->length++;
    }
    buffer->dropped += length - written;
    return written;
}

size_t tuicon_buffer_read(TuiconBuffer *buffer, uint8_t *data, size_t length) {
    size_t read = 0U;
    if (buffer == NULL || data == NULL || buffer->data == NULL) return 0U;
    while (read < length && buffer->length > 0U) {
        data[read++] = buffer->data[buffer->head];
        buffer->head = (buffer->head + 1U) % buffer->capacity;
        buffer->length--;
    }
    return read;
}

size_t tuicon_buffer_peek(const TuiconBuffer *buffer, size_t offset, uint8_t *data, size_t length) {
    size_t copied = 0U;
    if (buffer == NULL || data == NULL || buffer->data == NULL || offset >= buffer->length) return 0U;
    while (copied < length && offset + copied < buffer->length) {
        size_t index = (buffer->head + offset + copied) % buffer->capacity;
        data[copied] = buffer->data[index];
        copied++;
    }
    return copied;
}

void tuicon_buffer_clear(TuiconBuffer *buffer) {
    if (buffer == NULL) return;
    buffer->head = 0U;
    buffer->length = 0U;
}
