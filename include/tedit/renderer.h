#ifndef TEDIT_RENDERER_H
#define TEDIT_RENDERER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TEDIT_ATTR_NONE = 0, TEDIT_ATTR_BOLD = 1, TEDIT_ATTR_REVERSE = 2, TEDIT_ATTR_UNDERLINE = 4,
    TEDIT_ATTR_DIM = 8, TEDIT_COLOR_DEFAULT = 0, TEDIT_COLOR_INDEXED_FLAG = 0x01000000U,
    TEDIT_COLOR_RGB_FLAG = 0x02000000U, TEDIT_CELL_UTF8_CAPACITY = 64
};
typedef enum TeditCursorStyle { TEDIT_CURSOR_BLOCK, TEDIT_CURSOR_UNDERLINE } TeditCursorStyle;
typedef struct TeditCell {
    uint32_t glyph;
    uint32_t foreground;
    uint32_t background;
    uint8_t attributes;
    uint8_t utf8[TEDIT_CELL_UTF8_CAPACITY];
    uint8_t utf8_length;
    uint8_t display_width;
} TeditCell;
typedef struct TeditRenderer {
    TeditCell *current;
    TeditCell *previous;
    size_t cell_count;
    int columns;
    int rows;
    bool force_full;
    bool ascii_fallback;
    bool cursor_visible;
    int cursor_x;
    int cursor_y;
    TeditCursorStyle cursor_style;
} TeditRenderer;

bool tedit_renderer_resize(TeditRenderer *renderer, int columns, int rows);
void tedit_renderer_destroy(TeditRenderer *renderer);
void tedit_renderer_clear(TeditRenderer *renderer, uint32_t foreground, uint32_t background);
void tedit_renderer_put(TeditRenderer *renderer, int x, int y, uint32_t glyph, uint32_t foreground,
                        uint32_t background, uint8_t attributes);
bool tedit_renderer_put_utf8(TeditRenderer *renderer, int x, int y,
                              const uint8_t *utf8, size_t length, int display_width,
                              uint32_t foreground, uint32_t background, uint8_t attributes);
void tedit_renderer_set_cursor(TeditRenderer *renderer, bool visible, int x, int y,
                                TeditCursorStyle style);
bool tedit_renderer_present(TeditRenderer *renderer, int output_fd);

#endif
