#include "tedit/terminal_emulator.h"
#include "tedit/util.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static TeditVtCell tedit_vt_blank_cell(const TeditTerminalEmulator *emulator) {
    return (TeditVtCell){ .glyph = ' ', .foreground = emulator->foreground,
                           .background = emulator->background, .attributes = emulator->attributes };
}

static size_t tedit_vt_index(const TeditTerminalEmulator *emulator, int x, int y) {
    return (size_t)y * (size_t)emulator->columns + (size_t)x;
}

static void tedit_vt_fill(TeditTerminalEmulator *emulator, int left, int top, int right, int bottom) {
    TeditVtCell blank;
    int x, y;
    if (emulator == NULL || left < 0 || top < 0 || right > emulator->columns || bottom > emulator->rows ||
        left >= right || top >= bottom) return;
    blank = tedit_vt_blank_cell(emulator);
    for (y = top; y < bottom; y++) {
        for (x = left; x < right; x++) emulator->cells[tedit_vt_index(emulator, x, y)] = blank;
    }
    emulator->dirty = true;
}

static void tedit_vt_remember_row(TeditTerminalEmulator *emulator, int row) {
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

static void tedit_vt_scroll_up(TeditTerminalEmulator *emulator, unsigned lines) {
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
        for (y = 0; y < (int)lines; y++) tedit_vt_remember_row(emulator, y);
    }
    memmove(emulator->cells + tedit_vt_index(emulator, 0, emulator->scroll_top),
            emulator->cells + tedit_vt_index(emulator, 0, emulator->scroll_top + (int)lines),
            (count - (size_t)lines * width) * sizeof(*emulator->cells));
    for (y = emulator->scroll_bottom - (int)lines + 1; y <= emulator->scroll_bottom; y++) {
        tedit_vt_fill(emulator, 0, y, emulator->columns, y + 1);
    }
    emulator->dirty = true;
}

static void tedit_vt_scroll_down(TeditTerminalEmulator *emulator, unsigned lines) {
    size_t width, count;
    int y;
    if (emulator == NULL || lines == 0U || emulator->scroll_top > emulator->scroll_bottom) return;
    if (lines > (unsigned)(emulator->scroll_bottom - emulator->scroll_top + 1)) {
        lines = (unsigned)(emulator->scroll_bottom - emulator->scroll_top + 1);
    }
    width = (size_t)emulator->columns;
    count = (size_t)(emulator->scroll_bottom - emulator->scroll_top + 1) * width;
    memmove(emulator->cells + tedit_vt_index(emulator, 0, emulator->scroll_top + (int)lines),
            emulator->cells + tedit_vt_index(emulator, 0, emulator->scroll_top),
            (count - (size_t)lines * width) * sizeof(*emulator->cells));
    for (y = emulator->scroll_top; y < emulator->scroll_top + (int)lines; y++) {
        tedit_vt_fill(emulator, 0, y, emulator->columns, y + 1);
    }
    emulator->dirty = true;
}

static void tedit_vt_line_feed(TeditTerminalEmulator *emulator) {
    if (emulator == NULL) return;
    emulator->pending_wrap = false;
    if (emulator->cursor_y == emulator->scroll_bottom) tedit_vt_scroll_up(emulator, 1U);
    else if (emulator->cursor_y < emulator->rows - 1) emulator->cursor_y++;
    emulator->dirty = true;
}

static void tedit_vt_reverse_index(TeditTerminalEmulator *emulator) {
    if (emulator == NULL) return;
    emulator->pending_wrap = false;
    if (emulator->cursor_y == emulator->scroll_top) tedit_vt_scroll_down(emulator, 1U);
    else if (emulator->cursor_y > 0) emulator->cursor_y--;
    emulator->dirty = true;
}

/* Parameters reach INT_MAX, so cursor arithmetic is done in long long and clamped to both bounds. */
static int tedit_vt_clamp(long long value, int low, int high) {
    if (high < low) high = low;
    if (value < (long long)low) return low;
    if (value > (long long)high) return high;
    return (int)value;
}

