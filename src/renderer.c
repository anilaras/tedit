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

static bool tuicon_renderer_append_color(char *sequence, size_t capacity, size_t *used, uint32_t color,
                                         bool foreground) {
    char value[32];
    unsigned component = foreground ? 38U : 48U;
    int result;
    if (color == TUICON_COLOR_DEFAULT) result = snprintf(value, sizeof(value), ";%u", foreground ? 39U : 49U);
    else if ((color & 0xff000000U) == TUICON_COLOR_INDEXED_FLAG) {
        result = snprintf(value, sizeof(value), ";%u;5;%u", component, (unsigned)(color & 0xffU));
    } else if ((color & 0xff000000U) == TUICON_COLOR_RGB_FLAG) {
        result = snprintf(value, sizeof(value), ";%u;2;%u;%u;%u", component,
                          (unsigned)((color >> 16U) & 0xffU), (unsigned)((color >> 8U) & 0xffU),
                          (unsigned)(color & 0xffU));
    } else result = snprintf(value, sizeof(value), ";%u", (unsigned)color);
    if (result < 0 || (size_t)result >= sizeof(value) || *used > capacity || (size_t)result > capacity - *used) return false;
    memcpy(sequence + *used, value, (size_t)result); *used += (size_t)result;
    return true;
}

