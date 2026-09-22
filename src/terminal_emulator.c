#include "tuicon/terminal_emulator.h"
#include "tuicon/util.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static TuiconVtCell tuicon_vt_blank_cell(const TuiconTerminalEmulator *emulator) {
    return (TuiconVtCell){ .glyph = ' ', .foreground = emulator->foreground,
                           .background = emulator->background, .attributes = emulator->attributes };
}

static size_t tuicon_vt_index(const TuiconTerminalEmulator *emulator, int x, int y) {
    return (size_t)y * (size_t)emulator->columns + (size_t)x;
}

static void tuicon_vt_fill(TuiconTerminalEmulator *emulator, int left, int top, int right, int bottom) {
    TuiconVtCell blank;
    int x, y;
    if (emulator == NULL || left < 0 || top < 0 || right > emulator->columns || bottom > emulator->rows ||
        left >= right || top >= bottom) return;
    blank = tuicon_vt_blank_cell(emulator);
    for (y = top; y < bottom; y++) {
        for (x = left; x < right; x++) emulator->cells[tuicon_vt_index(emulator, x, y)] = blank;
    }
    emulator->dirty = true;
}

static void tuicon_vt_remember_row(TuiconTerminalEmulator *emulator, int row) {
    size_t slot;
    if (emulator->history_capacity == 0U) return;
    if (emulator->history_length < emulator->history_capacity) {
        slot = (emulator->history_head + emulator->history_length++) % emulator->history_capacity;
    } else {
        slot = emulator->history_head;
        emulator->history_head = (slot + 1U) % emulator->history_capacity;
    }
    memcpy(emulator->history + slot * (size_t)emulator->columns,
           emulator->cells + (size_t)row * (size_t)emulator->columns,
           (size_t)emulator->columns * sizeof(*emulator->cells));
    if (!emulator->follow && emulator->view_offset < emulator->history_length) {
        emulator->view_offset++;
    }
}

static void tuicon_vt_scroll_up(TuiconTerminalEmulator *emulator, unsigned lines) {
    size_t width, count;
    int y;
    if (emulator == NULL || lines == 0U || emulator->scroll_top > emulator->scroll_bottom) return;
    if (lines > (unsigned)(emulator->scroll_bottom - emulator->scroll_top + 1)) {
        lines = (unsigned)(emulator->scroll_bottom - emulator->scroll_top + 1);
    }
    width = (size_t)emulator->columns;
    count = (size_t)(emulator->scroll_bottom - emulator->scroll_top + 1) * width;
    if (!emulator->alternate_screen && emulator->scroll_top == 0 &&
        emulator->scroll_bottom == emulator->rows - 1) {
        for (y = 0; y < (int)lines; y++) tuicon_vt_remember_row(emulator, y);
    }
    memmove(emulator->cells + tuicon_vt_index(emulator, 0, emulator->scroll_top),
            emulator->cells + tuicon_vt_index(emulator, 0, emulator->scroll_top + (int)lines),
            (count - (size_t)lines * width) * sizeof(*emulator->cells));
    for (y = emulator->scroll_bottom - (int)lines + 1; y <= emulator->scroll_bottom; y++) {
        tuicon_vt_fill(emulator, 0, y, emulator->columns, y + 1);
    }
    emulator->dirty = true;
}

static void tuicon_vt_scroll_down(TuiconTerminalEmulator *emulator, unsigned lines) {
    size_t width, count;
    int y;
    if (emulator == NULL || lines == 0U || emulator->scroll_top > emulator->scroll_bottom) return;
    if (lines > (unsigned)(emulator->scroll_bottom - emulator->scroll_top + 1)) {
        lines = (unsigned)(emulator->scroll_bottom - emulator->scroll_top + 1);
    }
    width = (size_t)emulator->columns;
    count = (size_t)(emulator->scroll_bottom - emulator->scroll_top + 1) * width;
    memmove(emulator->cells + tuicon_vt_index(emulator, 0, emulator->scroll_top + (int)lines),
            emulator->cells + tuicon_vt_index(emulator, 0, emulator->scroll_top),
            (count - (size_t)lines * width) * sizeof(*emulator->cells));
    for (y = emulator->scroll_top; y < emulator->scroll_top + (int)lines; y++) {
        tuicon_vt_fill(emulator, 0, y, emulator->columns, y + 1);
    }
    emulator->dirty = true;
}

