#ifndef TUICON_RENDERER_H
#define TUICON_RENDERER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TUICON_ATTR_NONE = 0, TUICON_ATTR_BOLD = 1, TUICON_ATTR_REVERSE = 2, TUICON_ATTR_UNDERLINE = 4,
    TUICON_ATTR_DIM = 8, TUICON_COLOR_DEFAULT = 0, TUICON_COLOR_INDEXED_FLAG = 0x01000000U,
    TUICON_COLOR_RGB_FLAG = 0x02000000U, TUICON_CELL_UTF8_CAPACITY = 64
};
typedef enum TuiconCursorStyle { TUICON_CURSOR_BLOCK, TUICON_CURSOR_UNDERLINE } TuiconCursorStyle;
typedef struct TuiconCell {
    uint32_t glyph;
    uint32_t foreground;
    uint32_t background;
    uint8_t attributes;
    uint8_t utf8[TUICON_CELL_UTF8_CAPACITY];
    uint8_t utf8_length;
    uint8_t display_width;
} TuiconCell;
typedef struct TuiconRenderer {
    TuiconCell *current;
    TuiconCell *previous;
    size_t cell_count;
    int columns;
    int rows;
    bool force_full;
    bool ascii_fallback;
    bool cursor_visible;
    int cursor_x;
    int cursor_y;
    TuiconCursorStyle cursor_style;
} TuiconRenderer;

bool tuicon_renderer_resize(TuiconRenderer *renderer, int columns, int rows);
void tuicon_renderer_destroy(TuiconRenderer *renderer);
void tuicon_renderer_clear(TuiconRenderer *renderer, uint32_t foreground, uint32_t background);
void tuicon_renderer_put(TuiconRenderer *renderer, int x, int y, uint32_t glyph, uint32_t foreground,
                        uint32_t background, uint8_t attributes);
bool tuicon_renderer_put_utf8(TuiconRenderer *renderer, int x, int y,
                              const uint8_t *utf8, size_t length, int display_width,
                              uint32_t foreground, uint32_t background, uint8_t attributes);
void tuicon_renderer_set_cursor(TuiconRenderer *renderer, bool visible, int x, int y,
                                TuiconCursorStyle style);
bool tuicon_renderer_present(TuiconRenderer *renderer, int output_fd);

#endif