static void tedit_vt_set_cursor(TeditTerminalEmulator *emulator, long long x, long long y) {
    int columns = emulator->columns > 0 ? emulator->columns : 1;
    int rows = emulator->rows > 0 ? emulator->rows : 1;
    emulator->cursor_x = tedit_vt_clamp(x, 0, columns - 1);
    emulator->cursor_y = tedit_vt_clamp(y, 0, rows - 1);
}

static void tedit_vt_clamp_saved_cursors(TeditTerminalEmulator *emulator) {
    int columns = emulator->columns > 0 ? emulator->columns : 1;
    int rows = emulator->rows > 0 ? emulator->rows : 1;
    emulator->saved_cursor_x = tedit_vt_clamp(emulator->saved_cursor_x, 0, columns - 1);
    emulator->saved_cursor_y = tedit_vt_clamp(emulator->saved_cursor_y, 0, rows - 1);
    emulator->primary_cursor_x = tedit_vt_clamp(emulator->primary_cursor_x, 0, columns - 1);
    emulator->primary_cursor_y = tedit_vt_clamp(emulator->primary_cursor_y, 0, rows - 1);
}

static int tedit_vt_top_limit(const TeditTerminalEmulator *emulator) {
    return emulator->origin_mode ? emulator->scroll_top : 0;
}

static int tedit_vt_bottom_limit(const TeditTerminalEmulator *emulator) {
    return emulator->origin_mode ? emulator->scroll_bottom : emulator->rows - 1;
}

static void tedit_vt_cursor_home(TeditTerminalEmulator *emulator) {
    emulator->cursor_x = 0;
    emulator->cursor_y = emulator->origin_mode ? emulator->scroll_top : 0;
    emulator->pending_wrap = false;
}

static unsigned tedit_vt_param(const TeditTerminalEmulator *emulator, size_t index, unsigned fallback) {
    int value;
    if (emulator == NULL || index >= emulator->param_count) return fallback;
    value = emulator->params[index];
    return value <= 0 ? fallback : (unsigned)value;
}

static unsigned tedit_vt_param_zero(const TeditTerminalEmulator *emulator, size_t index) {
    if (emulator == NULL || index >= emulator->param_count || emulator->params[index] < 0) return 0U;
    return (unsigned)emulator->params[index];
}

static void tedit_vt_csi_reset(TeditTerminalEmulator *emulator) {
    size_t index;
    emulator->param_count = 1U;
    emulator->private_mode = false;
    emulator->csi_intermediate = false;
    emulator->csi_ignore = false;
    for (index = 0U; index < TEDIT_VT_MAX_PARAMS; index++) emulator->params[index] = -1;
}

static void tedit_vt_insert_cells(TeditTerminalEmulator *emulator, unsigned count) {
    size_t start, move;
    int available;
    if (emulator == NULL || emulator->cursor_x >= emulator->columns) return;
    available = emulator->columns - emulator->cursor_x;
    if (count > (unsigned)available) count = (unsigned)available;
    if (count == 0U) return;
    start = tedit_vt_index(emulator, emulator->cursor_x, emulator->cursor_y);
    move = (size_t)available - (size_t)count;
    memmove(emulator->cells + start + count, emulator->cells + start, move * sizeof(*emulator->cells));
    tedit_vt_fill(emulator, emulator->cursor_x, emulator->cursor_y, emulator->cursor_x + (int)count,
                   emulator->cursor_y + 1);
}

static void tedit_vt_delete_cells(TeditTerminalEmulator *emulator, unsigned count) {
    size_t start, move;
    int available;
    if (emulator == NULL || emulator->cursor_x >= emulator->columns) return;
    available = emulator->columns - emulator->cursor_x;
    if (count > (unsigned)available) count = (unsigned)available;
    if (count == 0U) return;
    start = tedit_vt_index(emulator, emulator->cursor_x, emulator->cursor_y);
    move = (size_t)available - (size_t)count;
    memmove(emulator->cells + start, emulator->cells + start + count, move * sizeof(*emulator->cells));
    tedit_vt_fill(emulator, emulator->columns - (int)count, emulator->cursor_y, emulator->columns,
                   emulator->cursor_y + 1);
}

