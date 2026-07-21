#ifndef TUICON_RENDERER_H
#define TUICON_RENDERER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { TUICON_ATTR_NONE = 0, TUICON_ATTR_BOLD = 1, TUICON_ATTR_REVERSE = 2 };
typedef struct TuiconCell { uint32_t glyph; uint8_t foreground; uint8_t background; uint8_t attributes; } TuiconCell;
typedef struct TuiconRenderer {
    TuiconCell *current;
    TuiconCell *previous;
    size_t cell_count;
    int columns;
    int rows;
    bool force_full;
    bool ascii_fallback;
} TuiconRenderer;

bool tuicon_renderer_resize(TuiconRenderer *renderer, int columns, int rows);
void tuicon_renderer_destroy(TuiconRenderer *renderer);
void tuicon_renderer_clear(TuiconRenderer *renderer, uint8_t foreground, uint8_t background);
void tuicon_renderer_put(TuiconRenderer *renderer, int x, int y, uint32_t glyph, uint8_t foreground,
                        uint8_t background, uint8_t attributes);
bool tuicon_renderer_present(TuiconRenderer *renderer, int output_fd);

#endif