static bool tuicon_renderer_append_cell(char *output, size_t *length, size_t capacity, const TuiconCell *cell,
                                        bool ascii_fallback) {
    char sequence[80];
    size_t used = 3U;
    if (cell == NULL) return false;
    sequence[0] = '\033'; sequence[1] = '['; sequence[2] = '0';
    if ((cell->attributes & TUICON_ATTR_BOLD) != 0U) { if (used >= sizeof(sequence) - 2U) return false; sequence[used++] = ';'; sequence[used++] = '1'; }
    if ((cell->attributes & TUICON_ATTR_DIM) != 0U) { if (used >= sizeof(sequence) - 2U) return false; sequence[used++] = ';'; sequence[used++] = '2'; }
    if ((cell->attributes & TUICON_ATTR_UNDERLINE) != 0U) { if (used >= sizeof(sequence) - 2U) return false; sequence[used++] = ';'; sequence[used++] = '4'; }
    if ((cell->attributes & TUICON_ATTR_REVERSE) != 0U) { if (used >= sizeof(sequence) - 2U) return false; sequence[used++] = ';'; sequence[used++] = '7'; }
    if (!tuicon_renderer_append_color(sequence, sizeof(sequence), &used, cell->foreground, true) ||
        !tuicon_renderer_append_color(sequence, sizeof(sequence), &used, cell->background, false) ||
        used >= sizeof(sequence) - 1U) return false;
    sequence[used++] = 'm'; sequence[used] = '\0';
    if (!tuicon_renderer_append(output, length, capacity, sequence)) return false;
    if (cell->utf8_length > 0U) {
        if (*length > capacity || cell->utf8_length > capacity - *length) return false;
        memcpy(output + *length, cell->utf8, cell->utf8_length);
        *length += cell->utf8_length;
        return true;
    }
    return tuicon_renderer_append_utf8(output, length, capacity, cell->glyph, ascii_fallback);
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

void tuicon_renderer_clear(TuiconRenderer *renderer, uint32_t foreground, uint32_t background) {
    size_t index;
    if (renderer == NULL || renderer->current == NULL) return;
    for (index = 0U; index < renderer->cell_count; index++) {
        renderer->current[index].glyph = ' '; renderer->current[index].foreground = foreground;
        renderer->current[index].background = background; renderer->current[index].attributes = TUICON_ATTR_NONE;
        renderer->current[index].utf8_length = 0U; renderer->current[index].display_width = 1U;
    }
}

void tuicon_renderer_put(TuiconRenderer *renderer, int x, int y, uint32_t glyph, uint32_t foreground, uint32_t background, uint8_t attributes) {
    size_t index;
    if (renderer == NULL || renderer->current == NULL || x < 0 || y < 0 || x >= renderer->columns || y >= renderer->rows) return;
    index = (size_t)y * (size_t)renderer->columns + (size_t)x;
    renderer->current[index].glyph = glyph; renderer->current[index].foreground = foreground;
    renderer->current[index].background = background; renderer->current[index].attributes = attributes;
    renderer->current[index].utf8_length = 0U; renderer->current[index].display_width = 1U;
}

bool tuicon_renderer_put_utf8(TuiconRenderer *renderer, int x, int y,
                              const uint8_t *utf8, size_t length, int display_width,
                              uint32_t foreground, uint32_t background, uint8_t attributes) {
    TuiconCell *cell;
    size_t index;
    int continuation;
    if (renderer == NULL || renderer->current == NULL || utf8 == NULL || length == 0U ||
        length > TUICON_CELL_UTF8_CAPACITY || display_width < 1 || display_width > 2 ||
        x < 0 || y < 0 || x >= renderer->columns || y >= renderer->rows ||
        x + display_width > renderer->columns) return false;
    index = (size_t)y * (size_t)renderer->columns + (size_t)x;
    cell = &renderer->current[index];
    memset(cell, 0, sizeof(*cell));
    memcpy(cell->utf8, utf8, length); cell->utf8_length = (uint8_t)length;
    cell->display_width = (uint8_t)display_width; cell->glyph = 0xfffdU;
    cell->foreground = foreground; cell->background = background; cell->attributes = attributes;
    for (continuation = 1; continuation < display_width; continuation++) {
        TuiconCell *next = &renderer->current[index + (size_t)continuation];
        memset(next, 0, sizeof(*next));
        next->foreground = foreground; next->background = background;
        next->attributes = attributes; next->display_width = 0U;
    }
    return true;
}

void tuicon_renderer_set_cursor(TuiconRenderer *renderer, bool visible, int x, int y,
                                TuiconCursorStyle style) {
    TuiconCell *cell;
    size_t index;
    if (renderer == NULL) return;
    renderer->cursor_visible = visible && x >= 0 && y >= 0 && x < renderer->columns && y < renderer->rows;
    if (renderer->cursor_visible) {
        renderer->cursor_x = x;
        renderer->cursor_y = y;
        index = (size_t)y * (size_t)renderer->columns + (size_t)x;
        cell = &renderer->current[index];
        if (style == TUICON_CURSOR_UNDERLINE) {
            if (cell->glyph == 0U) cell->glyph = ' ';
            cell->attributes |= TUICON_ATTR_UNDERLINE;
        } else {
            if (cell->glyph == 0U || cell->glyph == ' ' ||
                (cell->utf8_length == 1U &&
                 cell->utf8[0] == (uint8_t)' ')) {
                cell->utf8_length = 0U;
                cell->display_width = 1U;
                cell->glyph = 0x2588U;
                cell->foreground = 97U;
            } else {
                cell->attributes ^= TUICON_ATTR_REVERSE;
            }
        }
    }
    renderer->cursor_style = style == TUICON_CURSOR_UNDERLINE ? TUICON_CURSOR_UNDERLINE : TUICON_CURSOR_BLOCK;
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
            if (formatted < 0 || (size_t)formatted >= sizeof(cursor) || !tuicon_renderer_append(output, &length, sizeof(output), cursor)) return false;
            if (renderer->current[index].glyph != 0U && !tuicon_renderer_append_cell(output, &length, sizeof(output),
                                                                                       &renderer->current[index],
                                                                                       renderer->ascii_fallback)) return false;
            if (length > sizeof(output) - 80U) {
                size_t offset = 0U;
                while (offset < length) { ssize_t written = write(output_fd, output + offset, length - offset); if (written > 0) offset += (size_t)written; else if (written < 0 && errno == EINTR) continue; else return false; }
                length = 0U;
            }
        }
    }
    if (!tuicon_renderer_append(output, &length, sizeof(output), "\033[0m\033[?25l")) return false;
    while (length > 0U) { ssize_t written = write(output_fd, output, length); if (written > 0) { memmove(output, output + written, length - (size_t)written); length -= (size_t)written; } else if (written < 0 && errno == EINTR) continue; else return false; }
    memcpy(renderer->previous, renderer->current, renderer->cell_count * sizeof(TuiconCell)); renderer->force_full = false;
    return true;
}