static void tedit_vt_insert_lines(TeditTerminalEmulator *emulator, unsigned count) {
    int old_top, old_bottom;
    if (emulator == NULL || emulator->cursor_y < emulator->scroll_top || emulator->cursor_y > emulator->scroll_bottom) return;
    old_top = emulator->scroll_top; old_bottom = emulator->scroll_bottom;
    emulator->scroll_top = emulator->cursor_y;
    tedit_vt_scroll_down(emulator, count);
    emulator->scroll_top = old_top;
    emulator->scroll_bottom = old_bottom;
}

static void tedit_vt_delete_lines(TeditTerminalEmulator *emulator, unsigned count) {
    int old_top, old_bottom;
    if (emulator == NULL || emulator->cursor_y < emulator->scroll_top || emulator->cursor_y > emulator->scroll_bottom) return;
    old_top = emulator->scroll_top; old_bottom = emulator->scroll_bottom;
    emulator->scroll_top = emulator->cursor_y;
    tedit_vt_scroll_up(emulator, count);
    emulator->scroll_top = old_top;
    emulator->scroll_bottom = old_bottom;
}

static uint32_t tedit_vt_indexed_color(unsigned value) {
    return TEDIT_VT_COLOR_INDEXED_FLAG | (value & 0xffU);
}

static uint32_t tedit_vt_rgb_color(unsigned red, unsigned green, unsigned blue) {
    return TEDIT_VT_COLOR_RGB_FLAG | ((red & 0xffU) << 16U) | ((green & 0xffU) << 8U) | (blue & 0xffU);
}

static void tedit_vt_sgr(TeditTerminalEmulator *emulator) {
    size_t index;
    if (emulator->param_count == 0U) {
        tedit_terminal_emulator_reset(emulator);
        return;
    }
    for (index = 0U; index < emulator->param_count; index++) {
        unsigned value = tedit_vt_param_zero(emulator, index);
        if (value == 0U) {
            emulator->foreground = TEDIT_VT_COLOR_DEFAULT;
            emulator->background = TEDIT_VT_COLOR_DEFAULT;
            emulator->attributes = TEDIT_VT_ATTR_NONE;
        } else if (value == 1U) emulator->attributes |= TEDIT_VT_ATTR_BOLD;
        else if (value == 2U) emulator->attributes |= TEDIT_VT_ATTR_DIM;
        else if (value == 4U) emulator->attributes |= TEDIT_VT_ATTR_UNDERLINE;
        else if (value == 7U) emulator->attributes |= TEDIT_VT_ATTR_REVERSE;
        else if (value == 22U) emulator->attributes &= (uint8_t)~(TEDIT_VT_ATTR_BOLD | TEDIT_VT_ATTR_DIM);
        else if (value == 24U) emulator->attributes &= (uint8_t)~TEDIT_VT_ATTR_UNDERLINE;
        else if (value == 27U) emulator->attributes &= (uint8_t)~TEDIT_VT_ATTR_REVERSE;
        else if (value >= 30U && value <= 37U) emulator->foreground = tedit_vt_indexed_color(value - 30U);
        else if (value == 39U) emulator->foreground = TEDIT_VT_COLOR_DEFAULT;
        else if (value >= 40U && value <= 47U) emulator->background = tedit_vt_indexed_color(value - 40U);
        else if (value == 49U) emulator->background = TEDIT_VT_COLOR_DEFAULT;
        else if (value >= 90U && value <= 97U) emulator->foreground = tedit_vt_indexed_color(value - 90U + 8U);
        else if (value >= 100U && value <= 107U) emulator->background = tedit_vt_indexed_color(value - 100U + 8U);
        else if ((value == 38U || value == 48U) && index + 1U < emulator->param_count) {
            bool foreground = value == 38U;
            unsigned mode = tedit_vt_param_zero(emulator, ++index);
            uint32_t color;
            if (mode == 5U && index + 1U < emulator->param_count) {
                color = tedit_vt_indexed_color(tedit_vt_param_zero(emulator, ++index));
            } else if (mode == 2U && index + 3U < emulator->param_count) {
                unsigned red = tedit_vt_param_zero(emulator, ++index);
                unsigned green = tedit_vt_param_zero(emulator, ++index);
                unsigned blue = tedit_vt_param_zero(emulator, ++index);
                color = tedit_vt_rgb_color(red, green, blue);
            } else continue;
            if (foreground) emulator->foreground = color;
            else emulator->background = color;
        }
    }
}