static void tuicon_vt_line_feed(TuiconTerminalEmulator *emulator) {
    if (emulator == NULL) return;
    emulator->pending_wrap = false;
    if (emulator->cursor_y == emulator->scroll_bottom) tuicon_vt_scroll_up(emulator, 1U);
    else if (emulator->cursor_y < emulator->rows - 1) emulator->cursor_y++;
    emulator->dirty = true;
}

static void tuicon_vt_reverse_index(TuiconTerminalEmulator *emulator) {
    if (emulator == NULL) return;
    emulator->pending_wrap = false;
    if (emulator->cursor_y == emulator->scroll_top) tuicon_vt_scroll_down(emulator, 1U);
    else if (emulator->cursor_y > 0) emulator->cursor_y--;
    emulator->dirty = true;
}

static void tuicon_vt_cursor_home(TuiconTerminalEmulator *emulator) {
    emulator->cursor_x = 0;
    emulator->cursor_y = emulator->origin_mode ? emulator->scroll_top : 0;
    emulator->pending_wrap = false;
}

static unsigned tuicon_vt_param(const TuiconTerminalEmulator *emulator, size_t index, unsigned fallback) {
    int value;
    if (emulator == NULL || index >= emulator->param_count) return fallback;
    value = emulator->params[index];
    return value <= 0 ? fallback : (unsigned)value;
}

static unsigned tuicon_vt_param_zero(const TuiconTerminalEmulator *emulator, size_t index) {
    if (emulator == NULL || index >= emulator->param_count || emulator->params[index] < 0) return 0U;
    return (unsigned)emulator->params[index];
}

static void tuicon_vt_csi_reset(TuiconTerminalEmulator *emulator) {
    size_t index;
    emulator->param_count = 1U;
    emulator->private_mode = false;
    for (index = 0U; index < TUICON_VT_MAX_PARAMS; index++) emulator->params[index] = -1;
}

static void tuicon_vt_insert_cells(TuiconTerminalEmulator *emulator, unsigned count) {
    size_t start, move;
    int available;
    if (emulator == NULL || emulator->cursor_x >= emulator->columns) return;
    available = emulator->columns - emulator->cursor_x;
    if (count > (unsigned)available) count = (unsigned)available;
    if (count == 0U) return;
    start = tuicon_vt_index(emulator, emulator->cursor_x, emulator->cursor_y);
    move = (size_t)available - (size_t)count;
    memmove(emulator->cells + start + count, emulator->cells + start, move * sizeof(*emulator->cells));
    tuicon_vt_fill(emulator, emulator->cursor_x, emulator->cursor_y, emulator->cursor_x + (int)count,
                   emulator->cursor_y + 1);
}

static void tuicon_vt_delete_cells(TuiconTerminalEmulator *emulator, unsigned count) {
    size_t start, move;
    int available;
    if (emulator == NULL || emulator->cursor_x >= emulator->columns) return;
    available = emulator->columns - emulator->cursor_x;
    if (count > (unsigned)available) count = (unsigned)available;
    if (count == 0U) return;
    start = tuicon_vt_index(emulator, emulator->cursor_x, emulator->cursor_y);
    move = (size_t)available - (size_t)count;
    memmove(emulator->cells + start, emulator->cells + start + count, move * sizeof(*emulator->cells));
    tuicon_vt_fill(emulator, emulator->columns - (int)count, emulator->cursor_y, emulator->columns,
                   emulator->cursor_y + 1);
}

static void tuicon_vt_insert_lines(TuiconTerminalEmulator *emulator, unsigned count) {
    int old_top, old_bottom;
    if (emulator == NULL || emulator->cursor_y < emulator->scroll_top || emulator->cursor_y > emulator->scroll_bottom) return;
    old_top = emulator->scroll_top; old_bottom = emulator->scroll_bottom;
    emulator->scroll_top = emulator->cursor_y;
    tuicon_vt_scroll_down(emulator, count);
    emulator->scroll_top = old_top;
    emulator->scroll_bottom = old_bottom;
}

