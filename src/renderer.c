#include "tuicon/renderer.h"
#include "tuicon/util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { TUICON_RENDER_OUTPUT_CAPACITY = 16384 };

static bool tuicon_renderer_append(char *output, size_t *length, size_t capacity, const char *text) {
    size_t text_length = strlen(text);
    if (*length > capacity || text_length > capacity - *length) return false;
    memcpy(output + *length, text, text_length); *length += text_length; return true;
}

static bool tuicon_renderer_append_utf8(char *output, size_t *length, size_t capacity, uint32_t glyph,
                                        bool ascii_fallback) {
    char encoded[4];
    size_t encoded_length;
    if (ascii_fallback && glyph >= 0x2500U && glyph <= 0x257fU) glyph = glyph == 0x2502U ? (uint32_t)'|' : (uint32_t)'-';
    if (glyph <= 0x7fU) { encoded[0] = (char)glyph; encoded_length = 1U; }
    else if (glyph <= 0x7ffU) { encoded[0] = (char)(0xc0U | (glyph >> 6U)); encoded[1] = (char)(0x80U | (glyph & 0x3fU)); encoded_length = 2U; }
    else if (glyph <= 0xffffU) { encoded[0] = (char)(0xe0U | (glyph >> 12U)); encoded[1] = (char)(0x80U | ((glyph >> 6U) & 0x3fU)); encoded[2] = (char)(0x80U | (glyph & 0x3fU)); encoded_length = 3U; }
    else if (glyph <= 0x10ffffU) { encoded[0] = (char)(0xf0U | (glyph >> 18U)); encoded[1] = (char)(0x80U | ((glyph >> 12U) & 0x3fU)); encoded[2] = (char)(0x80U | ((glyph >> 6U) & 0x3fU)); encoded[3] = (char)(0x80U | (glyph & 0x3fU)); encoded_length = 4U; }
    else { encoded[0] = '?'; encoded_length = 1U; }
    if (*length > capacity || encoded_length > capacity - *length) return false;
    memcpy(output + *length, encoded, encoded_length); *length += encoded_length;
    return true;
}

static bool tuicon_renderer_append_cell(char *output, size_t *length, size_t capacity, const TuiconCell *cell,
                                        bool ascii_fallback) {
    char sequence[32];
    int result;
    result = snprintf(sequence, sizeof(sequence), "\033[%u;%u;%um", (unsigned)cell->foreground,
                      (unsigned)cell->background, (unsigned)cell->attributes);
    if (result < 0 || (size_t)result >= sizeof(sequence)) return false;
    return tuicon_renderer_append(output, length, capacity, sequence) &&
           tuicon_renderer_append_utf8(output, length, capacity, cell->glyph, ascii_fallback);
}

bool tuicon_renderer_resize(TuiconRenderer *renderer, int columns, int rows) {
    size_t count, bytes;
    TuiconCell *current, *previous;
    if (renderer == NULL || columns <= 0 || rows <= 0) return false;
    if (!tuicon_size_multiply((size_t)columns, (size_t)rows, &count) || !tuicon_size_multiply(count, sizeof(*current), &bytes)) return false;
    current = calloc(1U, bytes); previous = calloc(1U, bytes);
    if (current == NULL || previous == NULL) { free(current); free(previous); return false; }
    if (renderer->cell_count == 0U) {
        const char *term = getenv("TERM");
        renderer->ascii_fallback = term != NULL && strcmp(term, "dumb") == 0;
    }
    free(renderer->current); free(renderer->previous);
    renderer->current = current; renderer->previous = previous; renderer->cell_count = count;
    renderer->columns = columns; renderer->rows = rows; renderer->force_full = true;
    return true;
}

void tuicon_renderer_destroy(TuiconRenderer *renderer) {
    if (renderer == NULL) return;
    free(renderer->current); free(renderer->previous); memset(renderer, 0, sizeof(*renderer));
}

void tuicon_renderer_clear(TuiconRenderer *renderer, uint8_t foreground, uint8_t background) {
    size_t index;
    if (renderer == NULL || renderer->current == NULL) return;
    for (index = 0U; index < renderer->cell_count; index++) {
        renderer->current[index].glyph = ' '; renderer->current[index].foreground = foreground;
        renderer->current[index].background = background; renderer->current[index].attributes = TUICON_ATTR_NONE;
    }
}

void tuicon_renderer_put(TuiconRenderer *renderer, int x, int y, uint32_t glyph, uint8_t foreground, uint8_t background, uint8_t attributes) {
    size_t index;
    if (renderer == NULL || renderer->current == NULL || x < 0 || y < 0 || x >= renderer->columns || y >= renderer->rows) return;
    index = (size_t)y * (size_t)renderer->columns + (size_t)x;
    renderer->current[index].glyph = glyph; renderer->current[index].foreground = foreground;
    renderer->current[index].background = background; renderer->current[index].attributes = attributes;
}

bool tuicon_renderer_present(TuiconRenderer *renderer, int output_fd) {
    char output[TUICON_RENDER_OUTPUT_CAPACITY];
    size_t length = 0U, index;
    int x = 0, y = 0;
    if (renderer == NULL || renderer->current == NULL) return false;
    if (renderer->force_full && !tuicon_renderer_append(output, &length, sizeof(output), "\033[H")) return false;
    for (index = 0U; index < renderer->cell_count; index++) {
        if (renderer->force_full || memcmp(&renderer->current[index], &renderer->previous[index], sizeof(TuiconCell)) != 0) {
            char cursor[32]; int formatted;
            x = (int)(index % (size_t)renderer->columns); y = (int)(index / (size_t)renderer->columns);
            formatted = snprintf(cursor, sizeof(cursor), "\033[%d;%dH", y + 1, x + 1);
            if (formatted < 0 || (size_t)formatted >= sizeof(cursor) || !tuicon_renderer_append(output, &length, sizeof(output), cursor) ||
                !tuicon_renderer_append_cell(output, &length, sizeof(output), &renderer->current[index],
                                             renderer->ascii_fallback)) return false;
            if (length > sizeof(output) - 80U) {
                size_t offset = 0U;
                while (offset < length) { ssize_t written = write(output_fd, output + offset, length - offset); if (written > 0) offset += (size_t)written; else if (written < 0 && errno == EINTR) continue; else return false; }
                length = 0U;
            }
        }
    }
    if (!tuicon_renderer_append(output, &length, sizeof(output), "\033[0m")) return false;
    while (length > 0U) { ssize_t written = write(output_fd, output, length); if (written > 0) { memmove(output, output + written, length - (size_t)written); length -= (size_t)written; } else if (written < 0 && errno == EINTR) continue; else return false; }
    memcpy(renderer->previous, renderer->current, renderer->cell_count * sizeof(TuiconCell)); renderer->force_full = false;
    return true;
}