static void tedit_vt_set_mode(TeditTerminalEmulator *emulator, bool enabled) {
    size_t index;
    for (index = 0U; index < emulator->param_count; index++) {
        unsigned mode = tedit_vt_param_zero(emulator, index);
        if (emulator->private_mode) {
            if (mode == 1U) emulator->application_cursor_keys = enabled;
            else if (mode == 6U) { emulator->origin_mode = enabled; tedit_vt_cursor_home(emulator); }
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
                    tedit_vt_fill(emulator, 0, 0, emulator->columns, emulator->rows);
                } else if (!enabled && emulator->alternate_screen) {
                    emulator->cells = emulator->primary_cells;
                    emulator->alternate_screen = false;
                    if (mode == 1049U) {
                        tedit_vt_set_cursor(emulator, emulator->primary_cursor_x, emulator->primary_cursor_y);
                    }
                    emulator->pending_wrap = false;
                }
            }
        } else if (mode == 4U) emulator->insert_mode = enabled;
    }
}

static void tedit_vt_csi(TeditTerminalEmulator *emulator, uint8_t final) {
    unsigned count = tedit_vt_param(emulator, 0U, 1U);
    long long x, y;
    int row, column;
    if (emulator == NULL) return;
    /* Only DECSET/DECRST and the selective-erase forms of ED/EL have a '?' meaning handled here. */
    if (emulator->private_mode && final != 'h' && final != 'l' && final != 'J' && final != 'K') return;
    x = emulator->cursor_x; y = emulator->cursor_y;
    switch (final) {
    case 'A':
        emulator->cursor_y = tedit_vt_clamp(y - (long long)count, tedit_vt_top_limit(emulator), emulator->rows - 1);
        break;
    case 'B':
        emulator->cursor_y = tedit_vt_clamp(y + (long long)count, 0, tedit_vt_bottom_limit(emulator));
        break;
    case 'C': tedit_vt_set_cursor(emulator, x + (long long)count, y); break;
    case 'D': tedit_vt_set_cursor(emulator, x - (long long)count, y); break;
    case 'E': tedit_vt_set_cursor(emulator, 0, y + (long long)count); break;
    case 'F': tedit_vt_set_cursor(emulator, 0, y - (long long)count); break;
    case 'G': tedit_vt_set_cursor(emulator, (long long)count - 1, y); break;
    case 'H': case 'f':
        y = (long long)tedit_vt_param(emulator, 0U, 1U) - 1;
        x = (long long)tedit_vt_param(emulator, 1U, 1U) - 1;
        if (emulator->origin_mode) {
            y = tedit_vt_clamp(y + emulator->scroll_top, emulator->scroll_top, emulator->scroll_bottom);
        }
        tedit_vt_set_cursor(emulator, x, y); break;
    case 'd': tedit_vt_set_cursor(emulator, x, (long long)count - 1); break;
    case 'J':
        if (tedit_vt_param_zero(emulator, 0U) == 0U) tedit_vt_fill(emulator, emulator->cursor_x, emulator->cursor_y, emulator->columns, emulator->cursor_y + 1), tedit_vt_fill(emulator, 0, emulator->cursor_y + 1, emulator->columns, emulator->rows);
        else if (tedit_vt_param_zero(emulator, 0U) == 1U) tedit_vt_fill(emulator, 0, 0, emulator->columns, emulator->cursor_y), tedit_vt_fill(emulator, 0, emulator->cursor_y, emulator->cursor_x + 1, emulator->cursor_y + 1);
        else tedit_vt_fill(emulator, 0, 0, emulator->columns, emulator->rows);
        break;
    case 'K':
        if (tedit_vt_param_zero(emulator, 0U) == 0U) tedit_vt_fill(emulator, emulator->cursor_x, emulator->cursor_y, emulator->columns, emulator->cursor_y + 1);
        else if (tedit_vt_param_zero(emulator, 0U) == 1U) tedit_vt_fill(emulator, 0, emulator->cursor_y, emulator->cursor_x + 1, emulator->cursor_y + 1);
        else tedit_vt_fill(emulator, 0, emulator->cursor_y, emulator->columns, emulator->cursor_y + 1);
        break;
    case 'X':
        column = tedit_vt_clamp(x + (long long)count, emulator->cursor_x, emulator->columns);
        tedit_vt_fill(emulator, emulator->cursor_x, emulator->cursor_y, column, emulator->cursor_y + 1); break;
    case '@': tedit_vt_insert_cells(emulator, count); break;
    case 'P': tedit_vt_delete_cells(emulator, count); break;
    case 'L': tedit_vt_insert_lines(emulator, count); break;
    case 'M': tedit_vt_delete_lines(emulator, count); break;
    case 'S': tedit_vt_scroll_up(emulator, count); break;
    case 'T': tedit_vt_scroll_down(emulator, count); break;
    case 'm': tedit_vt_sgr(emulator); break;
    case 'r':
        row = (int)tedit_vt_param(emulator, 0U, 1U) - 1;
        column = (int)tedit_vt_param(emulator, 1U, (unsigned)emulator->rows) - 1;
        if (row >= 0 && column >= row && column < emulator->rows) { emulator->scroll_top = row; emulator->scroll_bottom = column; tedit_vt_cursor_home(emulator); }
        break;
    case 's': emulator->saved_cursor_x = emulator->cursor_x; emulator->saved_cursor_y = emulator->cursor_y; break;
    case 'u': tedit_vt_set_cursor(emulator, emulator->saved_cursor_x, emulator->saved_cursor_y); break;
    case 'h': tedit_vt_set_mode(emulator, true); break;
    case 'l': tedit_vt_set_mode(emulator, false); break;
    default: break;
    }
    emulator->pending_wrap = false;
    emulator->dirty = true;
}