static void tuicon_vt_delete_lines(TuiconTerminalEmulator *emulator, unsigned count) {
    int old_top, old_bottom;
    if (emulator == NULL || emulator->cursor_y < emulator->scroll_top || emulator->cursor_y > emulator->scroll_bottom) return;
    old_top = emulator->scroll_top; old_bottom = emulator->scroll_bottom;
    emulator->scroll_top = emulator->cursor_y;
    tuicon_vt_scroll_up(emulator, count);
    emulator->scroll_top = old_top;
    emulator->scroll_bottom = old_bottom;
}

static uint32_t tuicon_vt_indexed_color(unsigned value) {
    return TUICON_VT_COLOR_INDEXED_FLAG | (value & 0xffU);
}

static uint32_t tuicon_vt_rgb_color(unsigned red, unsigned green, unsigned blue) {
    return TUICON_VT_COLOR_RGB_FLAG | ((red & 0xffU) << 16U) | ((green & 0xffU) << 8U) | (blue & 0xffU);
}

static void tuicon_vt_sgr(TuiconTerminalEmulator *emulator) {
    size_t index;
    if (emulator->param_count == 0U) {
        tuicon_terminal_emulator_reset(emulator);
        return;
    }
    for (index = 0U; index < emulator->param_count; index++) {
        unsigned value = tuicon_vt_param_zero(emulator, index);
        if (value == 0U) {
            emulator->foreground = TUICON_VT_COLOR_DEFAULT;
            emulator->background = TUICON_VT_COLOR_DEFAULT;
            emulator->attributes = TUICON_VT_ATTR_NONE;
        } else if (value == 1U) emulator->attributes |= TUICON_VT_ATTR_BOLD;
        else if (value == 2U) emulator->attributes |= TUICON_VT_ATTR_DIM;
        else if (value == 4U) emulator->attributes |= TUICON_VT_ATTR_UNDERLINE;
        else if (value == 7U) emulator->attributes |= TUICON_VT_ATTR_REVERSE;
        else if (value == 22U) emulator->attributes &= (uint8_t)~(TUICON_VT_ATTR_BOLD | TUICON_VT_ATTR_DIM);
        else if (value == 24U) emulator->attributes &= (uint8_t)~TUICON_VT_ATTR_UNDERLINE;
        else if (value == 27U) emulator->attributes &= (uint8_t)~TUICON_VT_ATTR_REVERSE;
        else if (value >= 30U && value <= 37U) emulator->foreground = tuicon_vt_indexed_color(value - 30U);
        else if (value == 39U) emulator->foreground = TUICON_VT_COLOR_DEFAULT;
        else if (value >= 40U && value <= 47U) emulator->background = tuicon_vt_indexed_color(value - 40U);
        else if (value == 49U) emulator->background = TUICON_VT_COLOR_DEFAULT;
        else if (value >= 90U && value <= 97U) emulator->foreground = tuicon_vt_indexed_color(value - 90U + 8U);
        else if (value >= 100U && value <= 107U) emulator->background = tuicon_vt_indexed_color(value - 100U + 8U);
        else if ((value == 38U || value == 48U) && index + 1U < emulator->param_count) {
            bool foreground = value == 38U;
            unsigned mode = tuicon_vt_param_zero(emulator, ++index);
            uint32_t color;
            if (mode == 5U && index + 1U < emulator->param_count) {
                color = tuicon_vt_indexed_color(tuicon_vt_param_zero(emulator, ++index));
            } else if (mode == 2U && index + 3U < emulator->param_count) {
                unsigned red = tuicon_vt_param_zero(emulator, ++index);
                unsigned green = tuicon_vt_param_zero(emulator, ++index);
                unsigned blue = tuicon_vt_param_zero(emulator, ++index);
                color = tuicon_vt_rgb_color(red, green, blue);
            } else continue;
            if (foreground) emulator->foreground = color;
            else emulator->background = color;
        }
    }
}

