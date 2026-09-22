#ifndef TUICON_TERMINAL_EMULATOR_H
#define TUICON_TERMINAL_EMULATOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TUICON_VT_ATTR_NONE = 0,
    TUICON_VT_ATTR_BOLD = 1,
    TUICON_VT_ATTR_REVERSE = 2,
    TUICON_VT_ATTR_UNDERLINE = 4,
    TUICON_VT_ATTR_DIM = 8,
    TUICON_VT_COLOR_DEFAULT = 0,
    TUICON_VT_COLOR_INDEXED_FLAG = 0x01000000U,
    TUICON_VT_COLOR_RGB_FLAG = 0x02000000U,
    TUICON_VT_MAX_PARAMS = 16,
    TUICON_VT_SEQUENCE_CAPACITY = 128,
    TUICON_VT_MAX_CELLS = 1000000,
    TUICON_VT_HISTORY_CELLS = 262144,
    TUICON_VT_HISTORY_ROWS = 4096
};

typedef enum TuiconVtParserState {
    TUICON_VT_GROUND,
    TUICON_VT_ESCAPE,
    TUICON_VT_CSI,
    TUICON_VT_STRING,
    TUICON_VT_STRING_ESCAPE
} TuiconVtParserState;

typedef struct TuiconVtCell {
    uint32_t glyph;
    uint32_t foreground;
    uint32_t background;
    uint8_t attributes;
} TuiconVtCell;

typedef struct TuiconTerminalEmulator {
    TuiconVtCell *cells;
    TuiconVtCell *primary_cells;
    TuiconVtCell *alternate_cells;
    size_t cell_count;
    TuiconVtCell *history;
    size_t history_capacity;
    size_t history_length;
    size_t history_head;
    size_t view_offset;
    bool follow;
    int columns;
    int rows;
    int cursor_x;
    int cursor_y;
    int saved_cursor_x;
    int saved_cursor_y;
    int primary_cursor_x;
    int primary_cursor_y;
    int scroll_top;
    int scroll_bottom;
    uint32_t foreground;
    uint32_t background;
    uint8_t attributes;
    TuiconVtParserState parser_state;
    uint32_t utf8_value;
    unsigned utf8_remaining;
    unsigned utf8_minimum;
    int params[TUICON_VT_MAX_PARAMS];
    size_t param_count;
    bool private_mode;
    bool autowrap;
    bool pending_wrap;
    bool origin_mode;
    bool insert_mode;
    bool application_cursor_keys;
    bool application_keypad;
    bool bracketed_paste;
    bool alternate_screen;
    bool dirty;
} TuiconTerminalEmulator;

bool tuicon_terminal_emulator_init(TuiconTerminalEmulator *emulator, int columns, int rows);
void tuicon_terminal_emulator_destroy(TuiconTerminalEmulator *emulator);
bool tuicon_terminal_emulator_resize(TuiconTerminalEmulator *emulator, int columns, int rows);
void tuicon_terminal_emulator_reset(TuiconTerminalEmulator *emulator);
void tuicon_terminal_emulator_feed(TuiconTerminalEmulator *emulator, const uint8_t *data, size_t length);
const TuiconVtCell *tuicon_terminal_emulator_cell(const TuiconTerminalEmulator *emulator, int x, int y);
bool tuicon_terminal_emulator_take_dirty(TuiconTerminalEmulator *emulator);

/* Offsets are rendered rows. A paused viewport is anchored until eviction. */
void tuicon_terminal_emulator_scroll(TuiconTerminalEmulator *emulator, size_t offset);
const TuiconVtCell *tuicon_terminal_emulator_view_cell(
    const TuiconTerminalEmulator *emulator, int x, int y);

#endif