static void tedit_vt_put(TeditTerminalEmulator *emulator, uint32_t glyph) {
    TeditVtCell cell;
    if (emulator == NULL || emulator->columns <= 0 || emulator->rows <= 0) return;
    if (emulator->pending_wrap) { emulator->cursor_x = 0; tedit_vt_line_feed(emulator); }
    tedit_vt_set_cursor(emulator, emulator->cursor_x, emulator->cursor_y);
    if (emulator->insert_mode) tedit_vt_insert_cells(emulator, 1U);
    cell = tedit_vt_blank_cell(emulator); cell.glyph = glyph;
    emulator->cells[tedit_vt_index(emulator, emulator->cursor_x, emulator->cursor_y)] = cell;
    if (emulator->cursor_x == emulator->columns - 1) emulator->pending_wrap = emulator->autowrap;
    else emulator->cursor_x++;
    emulator->dirty = true;
}

static void tedit_vt_control(TeditTerminalEmulator *emulator, uint8_t byte) {
    switch (byte) {
    case '\a': break;
    case '\b': if (emulator->cursor_x > 0) emulator->cursor_x--; emulator->pending_wrap = false; break;
    case '\t': emulator->cursor_x = ((emulator->cursor_x / 8) + 1) * 8; if (emulator->cursor_x >= emulator->columns) emulator->cursor_x = emulator->columns - 1; emulator->pending_wrap = false; break;
    case '\n': case '\v': case '\f': tedit_vt_line_feed(emulator); break;
    case '\r': emulator->cursor_x = 0; emulator->pending_wrap = false; break;
    default: break;
    }
    emulator->dirty = true;
}

static void tedit_vt_escape(TeditTerminalEmulator *emulator, uint8_t byte) {
    switch (byte) {
    case '[': tedit_vt_csi_reset(emulator); emulator->parser_state = TEDIT_VT_CSI; return;
    case ']': case 'P': case '^': case '_': emulator->parser_state = TEDIT_VT_STRING; return;
    case 'D': tedit_vt_line_feed(emulator); break;
    case 'E': tedit_vt_line_feed(emulator); emulator->cursor_x = 0; break;
    case 'M': tedit_vt_reverse_index(emulator); break;
    case '7': emulator->saved_cursor_x = emulator->cursor_x; emulator->saved_cursor_y = emulator->cursor_y; break;
    case '8': tedit_vt_set_cursor(emulator, emulator->saved_cursor_x, emulator->saved_cursor_y); break;
    case '=': emulator->application_keypad = true; break;
    case '>': emulator->application_keypad = false; break;
    case 'c': tedit_terminal_emulator_reset(emulator); break;
    default: break;
    }
    emulator->parser_state = TEDIT_VT_GROUND;
}