static void tuicon_vt_set_mode(TuiconTerminalEmulator *emulator, bool enabled) {
    size_t index;
    for (index = 0U; index < emulator->param_count; index++) {
        unsigned mode = tuicon_vt_param_zero(emulator, index);
        if (emulator->private_mode) {
            if (mode == 1U) emulator->application_cursor_keys = enabled;
            else if (mode == 6U) { emulator->origin_mode = enabled; tuicon_vt_cursor_home(emulator); }
            else if (mode == 7U) emulator->autowrap = enabled;
            else if (mode == 2004U) emulator->bracketed_paste = enabled;
            else if (mode == 47U || mode == 1047U || mode == 1049U) {
                if (enabled && !emulator->alternate_screen) {
                    if (mode == 1049U) {
                        emulator->primary_cursor_x = emulator->cursor_x;
                        emulator->primary_cursor_y = emulator->cursor_y;
                    }
                    emulator->cells = emulator->alternate_cells;
                    emulator->alternate_screen = true;
                    emulator->cursor_x = 0;
                    emulator->cursor_y = 0;
                    emulator->pending_wrap = false;
                    tuicon_vt_fill(emulator, 0, 0, emulator->columns, emulator->rows);
                } else if (!enabled && emulator->alternate_screen) {
                    emulator->cells = emulator->primary_cells;
                    emulator->alternate_screen = false;
                    if (mode == 1049U) {
                        emulator->cursor_x = emulator->primary_cursor_x;
                        emulator->cursor_y = emulator->primary_cursor_y;
                    }
                    emulator->pending_wrap = false;
                }
            }
        } else if (mode == 4U) emulator->insert_mode = enabled;
    }
}

static void tuicon_vt_csi(TuiconTerminalEmulator *emulator, uint8_t final) {
    unsigned count = tuicon_vt_param(emulator, 0U, 1U);
    int row, column;
    if (emulator == NULL) return;
    switch (final) {
    case 'A': emulator->cursor_y -= (int)count; if (emulator->cursor_y < (emulator->origin_mode ? emulator->scroll_top : 0)) emulator->cursor_y = emulator->origin_mode ? emulator->scroll_top : 0; break;
    case 'B': emulator->cursor_y += (int)count; if (emulator->cursor_y > (emulator->origin_mode ? emulator->scroll_bottom : emulator->rows - 1)) emulator->cursor_y = emulator->origin_mode ? emulator->scroll_bottom : emulator->rows - 1; break;
    case 'C': emulator->cursor_x += (int)count; if (emulator->cursor_x >= emulator->columns) emulator->cursor_x = emulator->columns - 1; break;
    case 'D': emulator->cursor_x -= (int)count; if (emulator->cursor_x < 0) emulator->cursor_x = 0; break;
    case 'E': emulator->cursor_y += (int)count; if (emulator->cursor_y >= emulator->rows) emulator->cursor_y = emulator->rows - 1; emulator->cursor_x = 0; break;
    case 'F': emulator->cursor_y -= (int)count; if (emulator->cursor_y < 0) emulator->cursor_y = 0; emulator->cursor_x = 0; break;
    case 'G': emulator->cursor_x = (int)count - 1; if (emulator->cursor_x >= emulator->columns) emulator->cursor_x = emulator->columns - 1; break;
    case 'H': case 'f':
        row = (int)tuicon_vt_param(emulator, 0U, 1U) - 1;
        column = (int)tuicon_vt_param(emulator, 1U, 1U) - 1;
        if (emulator->origin_mode) row += emulator->scroll_top;
        if (row < 0) row = 0;
        if (row >= emulator->rows) row = emulator->rows - 1;
        if (column < 0) column = 0;
        if (column >= emulator->columns) column = emulator->columns - 1;
        emulator->cursor_y = row; emulator->cursor_x = column; break;
    case 'd': emulator->cursor_y = (int)count - 1; if (emulator->cursor_y >= emulator->rows) emulator->cursor_y = emulator->rows - 1; break;
    case 'J':
        if (tuicon_vt_param_zero(emulator, 0U) == 0U) tuicon_vt_fill(emulator, emulator->cursor_x, emulator->cursor_y, emulator->columns, emulator->cursor_y + 1), tuicon_vt_fill(emulator, 0, emulator->cursor_y + 1, emulator->columns, emulator->rows);
        else if (tuicon_vt_param_zero(emulator, 0U) == 1U) tuicon_vt_fill(emulator, 0, 0, emulator->columns, emulator->cursor_y), tuicon_vt_fill(emulator, 0, emulator->cursor_y, emulator->cursor_x + 1, emulator->cursor_y + 1);
        else tuicon_vt_fill(emulator, 0, 0, emulator->columns, emulator->rows);
        break;
    case 'K':
        if (tuicon_vt_param_zero(emulator, 0U) == 0U) tuicon_vt_fill(emulator, emulator->cursor_x, emulator->cursor_y, emulator->columns, emulator->cursor_y + 1);
        else if (tuicon_vt_param_zero(emulator, 0U) == 1U) tuicon_vt_fill(emulator, 0, emulator->cursor_y, emulator->cursor_x + 1, emulator->cursor_y + 1);
        else tuicon_vt_fill(emulator, 0, emulator->cursor_y, emulator->columns, emulator->cursor_y + 1);
        break;
    case 'X': tuicon_vt_fill(emulator, emulator->cursor_x, emulator->cursor_y, emulator->cursor_x + (int)count > emulator->columns ? emulator->columns : emulator->cursor_x + (int)count, emulator->cursor_y + 1); break;
    case '@': tuicon_vt_insert_cells(emulator, count); break;
    case 'P': tuicon_vt_delete_cells(emulator, count); break;
    case 'L': tuicon_vt_insert_lines(emulator, count); break;
    case 'M': tuicon_vt_delete_lines(emulator, count); break;
    case 'S': tuicon_vt_scroll_up(emulator, count); break;
    case 'T': tuicon_vt_scroll_down(emulator, count); break;
    case 'm': tuicon_vt_sgr(emulator); break;
    case 'r':
        row = (int)tuicon_vt_param(emulator, 0U, 1U) - 1;
        column = (int)tuicon_vt_param(emulator, 1U, (unsigned)emulator->rows) - 1;
        if (row >= 0 && column >= row && column < emulator->rows) { emulator->scroll_top = row; emulator->scroll_bottom = column; tuicon_vt_cursor_home(emulator); }
        break;
    case 's': emulator->saved_cursor_x = emulator->cursor_x; emulator->saved_cursor_y = emulator->cursor_y; break;
    case 'u': emulator->cursor_x = emulator->saved_cursor_x; emulator->cursor_y = emulator->saved_cursor_y; break;
    case 'h': tuicon_vt_set_mode(emulator, true); break;
    case 'l': tuicon_vt_set_mode(emulator, false); break;
    default: break;
    }
    emulator->pending_wrap = false;
    emulator->dirty = true;
}

