#ifndef TEDIT_TERMINAL_EMULATOR_H
#define TEDIT_TERMINAL_EMULATOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TEDIT_VT_ATTR_NONE = 0,
    TEDIT_VT_ATTR_BOLD = 1,
    TEDIT_VT_ATTR_REVERSE = 2,
    TEDIT_VT_ATTR_UNDERLINE = 4,
    TEDIT_VT_ATTR_DIM = 8,
    TEDIT_VT_COLOR_DEFAULT = 0,
    TEDIT_VT_COLOR_INDEXED_FLAG = 0x01000000U,
    TEDIT_VT_COLOR_RGB_FLAG = 0x02000000U,
    TEDIT_VT_MAX_PARAMS = 16,
    TEDIT_VT_SEQUENCE_CAPACITY = 128,
    TEDIT_VT_MAX_CELLS = 1000000,
    TEDIT_VT_HISTORY_CELLS = 262144,
    TEDIT_VT_HISTORY_ROWS = 4096
};

typedef enum TeditVtParserState {
    TEDIT_VT_GROUND,
    TEDIT_VT_ESCAPE,
    TEDIT_VT_ESCAPE_INTERMEDIATE,
    TEDIT_VT_CSI,
    TEDIT_VT_STRING,
    TEDIT_VT_STRING_ESCAPE
} TeditVtParserState;

typedef struct TeditVtCell {
    uint32_t glyph;
    uint32_t foreground;
    uint32_t background;
    uint8_t attributes;
} TeditVtCell;

typedef struct TeditTerminalEmulator {
    TeditVtCell *cells;
    TeditVtCell *primary_cells;
    TeditVtCell *alternate_cells;
    size_t cell_count;
    TeditVtCell *history;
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
    TeditVtParserState parser_state;
    uint32_t utf8_value;
    unsigned utf8_remaining;
    unsigned utf8_minimum;
    int params[TEDIT_VT_MAX_PARAMS];
    size_t param_count;
    bool private_mode;
    bool csi_intermediate;
    bool csi_ignore;
    bool autowrap;
    bool pending_wrap;
    bool origin_mode;
    bool insert_mode;
    bool application_cursor_keys;
    bool application_keypad;
    bool bracketed_paste;
    bool alternate_screen;
    bool dirty;
} TeditTerminalEmulator;

bool tedit_terminal_emulator_init(TeditTerminalEmulator *emulator, int columns, int rows);
void tedit_terminal_emulator_destroy(TeditTerminalEmulator *emulator);
bool tedit_terminal_emulator_resize(TeditTerminalEmulator *emulator, int columns, int rows);
void tedit_terminal_emulator_reset(TeditTerminalEmulator *emulator);
void tedit_terminal_emulator_feed(TeditTerminalEmulator *emulator, const uint8_t *data, size_t length);
const TeditVtCell *tedit_terminal_emulator_cell(const TeditTerminalEmulator *emulator, int x, int y);
bool tedit_terminal_emulator_take_dirty(TeditTerminalEmulator *emulator);

/* Offsets are rendered rows. A paused viewport is anchored until eviction. */
void tedit_terminal_emulator_scroll(TeditTerminalEmulator *emulator, size_t offset);
const TeditVtCell *tedit_terminal_emulator_view_cell(
    const TeditTerminalEmulator *emulator, int x, int y);

#endif