/* ESC state: CAN/SUB abort, ESC restarts, C0 controls execute, intermediates start a designation. */
static void tedit_vt_escape_byte(TeditTerminalEmulator *emulator, uint8_t byte) {
    if (byte == 0x18U || byte == 0x1aU) emulator->parser_state = TEDIT_VT_GROUND;
    else if (byte == 0x1bU) emulator->parser_state = TEDIT_VT_ESCAPE;
    else if (byte < 0x20U) tedit_vt_control(emulator, byte);
    else if (byte <= 0x2fU) emulator->parser_state = TEDIT_VT_ESCAPE_INTERMEDIATE;
    else tedit_vt_escape(emulator, byte);
}

/* Character-set designations and other ESC-intermediate sequences are consumed and ignored. */
static void tedit_vt_escape_intermediate_byte(TeditTerminalEmulator *emulator, uint8_t byte) {
    if (byte == 0x1bU) emulator->parser_state = TEDIT_VT_ESCAPE;
    else if (byte == 0x18U || byte == 0x1aU) emulator->parser_state = TEDIT_VT_GROUND;
    else if (byte < 0x20U) tedit_vt_control(emulator, byte);
    else if (byte >= 0x30U && byte != 0x7fU) emulator->parser_state = TEDIT_VT_GROUND;
}

static void tedit_vt_csi_byte(TeditTerminalEmulator *emulator, uint8_t byte) {
    if (byte == 0x18U || byte == 0x1aU) { emulator->parser_state = TEDIT_VT_GROUND; return; }
    if (byte == 0x1bU) { emulator->parser_state = TEDIT_VT_ESCAPE; return; }
    if (byte < 0x20U) { tedit_vt_control(emulator, byte); return; }
    if (byte >= 0x40U && byte <= 0x7eU) {
        emulator->parser_state = TEDIT_VT_GROUND;
        if (!emulator->csi_ignore && !emulator->csi_intermediate) tedit_vt_csi(emulator, byte);
        return;
    }
    if (byte <= 0x2fU) { emulator->csi_intermediate = true; return; }
    if (byte == 0x7fU) return;
    if (byte > 0x7fU) { emulator->parser_state = TEDIT_VT_GROUND; return; }
    /* Parameter bytes 0x30-0x3f after an intermediate make the sequence malformed. */
    if (emulator->csi_intermediate) { emulator->csi_ignore = true; return; }
    if (byte >= 0x3cU) {
        bool leading = emulator->param_count == 1U && emulator->params[0] < 0 && !emulator->private_mode;
        if (leading && byte == '?') emulator->private_mode = true;
        else emulator->csi_ignore = true; /* <, =, > private markers and misplaced markers. */
        return;
    }
    if (byte >= '0' && byte <= '9') {
        int previous = emulator->params[emulator->param_count - 1U];
        if (previous < 0) previous = 0;
        if (previous <= (INT_MAX - (int)(byte - '0')) / 10) {
            emulator->params[emulator->param_count - 1U] = previous * 10 + (int)(byte - '0');
        }
        return;
    }
    if (byte == ';') {
        if (emulator->param_count < TEDIT_VT_MAX_PARAMS) emulator->params[emulator->param_count++] = -1;
        return;
    }
    emulator->csi_ignore = true; /* ':' sub-parameters are not supported. */
}

static void tedit_vt_utf8(TeditTerminalEmulator *emulator, uint8_t byte) {
    uint32_t value;
    if (emulator->utf8_remaining == 0U) {
        if (byte < 0x80U) { tedit_vt_put(emulator, byte); return; }
        if (byte >= 0xc2U && byte <= 0xdfU) { emulator->utf8_value = byte & 0x1fU; emulator->utf8_remaining = 1U; emulator->utf8_minimum = 0x80U; return; }
        if (byte >= 0xe0U && byte <= 0xefU) { emulator->utf8_value = byte & 0x0fU; emulator->utf8_remaining = 2U; emulator->utf8_minimum = 0x800U; return; }
        if (byte >= 0xf0U && byte <= 0xf4U) { emulator->utf8_value = byte & 0x07U; emulator->utf8_remaining = 3U; emulator->utf8_minimum = 0x10000U; return; }
        tedit_vt_put(emulator, 0xfffdU); return;
    }
    if ((byte & 0xc0U) != 0x80U) { emulator->utf8_remaining = 0U; tedit_vt_put(emulator, 0xfffdU); tedit_vt_utf8(emulator, byte); return; }
    emulator->utf8_value = (emulator->utf8_value << 6U) | (uint32_t)(byte & 0x3fU);
    emulator->utf8_remaining--;
    if (emulator->utf8_remaining != 0U) return;
    value = emulator->utf8_value;
    if (value < emulator->utf8_minimum || (value >= 0xd800U && value <= 0xdfffU) || value > 0x10ffffU) value = 0xfffdU;
    tedit_vt_put(emulator, value);
}