static void tuicon_vt_put(TuiconTerminalEmulator *emulator, uint32_t glyph) {
    TuiconVtCell cell;
    if (emulator == NULL || emulator->columns <= 0 || emulator->rows <= 0) return;
    if (emulator->pending_wrap) { emulator->cursor_x = 0; tuicon_vt_line_feed(emulator); }
    if (emulator->insert_mode) tuicon_vt_insert_cells(emulator, 1U);
    cell = tuicon_vt_blank_cell(emulator); cell.glyph = glyph;
    emulator->cells[tuicon_vt_index(emulator, emulator->cursor_x, emulator->cursor_y)] = cell;
    if (emulator->cursor_x == emulator->columns - 1) emulator->pending_wrap = emulator->autowrap;
    else emulator->cursor_x++;
    emulator->dirty = true;
}

static void tuicon_vt_control(TuiconTerminalEmulator *emulator, uint8_t byte) {
    switch (byte) {
    case '\a': break;
    case '\b': if (emulator->cursor_x > 0) emulator->cursor_x--; emulator->pending_wrap = false; break;
    case '\t': emulator->cursor_x = ((emulator->cursor_x / 8) + 1) * 8; if (emulator->cursor_x >= emulator->columns) emulator->cursor_x = emulator->columns - 1; emulator->pending_wrap = false; break;
    case '\n': case '\v': case '\f': tuicon_vt_line_feed(emulator); break;
    case '\r': emulator->cursor_x = 0; emulator->pending_wrap = false; break;
    default: break;
    }
    emulator->dirty = true;
}

static void tuicon_vt_escape(TuiconTerminalEmulator *emulator, uint8_t byte) {
    switch (byte) {
    case '[': tuicon_vt_csi_reset(emulator); emulator->parser_state = TUICON_VT_CSI; return;
    case ']': case 'P': case '^': case '_': emulator->parser_state = TUICON_VT_STRING; return;
    case 'D': tuicon_vt_line_feed(emulator); break;
    case 'E': tuicon_vt_line_feed(emulator); emulator->cursor_x = 0; break;
    case 'M': tuicon_vt_reverse_index(emulator); break;
    case '7': emulator->saved_cursor_x = emulator->cursor_x; emulator->saved_cursor_y = emulator->cursor_y; break;
    case '8': emulator->cursor_x = emulator->saved_cursor_x; emulator->cursor_y = emulator->saved_cursor_y; break;
    case '=': emulator->application_keypad = true; break;
    case '>': emulator->application_keypad = false; break;
    case 'c': tuicon_terminal_emulator_reset(emulator); break;
    default: break;
    }
    emulator->parser_state = TUICON_VT_GROUND;
}

static void tuicon_vt_utf8(TuiconTerminalEmulator *emulator, uint8_t byte) {
    uint32_t value;
    if (emulator->utf8_remaining == 0U) {
        if (byte < 0x80U) { tuicon_vt_put(emulator, byte); return; }
        if (byte >= 0xc2U && byte <= 0xdfU) { emulator->utf8_value = byte & 0x1fU; emulator->utf8_remaining = 1U; emulator->utf8_minimum = 0x80U; return; }
        if (byte >= 0xe0U && byte <= 0xefU) { emulator->utf8_value = byte & 0x0fU; emulator->utf8_remaining = 2U; emulator->utf8_minimum = 0x800U; return; }
        if (byte >= 0xf0U && byte <= 0xf4U) { emulator->utf8_value = byte & 0x07U; emulator->utf8_remaining = 3U; emulator->utf8_minimum = 0x10000U; return; }
        tuicon_vt_put(emulator, 0xfffdU); return;
    }
    if ((byte & 0xc0U) != 0x80U) { emulator->utf8_remaining = 0U; tuicon_vt_put(emulator, 0xfffdU); tuicon_vt_utf8(emulator, byte); return; }
    emulator->utf8_value = (emulator->utf8_value << 6U) | (uint32_t)(byte & 0x3fU);
    emulator->utf8_remaining--;
    if (emulator->utf8_remaining != 0U) return;
    value = emulator->utf8_value;
    if (value < emulator->utf8_minimum || (value >= 0xd800U && value <= 0xdfffU) || value > 0x10ffffU) value = 0xfffdU;
    tuicon_vt_put(emulator, value);
}

bool tuicon_terminal_emulator_resize(TuiconTerminalEmulator *emulator, int columns, int rows) {
    TuiconVtCell *primary, *alternate, *old_primary, *old_alternate, *history;
    size_t count, bytes, history_capacity, history_length, index;
    int copy_columns, copy_rows, old_columns, old_rows, y;
    if (emulator == NULL || columns <= 0 || rows <= 0 || !tuicon_size_multiply((size_t)columns, (size_t)rows, &count) ||
        count > TUICON_VT_MAX_CELLS || !tuicon_size_multiply(count, sizeof(*primary), &bytes)) return false;
    if (columns == emulator->columns && rows == emulator->rows) return true;
    history_capacity = TUICON_VT_HISTORY_CELLS / (size_t)columns;
    if (history_capacity > TUICON_VT_HISTORY_ROWS) history_capacity = TUICON_VT_HISTORY_ROWS;
    primary = calloc(1U, bytes); alternate = calloc(1U, bytes);
    history = history_capacity > 0U ?
              calloc(history_capacity * (size_t)columns, sizeof(*history)) : NULL;
    if (primary == NULL || alternate == NULL || (history_capacity > 0U && history == NULL)) {
        free(primary); free(alternate); free(history); return false;
    }
    history_length = emulator->history_length < history_capacity ?
                     emulator->history_length : history_capacity;
    for (index = 0U; index < history_capacity * (size_t)columns; index++) {
        history[index].glyph = ' ';
    }
    for (index = 0U; index < history_length; index++) {
        size_t old_row = (emulator->history_head + emulator->history_length - history_length + index) %
                         emulator->history_capacity;
        size_t width = (size_t)(columns < emulator->columns ? columns : emulator->columns);
        memcpy(history + index * (size_t)columns,
               emulator->history + old_row * (size_t)emulator->columns, width * sizeof(*history));
    }
    free(emulator->history);
    emulator->history = history;
    emulator->history_capacity = history_capacity;
    emulator->history_length = history_length;
    emulator->history_head = 0U;
    if (emulator->view_offset > history_length) emulator->view_offset = history_length;
    old_primary = emulator->primary_cells;
    old_alternate = emulator->alternate_cells;
    old_columns = emulator->columns;
    old_rows = emulator->rows;
    emulator->primary_cells = primary;
    emulator->alternate_cells = alternate;
    emulator->cell_count = count;
    emulator->columns = columns;
    emulator->rows = rows;
    emulator->scroll_top = 0;
    emulator->scroll_bottom = rows - 1;
    emulator->cells = primary;
    tuicon_vt_fill(emulator, 0, 0, columns, rows);
    emulator->cells = alternate;
    tuicon_vt_fill(emulator, 0, 0, columns, rows);
    emulator->cells = emulator->alternate_screen ? alternate : primary;
    if (old_primary != NULL) {
        copy_columns = columns < old_columns ? columns : old_columns;
        copy_rows = rows < old_rows ? rows : old_rows;
        for (y = 0; y < copy_rows; y++) {
            memcpy(primary + (size_t)y * (size_t)columns, old_primary + (size_t)y * (size_t)old_columns,
                   (size_t)copy_columns * sizeof(*primary));
            memcpy(alternate + (size_t)y * (size_t)columns, old_alternate + (size_t)y * (size_t)old_columns,
                   (size_t)copy_columns * sizeof(*alternate));
        }
    }
    free(old_primary); free(old_alternate);
    if (emulator->cursor_x >= columns) emulator->cursor_x = columns - 1;
    if (emulator->cursor_y >= rows) emulator->cursor_y = rows - 1;
    emulator->dirty = true;
    return true;
}