bool tedit_terminal_emulator_resize(TeditTerminalEmulator *emulator, int columns, int rows) {
    TeditVtCell *primary, *alternate, *old_primary, *old_alternate, *history;
    size_t count, bytes, history_capacity, history_length, index;
    int copy_columns, copy_rows, old_columns, old_rows, y;
    if (emulator == NULL || columns <= 0 || rows <= 0 || !tedit_size_multiply((size_t)columns, (size_t)rows, &count) ||
        count > TEDIT_VT_MAX_CELLS || !tedit_size_multiply(count, sizeof(*primary), &bytes)) return false;
    if (columns == emulator->columns && rows == emulator->rows) return true;
    history_capacity = TEDIT_VT_HISTORY_CELLS / (size_t)columns;
    if (history_capacity > TEDIT_VT_HISTORY_ROWS) history_capacity = TEDIT_VT_HISTORY_ROWS;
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
    tedit_vt_fill(emulator, 0, 0, columns, rows);
    emulator->cells = alternate;
    tedit_vt_fill(emulator, 0, 0, columns, rows);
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
    tedit_vt_set_cursor(emulator, emulator->cursor_x, emulator->cursor_y);
    tedit_vt_clamp_saved_cursors(emulator);
    emulator->dirty = true;
    return true;
}

void tedit_terminal_emulator_scroll(TeditTerminalEmulator *emulator, size_t offset) {
    if (emulator == NULL) return;
    emulator->view_offset = offset < emulator->history_length ? offset : emulator->history_length;
    emulator->follow = emulator->view_offset == 0U;
    emulator->dirty = true;
}

const TeditVtCell *tedit_terminal_emulator_view_cell(
    const TeditTerminalEmulator *emulator, int x, int y) {
    size_t row;
    if (emulator == NULL || x < 0 || y < 0 || x >= emulator->columns || y >= emulator->rows) return NULL;
    if (emulator->view_offset == 0U) return tedit_terminal_emulator_cell(emulator, x, y);
    row = emulator->history_length - emulator->view_offset + (size_t)y;
    if (row < emulator->history_length) {
        size_t slot = (emulator->history_head + row) % emulator->history_capacity;
        return &emulator->history[slot * (size_t)emulator->columns + (size_t)x];
    }
    row -= emulator->history_length;
    return &emulator->primary_cells[row * (size_t)emulator->columns + (size_t)x];
}

bool tedit_terminal_emulator_init(TeditTerminalEmulator *emulator, int columns, int rows) {
    if (emulator == NULL) return false;
    memset(emulator, 0, sizeof(*emulator));
    emulator->foreground = TEDIT_VT_COLOR_DEFAULT;
    emulator->background = TEDIT_VT_COLOR_DEFAULT;
    emulator->autowrap = true;
    if (!tedit_terminal_emulator_resize(emulator, columns, rows)) return false;
    tedit_terminal_emulator_reset(emulator);
    return true;
}

void tedit_terminal_emulator_destroy(TeditTerminalEmulator *emulator) {
    if (emulator == NULL) return;
    free(emulator->history); free(emulator->primary_cells); free(emulator->alternate_cells); memset(emulator, 0, sizeof(*emulator));
}