void tuicon_terminal_emulator_scroll(TuiconTerminalEmulator *emulator, size_t offset) {
    if (emulator == NULL) return;
    emulator->view_offset = offset < emulator->history_length ? offset : emulator->history_length;
    emulator->follow = emulator->view_offset == 0U;
    emulator->dirty = true;
}

const TuiconVtCell *tuicon_terminal_emulator_view_cell(
    const TuiconTerminalEmulator *emulator, int x, int y) {
    size_t row;
    if (emulator == NULL || x < 0 || y < 0 || x >= emulator->columns || y >= emulator->rows) return NULL;
    if (emulator->view_offset == 0U) return tuicon_terminal_emulator_cell(emulator, x, y);
    row = emulator->history_length - emulator->view_offset + (size_t)y;
    if (row < emulator->history_length) {
        size_t slot = (emulator->history_head + row) % emulator->history_capacity;
        return &emulator->history[slot * (size_t)emulator->columns + (size_t)x];
    }
    row -= emulator->history_length;
    return &emulator->primary_cells[row * (size_t)emulator->columns + (size_t)x];
}

bool tuicon_terminal_emulator_init(TuiconTerminalEmulator *emulator, int columns, int rows) {
    if (emulator == NULL) return false;
    memset(emulator, 0, sizeof(*emulator));
    emulator->foreground = TUICON_VT_COLOR_DEFAULT;
    emulator->background = TUICON_VT_COLOR_DEFAULT;
    emulator->autowrap = true;
    if (!tuicon_terminal_emulator_resize(emulator, columns, rows)) return false;
    tuicon_terminal_emulator_reset(emulator);
    return true;
}

void tuicon_terminal_emulator_destroy(TuiconTerminalEmulator *emulator) {
    if (emulator == NULL) return;
    free(emulator->history); free(emulator->primary_cells); free(emulator->alternate_cells); memset(emulator, 0, sizeof(*emulator));
}

void tuicon_terminal_emulator_reset(TuiconTerminalEmulator *emulator) {
    if (emulator == NULL || emulator->cells == NULL) return;
    emulator->history_length = 0U; emulator->history_head = 0U;
    emulator->view_offset = 0U; emulator->follow = true;
    emulator->cursor_x = 0; emulator->cursor_y = 0; emulator->saved_cursor_x = 0; emulator->saved_cursor_y = 0;
    emulator->scroll_top = 0; emulator->scroll_bottom = emulator->rows - 1;
    emulator->foreground = TUICON_VT_COLOR_DEFAULT; emulator->background = TUICON_VT_COLOR_DEFAULT;
    emulator->attributes = TUICON_VT_ATTR_NONE; emulator->parser_state = TUICON_VT_GROUND;
    emulator->utf8_value = 0U; emulator->utf8_remaining = 0U; emulator->utf8_minimum = 0U;
    emulator->autowrap = true; emulator->pending_wrap = false; emulator->origin_mode = false; emulator->insert_mode = false;
    emulator->application_cursor_keys = false; emulator->application_keypad = false; emulator->bracketed_paste = false;
    emulator->alternate_screen = false; emulator->cells = emulator->primary_cells; tuicon_vt_csi_reset(emulator);
    tuicon_vt_fill(emulator, 0, 0, emulator->columns, emulator->rows);
    emulator->dirty = true;
}