void tedit_terminal_emulator_reset(TeditTerminalEmulator *emulator) {
    if (emulator == NULL || emulator->cells == NULL) return;
    emulator->history_length = 0U; emulator->history_head = 0U;
    emulator->view_offset = 0U; emulator->follow = true;
    emulator->cursor_x = 0; emulator->cursor_y = 0; emulator->saved_cursor_x = 0; emulator->saved_cursor_y = 0;
    emulator->scroll_top = 0; emulator->scroll_bottom = emulator->rows - 1;
    emulator->foreground = TEDIT_VT_COLOR_DEFAULT; emulator->background = TEDIT_VT_COLOR_DEFAULT;
    emulator->attributes = TEDIT_VT_ATTR_NONE; emulator->parser_state = TEDIT_VT_GROUND;
    emulator->utf8_value = 0U; emulator->utf8_remaining = 0U; emulator->utf8_minimum = 0U;
    emulator->autowrap = true; emulator->pending_wrap = false; emulator->origin_mode = false; emulator->insert_mode = false;
    emulator->application_cursor_keys = false; emulator->application_keypad = false; emulator->bracketed_paste = false;
    emulator->alternate_screen = false; emulator->cells = emulator->primary_cells; tedit_vt_csi_reset(emulator);
    tedit_vt_fill(emulator, 0, 0, emulator->columns, emulator->rows);
    emulator->dirty = true;
}

void tedit_terminal_emulator_feed(TeditTerminalEmulator *emulator, const uint8_t *data, size_t length) {
    size_t index;
    if (emulator == NULL || data == NULL || emulator->cells == NULL) return;
    for (index = 0U; index < length; index++) {
        uint8_t byte = data[index];
        if (emulator->parser_state == TEDIT_VT_STRING) {
            if (byte == '\a' || byte == 0x18U || byte == 0x1aU) emulator->parser_state = TEDIT_VT_GROUND;
            else if (byte == 0x1bU) emulator->parser_state = TEDIT_VT_STRING_ESCAPE;
            continue;
        }
        if (emulator->parser_state == TEDIT_VT_STRING_ESCAPE) {
            /* ESC \ is ST; any other ESC ends the string and starts a new escape sequence. */
            emulator->parser_state = TEDIT_VT_ESCAPE;
            if (byte == '\\') emulator->parser_state = TEDIT_VT_GROUND;
            else tedit_vt_escape_byte(emulator, byte);
            continue;
        }
        if (emulator->parser_state == TEDIT_VT_ESCAPE) { tedit_vt_escape_byte(emulator, byte); continue; }
        if (emulator->parser_state == TEDIT_VT_ESCAPE_INTERMEDIATE) {
            tedit_vt_escape_intermediate_byte(emulator, byte);
            continue;
        }
        if (emulator->parser_state == TEDIT_VT_CSI) { tedit_vt_csi_byte(emulator, byte); continue; }
        if (byte == 0x1bU) { emulator->utf8_remaining = 0U; emulator->parser_state = TEDIT_VT_ESCAPE; continue; }
        if (emulator->utf8_remaining == 0U && byte == 0x9bU) { tedit_vt_csi_reset(emulator); emulator->parser_state = TEDIT_VT_CSI; continue; }
        if (emulator->utf8_remaining == 0U && (byte == 0x9dU || byte == 0x90U || byte == 0x98U || byte == 0x9eU || byte == 0x9fU)) { emulator->parser_state = TEDIT_VT_STRING; continue; }
        if (emulator->utf8_remaining == 0U && byte == 0x84U) { tedit_vt_line_feed(emulator); continue; }
        if (emulator->utf8_remaining == 0U && byte == 0x85U) { tedit_vt_line_feed(emulator); emulator->cursor_x = 0; continue; }
        if (byte < 0x20U || byte == 0x7fU) { emulator->utf8_remaining = 0U; tedit_vt_control(emulator, byte); continue; }
        tedit_vt_utf8(emulator, byte);
    }
}

const TeditVtCell *tedit_terminal_emulator_cell(const TeditTerminalEmulator *emulator, int x, int y) {
    if (emulator == NULL || emulator->cells == NULL || x < 0 || y < 0 || x >= emulator->columns || y >= emulator->rows) return NULL;
    return &emulator->cells[tedit_vt_index(emulator, x, y)];
}

bool tedit_terminal_emulator_take_dirty(TeditTerminalEmulator *emulator) {
    bool dirty;
    if (emulator == NULL) return false;
    dirty = emulator->dirty; emulator->dirty = false;
    return dirty;
}