void tuicon_terminal_emulator_feed(TuiconTerminalEmulator *emulator, const uint8_t *data, size_t length) {
    size_t index;
    if (emulator == NULL || data == NULL || emulator->cells == NULL) return;
    for (index = 0U; index < length; index++) {
        uint8_t byte = data[index];
        if (emulator->parser_state == TUICON_VT_STRING) {
            if (byte == '\a') emulator->parser_state = TUICON_VT_GROUND;
            else if (byte == 0x1bU) emulator->parser_state = TUICON_VT_STRING_ESCAPE;
            continue;
        }
        if (emulator->parser_state == TUICON_VT_STRING_ESCAPE) {
            emulator->parser_state = byte == '\\' ? TUICON_VT_GROUND : TUICON_VT_STRING;
            continue;
        }
        if (emulator->parser_state == TUICON_VT_ESCAPE) { tuicon_vt_escape(emulator, byte); continue; }
        if (emulator->parser_state == TUICON_VT_CSI) {
            if (byte == '?' && emulator->param_count == 1U && emulator->params[0] < 0) { emulator->private_mode = true; continue; }
            if (byte >= '0' && byte <= '9') {
                int previous = emulator->params[emulator->param_count - 1U];
                if (previous < 0) previous = 0;
                if (previous <= (INT_MAX - (int)(byte - '0')) / 10) emulator->params[emulator->param_count - 1U] = previous * 10 + (int)(byte - '0');
                continue;
            }
            if (byte == ';') {
                if (emulator->param_count < TUICON_VT_MAX_PARAMS) emulator->params[emulator->param_count++] = -1;
                continue;
            }
            if (byte >= 0x40U && byte <= 0x7eU) { tuicon_vt_csi(emulator, byte); emulator->parser_state = TUICON_VT_GROUND; }
            else if (byte < 0x20U) tuicon_vt_control(emulator, byte);
            else if (byte > 0x3fU) emulator->parser_state = TUICON_VT_GROUND;
            continue;
        }
        if (byte == 0x1bU) { emulator->utf8_remaining = 0U; emulator->parser_state = TUICON_VT_ESCAPE; continue; }
        if (emulator->utf8_remaining == 0U && byte == 0x9bU) { tuicon_vt_csi_reset(emulator); emulator->parser_state = TUICON_VT_CSI; continue; }
        if (emulator->utf8_remaining == 0U && (byte == 0x9dU || byte == 0x90U || byte == 0x98U || byte == 0x9eU || byte == 0x9fU)) { emulator->parser_state = TUICON_VT_STRING; continue; }
        if (emulator->utf8_remaining == 0U && byte == 0x84U) { tuicon_vt_line_feed(emulator); continue; }
        if (emulator->utf8_remaining == 0U && byte == 0x85U) { tuicon_vt_line_feed(emulator); emulator->cursor_x = 0; continue; }
        if (byte < 0x20U || byte == 0x7fU) { emulator->utf8_remaining = 0U; tuicon_vt_control(emulator, byte); continue; }
        tuicon_vt_utf8(emulator, byte);
    }
}

const TuiconVtCell *tuicon_terminal_emulator_cell(const TuiconTerminalEmulator *emulator, int x, int y) {
    if (emulator == NULL || emulator->cells == NULL || x < 0 || y < 0 || x >= emulator->columns || y >= emulator->rows) return NULL;
    return &emulator->cells[tuicon_vt_index(emulator, x, y)];
}

bool tuicon_terminal_emulator_take_dirty(TuiconTerminalEmulator *emulator) {
    bool dirty;
    if (emulator == NULL) return false;
    dirty = emulator->dirty; emulator->dirty = false;
    return dirty;
}
