#include "tuicon/ui.h"
#include "tuicon/unicode.h"

#include <stdio.h>
#include <string.h>

enum {
    TUICON_COLOR_TEXT = 37, TUICON_COLOR_MUTED = 90, TUICON_COLOR_CYAN = 96,
    TUICON_COLOR_GREEN = 92, TUICON_COLOR_YELLOW = 93, TUICON_COLOR_BLUE_BG = 44,
    TUICON_COLOR_PANEL_BG = 40, TUICON_COLOR_STATUS_BG = 46
};

enum {
    TUICON_SETTING_OPTION_CAPACITY = 32,
    TUICON_TAB_MAX_WIDTH = 32,
    TUICON_TAB_FIXED_WIDTH = 7,
    TUICON_TAB_ELLIPSIS_WIDTH = 3
};

enum {
    TUICON_BOX_HORIZONTAL = 0x2500U, TUICON_BOX_VERTICAL = 0x2502U,
    TUICON_BOX_TOP_LEFT = 0x250cU, TUICON_BOX_TOP_RIGHT = 0x2510U,
    TUICON_BOX_BOTTOM_LEFT = 0x2514U, TUICON_BOX_BOTTOM_RIGHT = 0x2518U
};

static bool tuicon_ui_utf8_continuation(uint8_t byte) {
    return (byte & 0xc0U) == 0x80U;
}

/* Decodes only well-formed UTF-8. Invalid serial bytes remain visible as a
 * dot, preserving the existing safe display behaviour for binary data. */
static size_t tuicon_ui_utf8_decode(const uint8_t *text, size_t length, uint32_t *glyph) {
    uint8_t first;
    uint32_t value;
    if (text == NULL || glyph == NULL || length == 0U) return 0U;
    first = text[0];
    if (first <= 0x7fU) {
        *glyph = first >= 0x20U && first <= 0x7eU ? (uint32_t)first : (uint32_t)'.';
        return 1U;
    }
    if (first >= 0xc2U && first <= 0xdfU && length >= 2U && tuicon_ui_utf8_continuation(text[1])) {
        *glyph = ((uint32_t)(first & 0x1fU) << 6U) | (uint32_t)(text[1] & 0x3fU);
        return 2U;
    }
    if (first >= 0xe0U && first <= 0xefU && length >= 3U && tuicon_ui_utf8_continuation(text[1]) &&
        tuicon_ui_utf8_continuation(text[2])) {
        value = ((uint32_t)(first & 0x0fU) << 12U) | ((uint32_t)(text[1] & 0x3fU) << 6U) |
                (uint32_t)(text[2] & 0x3fU);
        if (value >= 0x800U && (value < 0xd800U || value > 0xdfffU)) { *glyph = value; return 3U; }
    }
    if (first >= 0xf0U && first <= 0xf4U && length >= 4U && tuicon_ui_utf8_continuation(text[1]) &&
        tuicon_ui_utf8_continuation(text[2]) && tuicon_ui_utf8_continuation(text[3])) {
        value = ((uint32_t)(first & 0x07U) << 18U) | ((uint32_t)(text[1] & 0x3fU) << 12U) |
                ((uint32_t)(text[2] & 0x3fU) << 6U) | (uint32_t)(text[3] & 0x3fU);
        if (value >= 0x10000U && value <= 0x10ffffU) { *glyph = value; return 4U; }
    }
    *glyph = (uint32_t)'.';
    return 1U;
}

void tuicon_ui_text(TuiconRenderer *renderer, int x, int y, int limit, const char *text,
                    uint8_t foreground, uint8_t background, uint8_t attributes) {
    const uint8_t *bytes = (const uint8_t *)text;
    size_t index = 0U, length;
    int column = 0;
    if (text == NULL || limit <= 0) return;
    length = strlen(text);
    while (index < length && column < limit) {
        TuiconUtf8Codepoint first =
            tuicon_utf8_decode(bytes + index, length - index);
        size_t next;
        int width;
        if (!first.valid || first.value < 0x20U ||
            (first.value >= 0x7fU && first.value <= 0x9fU)) {
            tuicon_renderer_put(renderer, x + column, y, '.',
                                foreground, background, attributes);
            index += first.length > 0U ? first.length : 1U;
            column++;
            continue;
        }
        next = tuicon_utf8_next_grapheme(bytes, length, index);
        if (next <= index || next - index > TUICON_CELL_UTF8_CAPACITY) {
            tuicon_renderer_put(renderer, x + column, y, 0xfffdU,
                                foreground, background, attributes);
            index = next > index ? next : index + first.length;
            column++;
            continue;
        }
        width = tuicon_utf8_grapheme_width(bytes + index, next - index);
        if (width < 1) width = 1;
        if (width > 2 || width > limit - column) break;
        if (next - index == 1U && bytes[index] <= 0x7eU) {
            tuicon_renderer_put(renderer, x + column, y, bytes[index],
                                foreground, background, attributes);
        } else {
            if (!tuicon_renderer_put_utf8(
                    renderer, x + column, y, bytes + index, next - index, width,
                    foreground, background, attributes)) {
                return;
            }
        }
        index = next;
        column += width;
    }
}

void tuicon_ui_fill(TuiconRenderer *renderer, TuiconRect rectangle, uint8_t foreground,
                    uint8_t background) {
    int x, y;
    for (y = rectangle.y; y < rectangle.y + rectangle.height; y++) {
        for (x = rectangle.x; x < rectangle.x + rectangle.width; x++) {
            tuicon_renderer_put(renderer, x, y, ' ', foreground, background, TUICON_ATTR_NONE);
        }
    }
}

void tuicon_ui_box(TuiconRenderer *renderer, TuiconRect rectangle, const char *title,
                   bool focused) {
    int x, y;
    uint8_t foreground = focused ? TUICON_COLOR_CYAN : TUICON_COLOR_MUTED;
    uint8_t attributes = focused ? TUICON_ATTR_BOLD : TUICON_ATTR_NONE;
    if (rectangle.width < 4 || rectangle.height < 3) return;
    tuicon_ui_fill(renderer, rectangle, TUICON_COLOR_TEXT, TUICON_COLOR_PANEL_BG);
    for (x = rectangle.x + 1; x < rectangle.x + rectangle.width - 1; x++) {
        tuicon_renderer_put(renderer, x, rectangle.y, TUICON_BOX_HORIZONTAL, foreground, TUICON_COLOR_PANEL_BG, attributes);
        tuicon_renderer_put(renderer, x, rectangle.y + rectangle.height - 1, TUICON_BOX_HORIZONTAL, foreground,
                            TUICON_COLOR_PANEL_BG, attributes);
    }
    for (y = rectangle.y + 1; y < rectangle.y + rectangle.height - 1; y++) {
        tuicon_renderer_put(renderer, rectangle.x, y, TUICON_BOX_VERTICAL, foreground, TUICON_COLOR_PANEL_BG, attributes);
        tuicon_renderer_put(renderer, rectangle.x + rectangle.width - 1, y, TUICON_BOX_VERTICAL, foreground,
                            TUICON_COLOR_PANEL_BG, attributes);
    }
    tuicon_renderer_put(renderer, rectangle.x, rectangle.y, TUICON_BOX_TOP_LEFT, foreground, TUICON_COLOR_PANEL_BG, attributes);
    tuicon_renderer_put(renderer, rectangle.x + rectangle.width - 1, rectangle.y, TUICON_BOX_TOP_RIGHT, foreground,
                        TUICON_COLOR_PANEL_BG, attributes);
    tuicon_renderer_put(renderer, rectangle.x, rectangle.y + rectangle.height - 1, TUICON_BOX_BOTTOM_LEFT, foreground,
                        TUICON_COLOR_PANEL_BG, attributes);
    tuicon_renderer_put(renderer, rectangle.x + rectangle.width - 1, rectangle.y + rectangle.height - 1,
                        TUICON_BOX_BOTTOM_RIGHT, foreground, TUICON_COLOR_PANEL_BG, attributes);
    tuicon_ui_text(renderer, rectangle.x + 2, rectangle.y, rectangle.width - 4, title, foreground,
                   TUICON_COLOR_PANEL_BG, attributes);
}

static TuiconRect tuicon_ui_footer_button(TuiconRect modal, int x, int width) {
    return (TuiconRect){ modal.x + x, modal.y + modal.height - 2, width, 1 };
}

static TuiconRect tuicon_ui_cancel_button(TuiconRect modal) {
    return tuicon_ui_footer_button(modal, modal.width - 12, 10);
}

static bool tuicon_ui_hit_footer_button(TuiconRect modal, int x, int width,
                                        int mouse_x, int mouse_y) {
    TuiconRect button = tuicon_ui_footer_button(modal, x, width);
    return tuicon_ui_hit(&button, mouse_x, mouse_y);
}

static void tuicon_ui_render_button(TuiconRenderer *renderer, TuiconRect button,
                                    const char *label) {
    tuicon_ui_text(renderer, button.x, button.y, button.width, label,
                   TUICON_COLOR_CYAN, TUICON_COLOR_PANEL_BG,
                   TUICON_ATTR_REVERSE);
}

static TuiconRect tuicon_ui_capture_log_modal(const TuiconUi *ui) {
    int columns = ui->layout.status.width;
    int rows = ui->layout.status.y + ui->layout.status.height;
    return (TuiconRect){ columns / 4, rows / 4, columns / 2, rows / 2 };
}

static TuiconRect tuicon_ui_help_modal(const TuiconUi *ui) {
    int columns = ui->layout.status.width;
    int rows = ui->layout.status.y + ui->layout.status.height;
    return (TuiconRect){ columns / 6, rows / 5, columns * 2 / 3,
                         rows * 3 / 5 };
}

static const char *tuicon_ui_parity_name(TuiconParity parity) {
    return parity == TUICON_PARITY_EVEN ? "Even" : parity == TUICON_PARITY_ODD ? "Odd" : "None";
}

static const char *tuicon_ui_flow_name(TuiconFlowControl flow) {
    return flow == TUICON_FLOW_SOFTWARE ? "Software" : flow == TUICON_FLOW_HARDWARE ? "Hardware" : "None";
}

static const char *tuicon_ui_setting_name(unsigned setting_index) {
    static const char *const names[] = {
        "Baud rate", "Data bits", "Parity", "Stop bits", "Flow control", "DTR / RTS", "Text wrap", "Input cursor"
    };
    return setting_index < sizeof(names) / sizeof(names[0]) ? names[setting_index] : "Setting";
}

static size_t tuicon_ui_setting_options(unsigned setting_index, const char *options[], size_t capacity) {
    static const char *const baud[] = { "50", "75", "110", "134", "150", "200", "300", "600", "1200", "1800",
                                        "2400", "4800", "9600", "19200", "38400", "57600", "115200", "230400",
                                        "460800", "921600", "Custom..." };
    static const char *const data_bits[] = { "5", "6", "7", "8" };
    static const char *const parity[] = { "None", "Even", "Odd" };
    static const char *const stop_bits[] = { "1", "2" };
    static const char *const flow[] = { "None", "Software (XON/XOFF)", "Hardware (RTS/CTS)" };
    static const char *const modem[] = { "DTR Off, RTS Off", "DTR On, RTS Off", "DTR Off, RTS On", "DTR On, RTS On" };
    static const char *const wrap[] = { "On", "Off" };
    static const char *const cursor[] = { "Block", "Underline" };
    const char *const *values = NULL;
    size_t count = 0U, index;
    switch (setting_index) {
    case 0U: values = baud; count = sizeof(baud) / sizeof(baud[0]); break;
    case 1U: values = data_bits; count = sizeof(data_bits) / sizeof(data_bits[0]); break;
    case 2U: values = parity; count = sizeof(parity) / sizeof(parity[0]); break;
    case 3U: values = stop_bits; count = sizeof(stop_bits) / sizeof(stop_bits[0]); break;
    case 4U: values = flow; count = sizeof(flow) / sizeof(flow[0]); break;
    case 5U: values = modem; count = sizeof(modem) / sizeof(modem[0]); break;
    case 6U: values = wrap; count = sizeof(wrap) / sizeof(wrap[0]); break;
    case 7U: values = cursor; count = sizeof(cursor) / sizeof(cursor[0]); break;
    default: break;
    }
    if (options == NULL) return count;
    if (count > capacity) count = capacity;
    for (index = 0U; index < count; index++) options[index] = values[index];
    return count;
}

static void tuicon_ui_keep_choice_visible(TuiconUi *ui) {
    int available_rows;
    if (ui == NULL) return;
    available_rows = ui->layout.settings_choice_popup.height - 4;
    if (available_rows <= 0) return;
    if (ui->setting_choice < ui->setting_choice_scroll) ui->setting_choice_scroll = ui->setting_choice;
    else if (ui->setting_choice >= ui->setting_choice_scroll + (unsigned)available_rows) {
        ui->setting_choice_scroll = ui->setting_choice - (unsigned)available_rows + 1U;
    }
}

static void tuicon_ui_text_view(TuiconRenderer *renderer, const TuiconBuffer *buffer, TuiconRect rectangle,
                                size_t scroll_offset, bool wrap_text, const TuiconUi *ui,
                                int *cursor_x, int *cursor_y) {
    uint8_t bytes[4096];
    size_t visible, take, index, start;
    int x, y, right, bottom;
    if (cursor_x != NULL) *cursor_x = rectangle.x + 2;
    if (cursor_y != NULL) *cursor_y = rectangle.y + 2;
    if (rectangle.width < 8 || rectangle.height < 4) return;
    right = rectangle.x + rectangle.width - 2; bottom = rectangle.y + rectangle.height - 1;
    visible = (size_t)(right - rectangle.x - 1) * (size_t)(bottom - rectangle.y - 2);
    if (visible > sizeof(bytes)) visible = sizeof(bytes);
    take = buffer->length < visible ? buffer->length : visible;
    if (scroll_offset > buffer->length - take) scroll_offset = buffer->length - take;
    start = buffer->length - take - scroll_offset;
    (void)tuicon_buffer_peek(buffer, start, bytes, take);
    if (take == 0U) {
        tuicon_ui_text(renderer, rectangle.x + 2, rectangle.y + 2, rectangle.width - 4,
                       "No serial data yet. Focus this panel to type directly.", TUICON_COLOR_MUTED,
                       TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        return;
    }
    x = rectangle.x + 2; y = rectangle.y + 2;
    for (index = 0U; index < take && y < bottom;) {
        uint8_t value = bytes[index];
        uint32_t glyph;
        size_t consumed;
        uint8_t attributes;
        if (value == '\r') { x = rectangle.x + 2; index++; continue; }
        if (value == '\n') { x = rectangle.x + 2; y++; index++; continue; }
        if (value == '\b' || value == 0x7fU) { if (x > rectangle.x + 2) x--; index++; continue; }
        if (value == '\t') {
            do { tuicon_renderer_put(renderer, x++, y, ' ', TUICON_COLOR_DEFAULT, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE); }
            while (x < right && (x - (rectangle.x + 2)) % 4 != 0);
            if (wrap_text && x >= right) { x = rectangle.x + 2; y++; }
            index++;
            continue;
        }
        consumed = tuicon_ui_utf8_decode(bytes + index, take - index, &glyph);
        if (consumed == 0U) return;
        attributes = ui != NULL && ui->selection_active && start + index < ui->selection_end &&
                     start + index + consumed > ui->selection_start ? TUICON_ATTR_REVERSE : TUICON_ATTR_NONE;
        tuicon_renderer_put(renderer, x, y, glyph,
                            TUICON_COLOR_DEFAULT, TUICON_COLOR_PANEL_BG, attributes);
        index += consumed;
        x++;
        if (wrap_text && x >= right) { x = rectangle.x + 2; y++; }
        if (!wrap_text && x >= right) break;
    }
    if (x >= right) x = right - 1;
    if (y >= bottom) y = bottom - 1;
    if (cursor_x != NULL) *cursor_x = x;
    if (cursor_y != NULL) *cursor_y = y;
}

static uint32_t tuicon_ui_vt_color(uint32_t color, bool foreground) {
    if (color == TUICON_VT_COLOR_DEFAULT) return foreground ? TUICON_COLOR_DEFAULT : TUICON_COLOR_PANEL_BG;
    return color;
}

static bool tuicon_ui_terminal_cell_selected(const TuiconUi *ui, TuiconRect rectangle,
                                             int columns, int rows, int x, int y) {
    int left = rectangle.x + 2;
    int top = rectangle.y + 2;
    int anchor_x, anchor_y, current_x, current_y;
    size_t anchor, current, position;
    if (ui == NULL || !ui->selection_active || (!ui->selection_dragging && !ui->selection_moved) ||
        columns <= 0 || rows <= 0 || x < 0 || y < 0 || x >= columns || y >= rows) return false;
    anchor_x = ui->selection_anchor_x - left; anchor_y = ui->selection_anchor_y - top;
    current_x = ui->selection_mouse_x - left; current_y = ui->selection_mouse_y - top;
    if (anchor_x < 0) anchor_x = 0; else if (anchor_x >= columns) anchor_x = columns - 1;
    if (anchor_y < 0) anchor_y = 0; else if (anchor_y >= rows) anchor_y = rows - 1;
    if (current_x < 0) current_x = 0; else if (current_x >= columns) current_x = columns - 1;
    if (current_y < 0) current_y = 0; else if (current_y >= rows) current_y = rows - 1;
    anchor = (size_t)anchor_y * (size_t)columns + (size_t)anchor_x;
    current = (size_t)current_y * (size_t)columns + (size_t)current_x;
    position = (size_t)y * (size_t)columns + (size_t)x;
    if (anchor > current) { size_t temporary = anchor; anchor = current; current = temporary; }
    return position >= anchor && position <= current;
}

static void tuicon_ui_terminal_view(TuiconRenderer *renderer, const TuiconTerminalEmulator *emulator,
                                    TuiconRect rectangle, const TuiconUi *ui, int *cursor_x, int *cursor_y) {
    int columns = rectangle.width - 4;
    int rows = rectangle.height - 3;
    int x, y;
    if (cursor_x != NULL) *cursor_x = rectangle.x + 2;
    if (cursor_y != NULL) *cursor_y = rectangle.y + 2;
    if (renderer == NULL || emulator == NULL || columns <= 0 || rows <= 0) return;
    if (columns > emulator->columns) columns = emulator->columns;
    if (rows > emulator->rows) rows = emulator->rows;
    for (y = 0; y < rows; y++) {
        for (x = 0; x < columns; x++) {
            const TuiconVtCell *cell = tuicon_terminal_emulator_view_cell(emulator, x, y);
            if (cell != NULL) {
                uint32_t glyph = cell->glyph;
                uint8_t attributes = cell->attributes;
                if (tuicon_ui_terminal_cell_selected(ui, rectangle, columns, rows, x, y)) {
                    if (glyph == 0U) glyph = ' ';
                    attributes |= TUICON_ATTR_REVERSE;
                }
                tuicon_renderer_put(renderer, rectangle.x + 2 + x, rectangle.y + 2 + y, glyph,
                                    tuicon_ui_vt_color(cell->foreground, true),
                                    tuicon_ui_vt_color(cell->background, false), attributes);
            }
        }
    }
    if (cursor_x != NULL && emulator->cursor_x >= 0 && emulator->cursor_x < columns) {
        *cursor_x = rectangle.x + 2 + emulator->cursor_x;
    }
    if (cursor_y != NULL && emulator->cursor_y >= 0 && emulator->cursor_y < rows) {
        *cursor_y = rectangle.y + 2 + emulator->cursor_y;
    }
}

bool tuicon_ui_terminal_selection_range(const TuiconUi *ui, const TuiconBuffer *buffer, int mouse_x, int mouse_y,
                                        size_t *start, size_t *end) {
    uint8_t bytes[4096];
    size_t visible, take, index, first;
    int x, y, right, bottom;
    if (ui == NULL || buffer == NULL || start == NULL || end == NULL || ui->layout.terminal.width < 8 ||
        ui->layout.terminal.height < 4 || ui->hex_open) return false;
    right = ui->layout.terminal.x + ui->layout.terminal.width - 2;
    bottom = ui->layout.terminal.y + ui->layout.terminal.height - 1;
    visible = (size_t)(right - ui->layout.terminal.x - 1) * (size_t)(bottom - ui->layout.terminal.y - 2);
    if (visible > sizeof(bytes)) visible = sizeof(bytes);
    take = buffer->length < visible ? buffer->length : visible;
    if (ui->scroll_offset > buffer->length - take) return false;
    first = buffer->length - take - ui->scroll_offset;
    (void)tuicon_buffer_peek(buffer, first, bytes, take);
    x = ui->layout.terminal.x + 2; y = ui->layout.terminal.y + 2;
    for (index = 0U; index < take && y < bottom;) {
        uint8_t value = bytes[index];
        size_t consumed;
        if (value == '\r') { x = ui->layout.terminal.x + 2; index++; continue; }
        if (value == '\n') { x = ui->layout.terminal.x + 2; y++; index++; continue; }
        if (value == '\b' || value == 0x7fU) { if (x > ui->layout.terminal.x + 2) x--; index++; continue; }
        if (value == '\t') {
            if (mouse_y == y && mouse_x >= x && mouse_x < x + 4 && mouse_x < right) {
                *start = first + index; *end = *start + 1U; return true;
            }
            do { x++; } while (x < right && (x - (ui->layout.terminal.x + 2)) % 4 != 0);
            if (ui->wrap_text && x >= right) { x = ui->layout.terminal.x + 2; y++; }
            index++;
            continue;
        }
        {
            uint32_t glyph;
            consumed = tuicon_ui_utf8_decode(bytes + index, take - index, &glyph);
            (void)glyph;
        }
        if (consumed == 0U) return false;
        if (mouse_x == x && mouse_y == y) {
            *start = first + index; *end = *start + consumed; return true;
        }
        index += consumed;
        x++;
        if (ui->wrap_text && x >= right) { x = ui->layout.terminal.x + 2; y++; }
        if (!ui->wrap_text && x >= right) break;
    }
    return false;
}

static void tuicon_ui_hexdump(TuiconRenderer *renderer, const TuiconBuffer *buffer, TuiconRect rectangle,
                              size_t scroll_offset) {
    uint8_t bytes[256];
    size_t take, start, row;
    char line[160];
    int rows = rectangle.height - 4;
    if (rows <= 0) return;
    take = (size_t)rows * 16U;
    if (take > sizeof(bytes)) take = sizeof(bytes);
    if (take > buffer->length) take = buffer->length;
    if (scroll_offset > buffer->length - take) scroll_offset = buffer->length - take;
    start = buffer->length - take - scroll_offset;
    (void)tuicon_buffer_peek(buffer, start, bytes, take);
    for (row = 0U; row * 16U < take; row++) {
        size_t column, used = 0U, count = take - row * 16U;
        if (count > 16U) count = 16U;
        (void)snprintf(line, sizeof(line), "%08zx  ", start + row * 16U);
        used = strlen(line);
        for (column = 0U; column < 16U; column++) {
            if (column < count) (void)snprintf(line + used, sizeof(line) - used, "%02X ", bytes[row * 16U + column]);
            else (void)snprintf(line + used, sizeof(line) - used, "   ");
            used += 3U;
        }
        if (used + 2U < sizeof(line)) line[used++] = '|';
        for (column = 0U; column < count && used + 2U < sizeof(line); column++) {
            uint8_t value = bytes[row * 16U + column]; line[used++] = value >= 0x20U && value <= 0x7eU ? (char)value : '.';
        }
        if (used + 1U < sizeof(line)) line[used++] = '|';
        line[used] = '\0';
        tuicon_ui_text(renderer, rectangle.x + 2, rectangle.y + 2 + (int)row, rectangle.width - 4, line,
                       TUICON_COLOR_GREEN, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
    }
}

static void tuicon_ui_queue_terminal_input(TuiconUi *ui, const uint8_t *data, size_t length) {
    if (length > sizeof(ui->terminal_input)) length = sizeof(ui->terminal_input);
    memcpy(ui->terminal_input, data, length);
    ui->terminal_input_length = length;
}

static unsigned tuicon_ui_terminal_modifier_code(unsigned modifiers) {
    unsigned code = 1U;
    if ((modifiers & TUICON_MODIFIER_SHIFT) != 0U) code += 1U;
    if ((modifiers & TUICON_MODIFIER_ALT) != 0U) code += 2U;
    if ((modifiers & TUICON_MODIFIER_CTRL) != 0U) code += 4U;
    return code;
}

static int tuicon_ui_text_prefix_columns(const char *text, int limit,
                                         size_t *byte_length) {
    const uint8_t *bytes = (const uint8_t *)text;
    size_t index = 0U, length;
    int columns = 0;
    if (byte_length != NULL) *byte_length = 0U;
    if (text == NULL || limit <= 0) return 0;
    length = strlen(text);
    while (index < length && columns < limit) {
        TuiconUtf8Codepoint first =
            tuicon_utf8_decode(bytes + index, length - index);
        size_t next;
        int width;
        if (!first.valid || first.value < 0x20U ||
            (first.value >= 0x7fU && first.value <= 0x9fU)) {
            index += first.length > 0U ? first.length : 1U;
            columns++;
            continue;
        }
        next = tuicon_utf8_next_grapheme(bytes, length, index);
        if (next <= index || next - index > TUICON_CELL_UTF8_CAPACITY) {
            index = next > index ? next : index + first.length;
            columns++;
            continue;
        }
        width = tuicon_utf8_grapheme_width(bytes + index, next - index);
        if (width < 1) width = 1;
        if (width > 2 || width > limit - columns) break;
        index = next;
        columns += width;
    }
    if (byte_length != NULL) *byte_length = index;
    return columns;
}

static int tuicon_ui_tab_label_width(const TuiconTabLabel *tab) {
    int title_width;
    if (tab == NULL || tab->title == NULL) return 0;
    title_width = tuicon_ui_text_prefix_columns(
        tab->title, TUICON_TAB_MAX_WIDTH, NULL);
    if (title_width > TUICON_TAB_MAX_WIDTH - TUICON_TAB_FIXED_WIDTH) {
        title_width = TUICON_TAB_MAX_WIDTH - TUICON_TAB_FIXED_WIDTH;
    }
    return title_width + TUICON_TAB_FIXED_WIDTH;
}

static void tuicon_ui_render_tab_label(
    TuiconRenderer *renderer, TuiconRect rectangle,
    const TuiconTabLabel *tab, bool active) {
    char prefix[5];
    char state = tab->dirty ? '!' : tab->connected ? '*' : ' ';
    char kind = tab->kind_marker != '\0' ? tab->kind_marker : 'S';
    uint8_t background =
        active ? TUICON_COLOR_STATUS_BG : TUICON_COLOR_BLUE_BG;
    uint8_t attributes = active ? TUICON_ATTR_BOLD : TUICON_ATTR_NONE;
    int title_limit = rectangle.width - TUICON_TAB_FIXED_WIDTH;
    int title_width;
    (void)snprintf(prefix, sizeof(prefix), "[%c%c ", kind, state);
    tuicon_ui_fill(renderer, rectangle, TUICON_COLOR_TEXT, background);
    tuicon_ui_text(renderer, rectangle.x, rectangle.y, 4, prefix,
                   TUICON_COLOR_TEXT, background, attributes);
    if (title_limit > 0) {
        title_width = tuicon_ui_text_prefix_columns(
            tab->title, TUICON_TAB_MAX_WIDTH, NULL);
        if (title_width <= title_limit) {
            tuicon_ui_text(renderer, rectangle.x + 4, rectangle.y,
                           title_limit, tab->title, TUICON_COLOR_TEXT,
                           background, attributes);
        } else if (title_limit >= TUICON_TAB_ELLIPSIS_WIDTH) {
            int prefix_limit =
                title_limit - TUICON_TAB_ELLIPSIS_WIDTH;
            int used = tuicon_ui_text_prefix_columns(
                tab->title, prefix_limit, NULL);
            tuicon_ui_text(renderer, rectangle.x + 4, rectangle.y,
                           prefix_limit, tab->title, TUICON_COLOR_TEXT,
                           background, attributes);
            tuicon_ui_text(
                renderer, rectangle.x + 4 + used, rectangle.y,
                TUICON_TAB_ELLIPSIS_WIDTH, "...", TUICON_COLOR_TEXT,
                background, attributes);
        }
    }
    if (rectangle.width >= TUICON_TAB_FIXED_WIDTH) {
        tuicon_ui_text(renderer, rectangle.x + rectangle.width - 3,
                       rectangle.y, 3, " x]", TUICON_COLOR_TEXT,
                       background, attributes);
    }
    if ((tab->connected || tab->dirty) && rectangle.width > 3) {
        tuicon_renderer_put(
            renderer, rectangle.x + 2, rectangle.y, (uint32_t)state,
            tab->dirty ? TUICON_COLOR_YELLOW : TUICON_COLOR_GREEN,
            background, attributes);
    }
}

void tuicon_ui_render_tabs(TuiconUi *ui, TuiconRenderer *renderer, const TuiconTabLabel *tabs,
                           size_t tab_count, size_t active_tab) {
    int capacity, required = 0, x, right, new_button_x;
    size_t index, start = 0U;
    if (ui == NULL || renderer == NULL || tabs == NULL || tab_count == 0U) return;
    if (active_tab >= tab_count) active_tab = tab_count - 1U;
    memset(ui->layout.tabs, 0, sizeof(ui->layout.tabs));
    x = ui->layout.tab_bar.x;
    new_button_x = ui->layout.tab_bar.x + ui->layout.tab_bar.width - 5;
    right = new_button_x - 1;
    capacity = right - x;
    for (index = 0U; index <= active_tab; index++) {
        if (index > 0U) required++;
        required += tuicon_ui_tab_label_width(&tabs[index]);
    }
    while (start < active_tab &&
           required + (start > 0U ? 2 : 0) > capacity) {
        required -= tuicon_ui_tab_label_width(&tabs[start]) + 1;
        start++;
    }
    if (start > 0U && x < right) {
        tuicon_ui_text(renderer, x, ui->layout.tab_bar.y, 1, "<", TUICON_COLOR_YELLOW,
                       TUICON_COLOR_BLUE_BG, TUICON_ATTR_BOLD);
        x += 2;
    }
    for (index = start; index < tab_count && index < TUICON_UI_TAB_CAPACITY; index++) {
        int width = tuicon_ui_tab_label_width(&tabs[index]);
        bool clipped = false;
        if (x + width > right) {
            if (index != active_tab) {
                if (x < right) {
                    tuicon_ui_text(renderer, x, ui->layout.tab_bar.y, 1, ">",
                                   TUICON_COLOR_YELLOW,
                                   TUICON_COLOR_BLUE_BG, TUICON_ATTR_BOLD);
                }
                break;
            }
            width = right - x;
            if (width <= 0) break;
            clipped = true;
        }
        ui->layout.tabs[index] = (TuiconRect){ x, ui->layout.tab_bar.y, width, 1 };
        tuicon_ui_render_tab_label(
            renderer, ui->layout.tabs[index], &tabs[index],
            index == active_tab);
        x += width + 1;
        if (clipped) break;
    }
    /* A persistent high-contrast button prevents the add-tab affordance from
     * disappearing behind long tab labels or their overflow indicator. */
    ui->layout.tab_new = (TuiconRect){ new_button_x, ui->layout.tab_bar.y, 5, 1 };
    tuicon_ui_fill(renderer, ui->layout.tab_new, TUICON_COLOR_TEXT, TUICON_COLOR_STATUS_BG);
    tuicon_ui_text(renderer, new_button_x, ui->layout.tab_bar.y, 5, "  +  ", TUICON_COLOR_TEXT,
                   TUICON_COLOR_STATUS_BG, TUICON_ATTR_BOLD);
}

void tuicon_ui_render_new_tab_menu(const TuiconUi *ui, TuiconRenderer *renderer) {
    TuiconRect modal;
    if (ui == NULL || renderer == NULL || !ui->new_tab_menu_open) return;
    modal = (TuiconRect){
        renderer->columns / 2 - 20, renderer->rows / 2 - 5, 40, 10
    };
    if (modal.x < 1) modal.x = 1;
    if (modal.y < 2) modal.y = 2;
    if (modal.width > renderer->columns - 2) modal.width = renderer->columns - 2;
    if (modal.height > renderer->rows - 3) modal.height = renderer->rows - 3;
    tuicon_ui_box(renderer, modal, " New Tab ", true);
    tuicon_ui_text(renderer, modal.x + 3, modal.y + 2, modal.width - 6,
                   "[S] Serial terminal", TUICON_COLOR_CYAN,
                   TUICON_COLOR_PANEL_BG, TUICON_ATTR_REVERSE);
    tuicon_ui_text(renderer, modal.x + 3, modal.y + 4, modal.width - 6,
                   "[T] Text editor", TUICON_COLOR_GREEN,
                   TUICON_COLOR_PANEL_BG, TUICON_ATTR_REVERSE);
    tuicon_ui_text(renderer, modal.x + 3, modal.y + 6, modal.width - 6,
                   "[H] Binary HEX editor", TUICON_COLOR_YELLOW,
                   TUICON_COLOR_PANEL_BG, TUICON_ATTR_REVERSE);
    tuicon_ui_text(renderer, modal.x + 3, modal.y + modal.height - 2,
                   modal.width - 17, "Click an item or press S/T/H.",
                   TUICON_COLOR_TEXT, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
    tuicon_ui_render_button(
        renderer, tuicon_ui_cancel_button(modal), "[ Cancel ]");
}

TuiconAction tuicon_ui_new_tab_menu_action(TuiconUi *ui,
                                           const TuiconInputEvent *event) {
    int columns, rows;
    TuiconRect modal;
    if (ui == NULL || event == NULL || !ui->new_tab_menu_open) return ACTION_NONE;
    if (event->type == TUICON_INPUT_KEY) {
        if (event->key == TUICON_KEY_ESCAPE) {
            ui->new_tab_menu_open = false; return ACTION_NONE;
        }
        if (event->key == TUICON_KEY_PRINTABLE) {
            ui->new_tab_menu_open = false;
            if (event->byte == 's' || event->byte == 'S') return ACTION_NEW_TAB;
            if (event->byte == 't' || event->byte == 'T') return ACTION_NEW_TEXT_TAB;
            if (event->byte == 'h' || event->byte == 'H') return ACTION_NEW_HEX_TAB;
            ui->new_tab_menu_open = true;
        }
        return ACTION_NONE;
    }
    if (!event->mouse_pressed) return ACTION_NONE;
    columns = ui->layout.terminal.width + 2;
    rows = ui->layout.status.y + ui->layout.status.height;
    modal = (TuiconRect){ columns / 2 - 20, rows / 2 - 5, 40, 10 };
    if (modal.x < 1) modal.x = 1;
    if (modal.y < 2) modal.y = 2;
    if (modal.width > columns - 2) modal.width = columns - 2;
    if (modal.height > rows - 3) modal.height = rows - 3;
    if (!tuicon_ui_hit(&modal, event->mouse_x, event->mouse_y)) return ACTION_NONE;
    if (tuicon_ui_hit_footer_button(modal, modal.width - 12, 10,
                                    event->mouse_x, event->mouse_y)) {
        ui->new_tab_menu_open = false;
        return ACTION_NONE;
    }
    ui->new_tab_menu_open = false;
    if (event->mouse_y >= modal.y + 1 && event->mouse_y <= modal.y + 3) {
        return ACTION_NEW_TAB;
    }
    if (event->mouse_y >= modal.y + 4 && event->mouse_y <= modal.y + 5) {
        return ACTION_NEW_TEXT_TAB;
    }
    if (event->mouse_y >= modal.y + 6 && event->mouse_y <= modal.y + 7) {
        return ACTION_NEW_HEX_TAB;
    }
    ui->new_tab_menu_open = true;
    return ACTION_NONE;
}

static TuiconAction tuicon_ui_terminal_event(TuiconUi *ui, const TuiconTerminalEmulator *emulator,
                                              const TuiconInputEvent *event) {
    uint8_t sequence[8];
    if (event->key == TUICON_KEY_PRINTABLE || event->key == TUICON_KEY_PASTE) {
        tuicon_ui_queue_terminal_input(
            ui, event->text_length > 0U ? event->text : &event->byte,
            event->text_length > 0U ? event->text_length : 1U);
    } else if (event->key == TUICON_KEY_ENTER) {
        sequence[0] = '\r'; tuicon_ui_queue_terminal_input(ui, sequence, 1U);
    } else if (event->key == TUICON_KEY_BACKSPACE) {
        sequence[0] = 0x7fU; tuicon_ui_queue_terminal_input(ui, sequence, 1U);
    } else if (event->key == TUICON_KEY_TAB) {
        sequence[0] = '\t'; tuicon_ui_queue_terminal_input(ui, sequence, 1U);
    } else if (event->key == TUICON_KEY_ESCAPE) {
        sequence[0] = 0x1bU; tuicon_ui_queue_terminal_input(ui, sequence, 1U);
    } else if (event->key == TUICON_KEY_CONTROL) {
        sequence[0] = (uint8_t)event->control; tuicon_ui_queue_terminal_input(ui, sequence, 1U);
    } else if (event->key >= TUICON_KEY_F1 && event->key <= TUICON_KEY_F12) {
        static const uint8_t function_keys[][6] = {
            { 0x1bU, 'O', 'P', 0U, 0U, 0U }, { 0x1bU, 'O', 'Q', 0U, 0U, 0U },
            { 0x1bU, 'O', 'R', 0U, 0U, 0U }, { 0x1bU, 'O', 'S', 0U, 0U, 0U },
            { 0x1bU, '[', '1', '5', '~', 0U }, { 0x1bU, '[', '1', '7', '~', 0U },
            { 0x1bU, '[', '1', '8', '~', 0U }, { 0x1bU, '[', '1', '9', '~', 0U },
            { 0x1bU, '[', '2', '0', '~', 0U }, { 0x1bU, '[', '2', '1', '~', 0U },
            { 0x1bU, '[', '2', '3', '~', 0U }, { 0x1bU, '[', '2', '4', '~', 0U }
        };
        size_t key_index = (size_t)(event->key - TUICON_KEY_F1);
        size_t length = key_index < 4U ? 3U : 5U;
        tuicon_ui_queue_terminal_input(ui, function_keys[key_index], length);
    } else {
        sequence[0] = 0x1bU; sequence[1] = '[';
        if (event->key == TUICON_KEY_UP) sequence[2] = 'A';
        else if (event->key == TUICON_KEY_DOWN) sequence[2] = 'B';
        else if (event->key == TUICON_KEY_RIGHT) sequence[2] = 'C';
        else if (event->key == TUICON_KEY_LEFT) sequence[2] = 'D';
        else if (event->key == TUICON_KEY_HOME) sequence[2] = 'H';
        else if (event->key == TUICON_KEY_END) sequence[2] = 'F';
        else if (event->key == TUICON_KEY_DELETE || event->key == TUICON_KEY_INSERT) {
            sequence[2] = event->key == TUICON_KEY_DELETE ? '3' : '2';
            if (event->modifiers == TUICON_MODIFIER_NONE) {
                sequence[3] = '~'; tuicon_ui_queue_terminal_input(ui, sequence, 4U);
            } else {
                sequence[3] = ';'; sequence[4] = (uint8_t)('0' + tuicon_ui_terminal_modifier_code(event->modifiers));
                sequence[5] = '~'; tuicon_ui_queue_terminal_input(ui, sequence, 6U);
            }
            return ACTION_TERMINAL_INPUT;
        }
        else return ACTION_NONE;
        if (event->modifiers != TUICON_MODIFIER_NONE) {
            sequence[1] = '['; sequence[2] = '1'; sequence[3] = ';';
            sequence[4] = (uint8_t)('0' + tuicon_ui_terminal_modifier_code(event->modifiers));
            sequence[5] = event->key == TUICON_KEY_UP ? 'A' : event->key == TUICON_KEY_DOWN ? 'B' :
                          event->key == TUICON_KEY_RIGHT ? 'C' : event->key == TUICON_KEY_LEFT ? 'D' :
                          event->key == TUICON_KEY_HOME ? 'H' : 'F';
            tuicon_ui_queue_terminal_input(ui, sequence, 6U);
        } else {
            if (emulator != NULL && emulator->application_cursor_keys) sequence[1] = 'O';
            tuicon_ui_queue_terminal_input(ui, sequence, 3U);
        }
    }
    return ACTION_TERMINAL_INPUT;
}

void tuicon_ui_set_status(TuiconUi *ui, const char *message) {
    if (ui != NULL && message != NULL) (void)snprintf(ui->status, sizeof(ui->status), "%s", message);
}

TuiconAction tuicon_ui_input_action_for_terminal(TuiconUi *ui, const TuiconTerminalEmulator *emulator,
                                                 const TuiconInputEvent *event) {
    if (ui == NULL || event == NULL) return ACTION_NONE;
    if (ui->new_tab_menu_open) return tuicon_ui_new_tab_menu_action(ui, event);
    if (event->type == TUICON_INPUT_MOUSE) {
        if (event->mouse_wheel) {
            if (tuicon_ui_hit(&ui->layout.tab_bar,
                              event->mouse_x, event->mouse_y)) {
                return event->mouse_button == 0 ?
                       ACTION_SWITCH_TAB_PREVIOUS :
                       ACTION_SWITCH_TAB_NEXT;
            }
            if (ui->settings_choice_open) {
                size_t count = tuicon_ui_setting_options(
                    ui->setting_index, NULL, 0U);
                if (count > 0U) {
                    ui->setting_choice = event->mouse_button == 0 ?
                        (ui->setting_choice == 0U ? (unsigned)count - 1U :
                         ui->setting_choice - 1U) :
                        (ui->setting_choice + 1U) % (unsigned)count;
                    tuicon_ui_keep_choice_visible(ui);
                }
                return ACTION_NONE;
            }
            if (ui->settings_open) {
                return event->mouse_button == 0 ?
                       ACTION_SETTING_SELECT_PREVIOUS :
                       ACTION_SETTING_SELECT_NEXT;
            }
            if (ui->ports_open) {
                return event->mouse_button == 0 ?
                       ACTION_PORT_SELECT_PREVIOUS : ACTION_PORT_SELECT_NEXT;
            }
            return event->mouse_button == 0 ?
                   ACTION_SCROLL_UP : ACTION_SCROLL_DOWN;
        }
        if (ui->selection_dragging) {
            ui->selection_mouse_x = event->mouse_x;
            ui->selection_mouse_y = event->mouse_y;
            if (event->mouse_motion) return ACTION_SELECTION_UPDATE;
            if (!event->mouse_pressed) return ACTION_SELECTION_END;
        }
        if (!event->mouse_pressed) return ACTION_NONE;
        if (ui->help_open) {
            TuiconRect modal = tuicon_ui_help_modal(ui);
            return tuicon_ui_hit_footer_button(modal, modal.width - 12, 10,
                                               event->mouse_x, event->mouse_y) ?
                   ACTION_CLOSE_MODAL : ACTION_NONE;
        }
        if (ui->rename_open) {
            if (tuicon_ui_hit_footer_button(ui->layout.custom_baud_popup, 2, 9,
                                             event->mouse_x, event->mouse_y)) {
                return ACTION_APPLY_TAB_RENAME;
            }
            if (tuicon_ui_hit_footer_button(
                    ui->layout.custom_baud_popup,
                    ui->layout.custom_baud_popup.width - 12, 10,
                    event->mouse_x, event->mouse_y)) {
                return ACTION_CLOSE_TAB_CANCEL;
            }
            return ACTION_NONE;
        }
        if (ui->close_confirm_open) {
            if (tuicon_ui_hit_footer_button(ui->layout.custom_baud_popup, 2, 9,
                                             event->mouse_x, event->mouse_y)) {
                return ACTION_CLOSE_TAB_CONFIRM;
            }
            if (tuicon_ui_hit_footer_button(
                    ui->layout.custom_baud_popup,
                    ui->layout.custom_baud_popup.width - 12, 10,
                    event->mouse_x, event->mouse_y)) return ACTION_CLOSE_TAB_CANCEL;
            return ACTION_NONE;
        }
        if (ui->log_open) {
            TuiconRect modal = tuicon_ui_capture_log_modal(ui);
            if (tuicon_ui_hit_footer_button(modal, 2, 10,
                                             event->mouse_x, event->mouse_y)) {
                return ACTION_TOGGLE_LOGGING;
            }
            if (tuicon_ui_hit_footer_button(modal, 13, 10,
                                             event->mouse_x, event->mouse_y)) {
                return ACTION_TOGGLE_LOG_FORMAT;
            }
            if (tuicon_ui_hit_footer_button(modal, modal.width - 12, 10,
                                             event->mouse_x, event->mouse_y)) {
                return ACTION_TOGGLE_LOG_MENU;
            }
            return ACTION_NONE;
        }
        if (ui->settings_choice_open) {
            if (tuicon_ui_hit_footer_button(
                    ui->layout.settings_choice_popup,
                    ui->layout.settings_choice_popup.width - 12, 10,
                    event->mouse_x, event->mouse_y)) {
                return ACTION_OPEN_SETTING_CHOICES;
            }
            if (tuicon_ui_hit(&ui->layout.settings_choice_popup, event->mouse_x, event->mouse_y)) {
                size_t count = tuicon_ui_setting_options(ui->setting_index, NULL, 0U);
                int row = event->mouse_y - ui->layout.settings_choice_popup.y - 2 + (int)ui->setting_choice_scroll;
                if (row >= 0 && (size_t)row < count) {
                    ui->setting_choice = (unsigned)row;
                    return ACTION_APPLY_SETTING_CHOICE;
                }
            }
            return ACTION_NONE;
        }
        if (ui->custom_baud_open) {
            if (tuicon_ui_hit_footer_button(ui->layout.custom_baud_popup, 2, 9,
                                             event->mouse_x, event->mouse_y)) {
                return ACTION_APPLY_CUSTOM_BAUD;
            }
            if (tuicon_ui_hit_footer_button(
                    ui->layout.custom_baud_popup,
                    ui->layout.custom_baud_popup.width - 12, 10,
                    event->mouse_x, event->mouse_y)) return ACTION_OPEN_CUSTOM_BAUD;
            return ACTION_NONE;
        }
        if (ui->hex_open) {
            if (tuicon_ui_hit_footer_button(ui->layout.custom_baud_popup, 2, 8,
                                             event->mouse_x, event->mouse_y)) {
                return ACTION_SEND_HEX;
            }
            if (tuicon_ui_hit_footer_button(
                    ui->layout.custom_baud_popup,
                    ui->layout.custom_baud_popup.width - 12, 10,
                    event->mouse_x, event->mouse_y)) return ACTION_TOGGLE_HEX;
            return ACTION_NONE;
        }
        if (ui->batch_send_open) {
            int columns = ui->layout.status.width;
            int rows = ui->layout.status.y + ui->layout.status.height;
            TuiconRect modal = { columns / 8, rows / 5, columns * 3 / 4,
                                 rows * 3 / 5 };
            if (tuicon_ui_hit_footer_button(modal, 2, 8,
                                             event->mouse_x, event->mouse_y)) return ACTION_SEND;
            if (tuicon_ui_hit_footer_button(modal, modal.width - 12, 10,
                                             event->mouse_x, event->mouse_y)) {
                return ACTION_TOGGLE_BATCH_SEND;
            }
            return ACTION_NONE;
        }
        if (tuicon_ui_hit(&ui->layout.tab_new, event->mouse_x, event->mouse_y)) {
            return ACTION_NEW_TAB_MENU;
        }
        for (size_t tab_index = 0U; tab_index < TUICON_UI_TAB_CAPACITY; tab_index++) {
            if (tuicon_ui_hit(&ui->layout.tabs[tab_index], event->mouse_x, event->mouse_y)) {
                ui->tab_target = (unsigned)tab_index;
                return event->mouse_x >= ui->layout.tabs[tab_index].x + ui->layout.tabs[tab_index].width - 2
                           ? ACTION_CLOSE_TAB_REQUEST : ACTION_SELECT_TAB;
            }
        }
        if (ui->ports_open && tuicon_ui_hit_footer_button(
                ui->layout.ports_popup,
                ui->layout.ports_popup.width - 12, 10,
                event->mouse_x, event->mouse_y)) {
            return ACTION_TOGGLE_PORTS;
        } else if (ui->settings_open && tuicon_ui_hit_footer_button(
                       ui->layout.settings_popup,
                       ui->layout.settings_popup.width - 12, 10,
                       event->mouse_x, event->mouse_y)) {
            return ACTION_TOGGLE_SETTINGS;
        } else if (ui->ports_open && tuicon_ui_hit(&ui->layout.ports_popup, event->mouse_x, event->mouse_y)) {
            int row = event->mouse_y - ui->layout.ports_popup.y - 1;
            if (row >= 0 && (size_t)row < ui->port_count) {
                ui->selected_port = (size_t)row;
                ui->focus = TUICON_FOCUS_PORTS;
                return ACTION_CONNECT_TOGGLE;
            }
            ui->focus = TUICON_FOCUS_PORTS;
        } else if (ui->settings_open && tuicon_ui_hit(&ui->layout.settings_popup, event->mouse_x, event->mouse_y)) {
            int row = event->mouse_y - ui->layout.settings_popup.y - 2;
            if (row >= 0 && row < TUICON_UI_SETTING_COUNT) {
                ui->setting_index = (unsigned)row;
                ui->focus = TUICON_FOCUS_CONNECTION;
                return ACTION_OPEN_SETTING_CHOICES;
            }
            ui->focus = TUICON_FOCUS_CONNECTION;
        } else if (tuicon_ui_hit(&ui->layout.top_ports, event->mouse_x, event->mouse_y)) {
            return ACTION_TOGGLE_PORTS;
        } else if (tuicon_ui_hit(&ui->layout.top_settings, event->mouse_x, event->mouse_y)) {
            return ACTION_TOGGLE_SETTINGS;
        } else if (ui->ports_open && tuicon_ui_hit(&ui->layout.top_refresh, event->mouse_x, event->mouse_y)) {
            return ACTION_REFRESH_PORTS;
        } else if (tuicon_ui_hit(&ui->layout.top_hex, event->mouse_x, event->mouse_y)) {
            return ACTION_TOGGLE_HEX;
        } else if (tuicon_ui_hit(&ui->layout.top_log, event->mouse_x, event->mouse_y)) {
            return ACTION_TOGGLE_LOG_MENU;
        } else if (tuicon_ui_hit(&ui->layout.terminal, event->mouse_x, event->mouse_y)) {
            ui->focus = TUICON_FOCUS_TERMINAL;
            if (!ui->hex_open) {
                ui->selection_anchor_x = event->mouse_x;
                ui->selection_anchor_y = event->mouse_y;
                ui->selection_mouse_x = event->mouse_x;
                ui->selection_mouse_y = event->mouse_y;
                ui->selection_dragging = true;
                ui->selection_moved = false;
                return ACTION_SELECTION_BEGIN;
            }
        }
        return ACTION_NONE;
    }
    if (ui->rename_open) {
        if (event->key == TUICON_KEY_ESCAPE) return ACTION_CLOSE_TAB_CANCEL;
        if (event->key == TUICON_KEY_ENTER) return ACTION_APPLY_TAB_RENAME;
        if ((event->key == TUICON_KEY_PRINTABLE || event->key == TUICON_KEY_PASTE) && event->byte >= 0x20U && event->byte <= 0x7eU &&
            ui->rename_length + 1U < sizeof(ui->rename)) {
            ui->rename[ui->rename_length++] = (char)event->byte;
            ui->rename[ui->rename_length] = '\0';
        }
        if (event->key == TUICON_KEY_BACKSPACE && ui->rename_length > 0U) {
            ui->rename[--ui->rename_length] = '\0';
        }
        return ACTION_NONE;
    }
    if (ui->close_confirm_open) {
        if (event->key == TUICON_KEY_ESCAPE) return ACTION_CLOSE_TAB_CANCEL;
        if (event->key == TUICON_KEY_ENTER) return ACTION_CLOSE_TAB_CONFIRM;
        return ACTION_NONE;
    }

    /* Menu shortcuts stay available while a normal panel is open. */
    if (event->key == TUICON_KEY_F1) return ui->help_open ? ACTION_CLOSE_MODAL : ACTION_SHOW_HELP;
    if (event->key == TUICON_KEY_F2) { ui->help_open = false; return ACTION_TOGGLE_PORTS; }
    if (event->key == TUICON_KEY_F3) { ui->help_open = false; return ACTION_TOGGLE_SETTINGS; }
    if (event->key == TUICON_KEY_F4) { ui->help_open = false; return ACTION_TOGGLE_HEX; }
    if (event->key == TUICON_KEY_F5 && ui->ports_open) return ACTION_REFRESH_PORTS;
    if (event->key == TUICON_KEY_F6) { ui->help_open = false; return ACTION_TOGGLE_LOG_MENU; }
    if (event->key == TUICON_KEY_F7) { ui->help_open = false; return ACTION_RENAME_TAB; }
    if (event->key == TUICON_KEY_F8) return ACTION_SWITCH_TAB_PREVIOUS;
    if (event->key == TUICON_KEY_F9) return ACTION_SWITCH_TAB_NEXT;
    if (ui->help_open) {
        return event->key == TUICON_KEY_ESCAPE || event->key == TUICON_KEY_ENTER ? ACTION_CLOSE_MODAL : ACTION_NONE;
    }
    if (event->key == TUICON_KEY_CONTROL) {
        switch (event->control) {
        case 17: return ACTION_QUIT;
        case 15: return ACTION_CONNECT_TOGGLE;
        case 12: return ACTION_CLEAR_VIEW;
        case 11: return ACTION_CLEAR_VIEW;
        case 19: return ACTION_TOGGLE_BATCH_SEND;
        case 14: return ACTION_NEW_TEXT_TAB;
        case 20: return ACTION_NEW_TAB;
        case 23: ui->tab_target = TUICON_UI_TAB_CAPACITY; return ACTION_CLOSE_TAB_REQUEST;
        case 3: return ACTION_COPY_SELECTION;
        case 22: return ACTION_PASTE_SELECTION;
        case 18: return ACTION_FORCE_REDRAW;
        default: break;
        }
    }
    if (ui->batch_send_open) {
        if (event->key == TUICON_KEY_ESCAPE) return ACTION_TOGGLE_BATCH_SEND;
        if (event->key == TUICON_KEY_ENTER) return ACTION_SEND;
        if ((event->key == TUICON_KEY_PRINTABLE || event->key == TUICON_KEY_PASTE) &&
            ui->editor_length + 1U < sizeof(ui->editor)) {
            ui->editor[ui->editor_length++] = (char)event->byte;
            ui->editor_cursor = ui->editor_length;
            ui->editor[ui->editor_length] = '\0';
        } else if ((event->key == TUICON_KEY_PRINTABLE || event->key == TUICON_KEY_PASTE) &&
                   ui->editor_length + 1U >= sizeof(ui->editor)) {
            tuicon_ui_set_status(ui, "Batch buffer limit reached (1023 bytes).");
        }
        if (event->key == TUICON_KEY_BACKSPACE && ui->editor_length > 0U) {
            ui->editor[--ui->editor_length] = '\0'; ui->editor_cursor = ui->editor_length;
        }
        return ACTION_NONE;
    }
    if (ui->hex_open) {
        if (event->key == TUICON_KEY_ESCAPE) return ACTION_TOGGLE_HEX;
        if (event->key == TUICON_KEY_ENTER) return ACTION_SEND_HEX;
        if (event->key == TUICON_KEY_PAGE_UP) return ACTION_SCROLL_UP;
        if (event->key == TUICON_KEY_PAGE_DOWN) return ACTION_SCROLL_DOWN;
        if (event->key == TUICON_KEY_END) return ACTION_SCROLL_END;
        if ((event->key == TUICON_KEY_PRINTABLE || event->key == TUICON_KEY_PASTE) &&
            ui->hex_editor_length + 1U < sizeof(ui->hex_editor)) {
            ui->hex_editor[ui->hex_editor_length++] = (char)event->byte;
            ui->hex_editor[ui->hex_editor_length] = '\0';
        }
        if (event->key == TUICON_KEY_BACKSPACE && ui->hex_editor_length > 0U) {
            ui->hex_editor[--ui->hex_editor_length] = '\0';
        }
        return ACTION_NONE;
    }
    if (ui->log_open) {
        if (event->key == TUICON_KEY_ESCAPE || event->key == TUICON_KEY_F6) return ACTION_TOGGLE_LOG_MENU;
        if (event->key == TUICON_KEY_ENTER) return ACTION_TOGGLE_LOGGING;
        if (event->key == TUICON_KEY_LEFT || event->key == TUICON_KEY_RIGHT) return ACTION_TOGGLE_LOG_FORMAT;
        return ACTION_NONE;
    }
    if (ui->custom_baud_open) {
        if (event->key == TUICON_KEY_ESCAPE) return ACTION_OPEN_CUSTOM_BAUD;
        if (event->key == TUICON_KEY_ENTER) return ACTION_APPLY_CUSTOM_BAUD;
        if ((event->key == TUICON_KEY_PRINTABLE || event->key == TUICON_KEY_PASTE) && event->byte >= '0' && event->byte <= '9' &&
            ui->custom_baud_length + 1U < sizeof(ui->custom_baud)) {
            ui->custom_baud[ui->custom_baud_length++] = (char)event->byte;
            ui->custom_baud[ui->custom_baud_length] = '\0';
        }
        if (event->key == TUICON_KEY_BACKSPACE && ui->custom_baud_length > 0U) {
            ui->custom_baud[--ui->custom_baud_length] = '\0';
        }
        return ACTION_NONE;
    }
    if (ui->ports_open) {
        if (event->key == TUICON_KEY_ESCAPE) return ACTION_TOGGLE_PORTS;
        if (event->key == TUICON_KEY_UP) return ACTION_PORT_SELECT_PREVIOUS;
        if (event->key == TUICON_KEY_DOWN) return ACTION_PORT_SELECT_NEXT;
        if (event->key == TUICON_KEY_ENTER) return ACTION_CONNECT_TOGGLE;
        return ACTION_NONE;
    }
    if (ui->settings_open) {
        if (ui->settings_choice_open) {
            size_t count = tuicon_ui_setting_options(ui->setting_index, NULL, 0U);
            if (event->key == TUICON_KEY_ESCAPE) return ACTION_OPEN_SETTING_CHOICES;
            if (event->key == TUICON_KEY_UP && count > 0U) {
                ui->setting_choice = ui->setting_choice == 0U ? (unsigned)count - 1U : ui->setting_choice - 1U;
                tuicon_ui_keep_choice_visible(ui);
                return ACTION_NONE;
            }
            if (event->key == TUICON_KEY_DOWN && count > 0U) {
                ui->setting_choice = (ui->setting_choice + 1U) % (unsigned)count;
                tuicon_ui_keep_choice_visible(ui);
                return ACTION_NONE;
            }
            if (event->key == TUICON_KEY_ENTER) return ACTION_APPLY_SETTING_CHOICE;
            return ACTION_NONE;
        }
        if (event->key == TUICON_KEY_ESCAPE) return ACTION_TOGGLE_SETTINGS;
        if (event->key == TUICON_KEY_UP) return ACTION_SETTING_SELECT_PREVIOUS;
        if (event->key == TUICON_KEY_DOWN) return ACTION_SETTING_SELECT_NEXT;
        if (event->key == TUICON_KEY_ENTER) return ACTION_OPEN_SETTING_CHOICES;
        return ACTION_NONE;
    }
    if (event->key == TUICON_KEY_TAB) return ACTION_FOCUS_NEXT;
    if (event->key == TUICON_KEY_SHIFT_TAB) return ACTION_FOCUS_PREVIOUS;
    if (event->key == TUICON_KEY_ENTER) {
        if (ui->focus == TUICON_FOCUS_PORTS) return ACTION_TOGGLE_PORTS;
        if (ui->focus == TUICON_FOCUS_CONNECTION) return ACTION_TOGGLE_SETTINGS;
        if (ui->focus == TUICON_FOCUS_EDITOR) return ACTION_TOGGLE_HEX;
        if (ui->focus == TUICON_FOCUS_SEND && ui->ports_open) return ACTION_REFRESH_PORTS;
        if (ui->focus == TUICON_FOCUS_STATUS) return ACTION_TOGGLE_LOG_MENU;
    }
    if (ui->focus == TUICON_FOCUS_TERMINAL) {
        if (event->key == TUICON_KEY_END && ui->scroll_offset > 0U) return ACTION_SCROLL_END;
        if (event->key == TUICON_KEY_HOME && ui->scroll_offset > 0U) return ACTION_SCROLL_HOME;
        if (event->key == TUICON_KEY_PAGE_UP) return ACTION_SCROLL_UP;
        if (event->key == TUICON_KEY_PAGE_DOWN) return ACTION_SCROLL_DOWN;
        return tuicon_ui_terminal_event(ui, emulator, event);
    }
    if (event->key == TUICON_KEY_PAGE_UP) return ACTION_SCROLL_UP;
    if (event->key == TUICON_KEY_PAGE_DOWN) return ACTION_SCROLL_DOWN;
    if (event->key == TUICON_KEY_END) return ACTION_SCROLL_END;
    return ACTION_NONE;
}

TuiconAction tuicon_ui_input_action(TuiconUi *ui, const TuiconInputEvent *event) {
    return tuicon_ui_input_action_for_terminal(ui, NULL, event);
}

static void tuicon_ui_render_batch(TuiconUi *ui, TuiconRenderer *renderer, int *cursor_x, int *cursor_y) {
    TuiconRect modal = { renderer->columns / 8, renderer->rows / 5, renderer->columns * 3 / 4,
                         renderer->rows * 3 / 5 };
    size_t index;
    int x = modal.x + 2, y = modal.y + 3;
    int right = modal.x + modal.width - 2;
    int bottom = modal.y + modal.height - 2;
    tuicon_ui_box(renderer, modal, "Batch Send", true);
    tuicon_ui_text(renderer, x, modal.y + 2, modal.width - 4,
                   "Paste or type commands. Enter queues all bytes exactly; Esc/Ctrl+S closes.",
                   TUICON_COLOR_YELLOW, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
    for (index = 0U; index < ui->editor_length && y < bottom; index++) {
        if (ui->editor[index] == '\n') { y++; x = modal.x + 2; }
        else if (x < right) {
            uint8_t byte = (uint8_t)ui->editor[index];
            uint32_t glyph = byte >= 0x20U ? (uint32_t)byte : (uint32_t)'.';
            tuicon_renderer_put(renderer, x++, y, glyph,
                                TUICON_COLOR_TEXT, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
            if (x >= right) { x = modal.x + 2; y++; }
        }
    }
    tuicon_ui_render_button(
        renderer, tuicon_ui_footer_button(modal, 2, 8), "[ Send ]");
    tuicon_ui_render_button(
        renderer, tuicon_ui_cancel_button(modal), "[ Cancel ]");
    if (x >= right) x = right - 1;
    if (y >= bottom) y = bottom - 1;
    if (cursor_x != NULL) *cursor_x = x;
    if (cursor_y != NULL) *cursor_y = y;
}

void tuicon_ui_render(TuiconUi *ui, TuiconRenderer *renderer, const TuiconSerial *serial,
                      const TuiconTerminalEmulator *emulator,
                      const TuiconTabLabel *tabs, size_t tab_count, size_t active_tab) {
    char top[512], title[64], settings[TUICON_UI_SETTING_COUNT][64];
    size_t index;
    int cursor_x = 0, cursor_y = 0;
    bool show_cursor = false;
    tuicon_renderer_clear(renderer, TUICON_COLOR_TEXT, TUICON_COLOR_PANEL_BG);
    tuicon_ui_calculate_layout(&ui->layout, renderer->columns, renderer->rows);
    if (ui->layout.too_small) {
        tuicon_ui_text(renderer, 1, 1, renderer->columns - 2, "Terminal too small. Resize to at least 32x10.",
                       TUICON_COLOR_YELLOW, TUICON_COLOR_PANEL_BG, TUICON_ATTR_BOLD);
        tuicon_renderer_set_cursor(renderer, false, 0, 0, ui->cursor_style);
        return;
    }
    tuicon_ui_fill(renderer, (TuiconRect){ 0, 0, renderer->columns, 2 }, TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG);
    tuicon_ui_text(renderer, 1, 0, renderer->columns - 2, "TUICON", TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG, TUICON_ATTR_BOLD);
    tuicon_ui_render_tabs(ui, renderer, tabs, tab_count, active_tab);
    tuicon_ui_text(renderer, ui->layout.top_ports.x, ui->layout.top_ports.y, ui->layout.top_ports.width, "[F2 Ports]",
                   ui->ports_open || ui->focus == TUICON_FOCUS_PORTS ? TUICON_COLOR_YELLOW : TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG,
                   ui->ports_open || ui->focus == TUICON_FOCUS_PORTS ? TUICON_ATTR_REVERSE : TUICON_ATTR_NONE);
    tuicon_ui_text(renderer, ui->layout.top_settings.x, ui->layout.top_settings.y, ui->layout.top_settings.width, "[F3 Settings]",
                   ui->settings_open || ui->focus == TUICON_FOCUS_CONNECTION ? TUICON_COLOR_YELLOW : TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG,
                   ui->settings_open || ui->focus == TUICON_FOCUS_CONNECTION ? TUICON_ATTR_REVERSE : TUICON_ATTR_NONE);
    tuicon_ui_text(renderer, ui->layout.top_hex.x, ui->layout.top_hex.y, ui->layout.top_hex.width, "[F4 HEX]",
                   ui->hex_open || ui->focus == TUICON_FOCUS_EDITOR ? TUICON_COLOR_YELLOW : TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG,
                   ui->hex_open || ui->focus == TUICON_FOCUS_EDITOR ? TUICON_ATTR_REVERSE : TUICON_ATTR_NONE);
    if (ui->ports_open) {
        tuicon_ui_text(renderer, ui->layout.top_refresh.x, ui->layout.top_refresh.y, ui->layout.top_refresh.width, "[F5 Refresh]",
                       ui->focus == TUICON_FOCUS_SEND ? TUICON_COLOR_YELLOW : TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG,
                       ui->focus == TUICON_FOCUS_SEND ? TUICON_ATTR_REVERSE : TUICON_ATTR_NONE);
    }
    tuicon_ui_text(renderer, ui->layout.top_log.x, ui->layout.top_log.y, ui->layout.top_log.width, "[F6 Log]",
                   ui->log_open || ui->logging_enabled || ui->focus == TUICON_FOCUS_STATUS ? TUICON_COLOR_YELLOW : TUICON_COLOR_TEXT,
                   TUICON_COLOR_BLUE_BG, ui->log_open || ui->focus == TUICON_FOCUS_STATUS ? TUICON_ATTR_REVERSE : TUICON_ATTR_NONE);
    tuicon_ui_text(renderer, ui->layout.top_log.x + ui->layout.top_log.width + 1, ui->layout.top_log.y,
                   renderer->columns - ui->layout.top_log.x - ui->layout.top_log.width - 2,
                   "[F1 Help] [F7 Name] [F8/F9 Tabs] [Ctrl+N/T/W]", TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG, TUICON_ATTR_NONE);
    if (ui->hex_open) {
        (void)snprintf(title, sizeof(title), " %s  [HEX buffered send] ",
                       tabs[active_tab].title);
    } else if (ui->scroll_offset > 0U) {
        (void)snprintf(title, sizeof(title), " %s  [scrollback] ",
                       tabs[active_tab].title);
    } else {
        (void)snprintf(title, sizeof(title), " %s  [direct input] ",
                       tabs[active_tab].title);
    }
    tuicon_ui_box(renderer, ui->layout.terminal, title,
                  ui->focus == TUICON_FOCUS_TERMINAL || ui->hex_open);
    if (ui->hex_open) tuicon_ui_hexdump(renderer, &serial->rx, ui->layout.terminal, ui->scroll_offset);
    else {
        if (emulator != NULL) {
            tuicon_ui_terminal_view(
                renderer, emulator, ui->layout.terminal, ui,
                &cursor_x, &cursor_y);
        } else {
            tuicon_ui_text_view(
                renderer, &serial->rx, ui->layout.terminal,
                ui->scroll_offset, ui->wrap_text, ui,
                &cursor_x, &cursor_y);
        }
        show_cursor = ui->focus == TUICON_FOCUS_TERMINAL &&
                      ui->scroll_offset == 0U;
    }
    tuicon_ui_fill(renderer, ui->layout.status, TUICON_COLOR_TEXT, TUICON_COLOR_STATUS_BG);
    (void)snprintf(top, sizeof(top), "%s  Port: %s  %u %u%c%u  Flow: %s  RX: %zu B  TX: %zu B",
                   serial->fd >= 0 ? "CONNECTED" : "DISCONNECTED", serial->fd >= 0 ? serial->path : "--",
                   serial->config.baud_rate, serial->config.data_bits,
                   serial->config.parity == TUICON_PARITY_NONE ? 'N' : serial->config.parity == TUICON_PARITY_EVEN ? 'E' : 'O',
                   serial->config.stop_bits, tuicon_ui_flow_name(serial->config.flow_control), serial->rx_total,
                   serial->tx_total);
    tuicon_ui_text(renderer, 1, ui->layout.status.y, renderer->columns - 2, top,
                   TUICON_COLOR_TEXT, TUICON_COLOR_STATUS_BG, TUICON_ATTR_BOLD);
    tuicon_ui_text(renderer, 1, ui->layout.status.y + 1, renderer->columns - 2, ui->status,
                   TUICON_COLOR_TEXT, TUICON_COLOR_STATUS_BG, TUICON_ATTR_NONE);
    if (ui->ports_open) {
        (void)snprintf(title, sizeof(title), " Ports  [Enter: Connect] ");
        tuicon_ui_box(renderer, ui->layout.ports_popup, title, true);
        if (ui->port_count == 0U) tuicon_ui_text(renderer, ui->layout.ports_popup.x + 2, ui->layout.ports_popup.y + 2,
                                                  ui->layout.ports_popup.width - 4, "No ports found", TUICON_COLOR_MUTED,
                                                  TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        for (index = 0U; index < ui->port_count && (int)index < ui->layout.ports_popup.height - 3; index++) {
            tuicon_ui_text(renderer, ui->layout.ports_popup.x + 2, ui->layout.ports_popup.y + 1 + (int)index,
                           ui->layout.ports_popup.width - 4, ui->ports[index],
                           index == ui->selected_port ? TUICON_COLOR_CYAN : TUICON_COLOR_TEXT, TUICON_COLOR_PANEL_BG,
                           index == ui->selected_port ? TUICON_ATTR_REVERSE : TUICON_ATTR_NONE);
        }
        tuicon_ui_text(renderer, ui->layout.ports_popup.x + 2,
                       ui->layout.ports_popup.y + ui->layout.ports_popup.height - 2,
                       ui->layout.ports_popup.width - 16,
                       "F5 refresh  Click/Enter connect", TUICON_COLOR_MUTED,
                       TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_render_button(
            renderer, tuicon_ui_cancel_button(ui->layout.ports_popup),
            "[ Cancel ]");
    }
    if (ui->settings_open) {
        tuicon_ui_box(renderer, ui->layout.settings_popup, " Serial Settings ", true);
        (void)snprintf(settings[0], sizeof(settings[0]), "Baud: %u", serial->config.baud_rate);
        (void)snprintf(settings[1], sizeof(settings[1]), "Data bits: %u", serial->config.data_bits);
        (void)snprintf(settings[2], sizeof(settings[2]), "Parity: %s", tuicon_ui_parity_name(serial->config.parity));
        (void)snprintf(settings[3], sizeof(settings[3]), "Stop bits: %u", serial->config.stop_bits);
        (void)snprintf(settings[4], sizeof(settings[4]), "Flow: %s", tuicon_ui_flow_name(serial->config.flow_control));
        (void)snprintf(settings[5], sizeof(settings[5]), "DTR/RTS: %s/%s", serial->config.dtr ? "On" : "Off", serial->config.rts ? "On" : "Off");
        (void)snprintf(settings[6], sizeof(settings[6]), "Text wrap: %s", ui->wrap_text ? "On" : "Off");
        (void)snprintf(settings[7], sizeof(settings[7]), "Input cursor: %s",
                       ui->cursor_style == TUICON_CURSOR_UNDERLINE ? "Underline" : "Block");
        for (index = 0U; index < TUICON_UI_SETTING_COUNT; index++) {
            tuicon_ui_text(renderer, ui->layout.settings_popup.x + 2, ui->layout.settings_popup.y + 2 + (int)index,
                           ui->layout.settings_popup.width - 4, settings[index],
                           index == ui->setting_index ? TUICON_COLOR_YELLOW : TUICON_COLOR_TEXT,
                           TUICON_COLOR_PANEL_BG, index == ui->setting_index ? TUICON_ATTR_REVERSE : TUICON_ATTR_NONE);
        }
        tuicon_ui_text(renderer, ui->layout.settings_popup.x + 2,
                       ui->layout.settings_popup.y + (int)TUICON_UI_SETTING_COUNT + 3,
                       ui->layout.settings_popup.width - 4, "Up/Down select  Enter/click: choices", TUICON_COLOR_MUTED,
                       TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_text(renderer, ui->layout.settings_popup.x + 2,
                       ui->layout.settings_popup.y + (int)TUICON_UI_SETTING_COUNT + 4,
                       ui->layout.settings_popup.width - 16, "Esc/F3 close", TUICON_COLOR_MUTED,
                       TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_render_button(
            renderer, tuicon_ui_cancel_button(ui->layout.settings_popup),
            "[ Cancel ]");
    }
    if (ui->settings_choice_open) {
        const char *options[TUICON_SETTING_OPTION_CAPACITY];
        size_t option_count = tuicon_ui_setting_options(ui->setting_index, options, sizeof(options) / sizeof(options[0]));
        int available_rows = ui->layout.settings_choice_popup.height - 4;
        (void)snprintf(title, sizeof(title), " %s ", tuicon_ui_setting_name(ui->setting_index));
        tuicon_ui_box(renderer, ui->layout.settings_choice_popup, title, true);
        tuicon_ui_keep_choice_visible(ui);
        for (index = ui->setting_choice_scroll; index < option_count && (int)(index - ui->setting_choice_scroll) < available_rows; index++) {
            tuicon_ui_text(renderer, ui->layout.settings_choice_popup.x + 2,
                           ui->layout.settings_choice_popup.y + 2 + (int)(index - ui->setting_choice_scroll),
                           ui->layout.settings_choice_popup.width - 4, options[index],
                           index == ui->setting_choice ? TUICON_COLOR_YELLOW : TUICON_COLOR_TEXT,
                           TUICON_COLOR_PANEL_BG, index == ui->setting_choice ? TUICON_ATTR_REVERSE : TUICON_ATTR_NONE);
        }
        tuicon_ui_text(renderer, ui->layout.settings_choice_popup.x + 2,
                       ui->layout.settings_choice_popup.y + ui->layout.settings_choice_popup.height - 2,
                       ui->layout.settings_choice_popup.width - 16,
                       "Up/Down select  Enter/click apply",
                       TUICON_COLOR_CYAN, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_render_button(
            renderer, tuicon_ui_cancel_button(ui->layout.settings_choice_popup),
            "[ Cancel ]");
    }
    if (ui->rename_open) {
        TuiconRect input = { ui->layout.custom_baud_popup.x + 2, ui->layout.custom_baud_popup.y + 4,
                             ui->layout.custom_baud_popup.width - 4, 1 };
        tuicon_ui_box(renderer, ui->layout.custom_baud_popup, " Rename Terminal ", true);
        tuicon_ui_text(renderer, ui->layout.custom_baud_popup.x + 2, ui->layout.custom_baud_popup.y + 2,
                       ui->layout.custom_baud_popup.width - 4, "Use 1-24 printable ASCII characters.", TUICON_COLOR_TEXT,
                       TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_fill(renderer, input, TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG);
        tuicon_ui_text(renderer, input.x, input.y, input.width, "Name> ", TUICON_COLOR_YELLOW,
                       TUICON_COLOR_BLUE_BG, TUICON_ATTR_BOLD);
        tuicon_ui_text(renderer, input.x + 6, input.y, input.width - 6, ui->rename,
                       TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG, TUICON_ATTR_NONE);
        cursor_x = input.x + 6 + (int)ui->rename_length;
        cursor_y = input.y;
        if (cursor_x >= input.x + input.width) cursor_x = input.x + input.width - 1;
        show_cursor = true;
        tuicon_ui_render_button(
            renderer, tuicon_ui_footer_button(ui->layout.custom_baud_popup, 2, 9),
            "[ Apply ]");
        tuicon_ui_render_button(
            renderer, tuicon_ui_cancel_button(ui->layout.custom_baud_popup),
            "[ Cancel ]");
    }
    if (ui->close_confirm_open) {
        tuicon_ui_box(renderer, ui->layout.custom_baud_popup, " Close Terminal? ", true);
        tuicon_ui_text(renderer, ui->layout.custom_baud_popup.x + 2, ui->layout.custom_baud_popup.y + 3,
                       ui->layout.custom_baud_popup.width - 4, "The active serial connection will be closed.", TUICON_COLOR_YELLOW,
                       TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_render_button(
            renderer, tuicon_ui_footer_button(ui->layout.custom_baud_popup, 2, 9),
            "[ Close ]");
        tuicon_ui_render_button(
            renderer, tuicon_ui_cancel_button(ui->layout.custom_baud_popup),
            "[ Cancel ]");
    }
    if (ui->custom_baud_open) {
        TuiconRect input = { ui->layout.custom_baud_popup.x + 2, ui->layout.custom_baud_popup.y + 4,
                             ui->layout.custom_baud_popup.width - 4, 1 };
        tuicon_ui_box(renderer, ui->layout.custom_baud_popup, " Custom Baud Rate ", true);
        tuicon_ui_text(renderer, ui->layout.custom_baud_popup.x + 2, ui->layout.custom_baud_popup.y + 2,
                       ui->layout.custom_baud_popup.width - 4, "Enter 1 to 4000000 (digits only).", TUICON_COLOR_TEXT,
                       TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_fill(renderer, input, TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG);
        tuicon_ui_text(renderer, input.x, input.y, input.width, "Baud> ", TUICON_COLOR_YELLOW,
                       TUICON_COLOR_BLUE_BG, TUICON_ATTR_BOLD);
        tuicon_ui_text(renderer, input.x + 6, input.y, input.width - 6, ui->custom_baud,
                       TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG, TUICON_ATTR_NONE);
        cursor_x = input.x + 6 + (int)ui->custom_baud_length;
        cursor_y = input.y;
        if (cursor_x >= input.x + input.width) cursor_x = input.x + input.width - 1;
        show_cursor = true;
        tuicon_ui_render_button(
            renderer, tuicon_ui_footer_button(ui->layout.custom_baud_popup, 2, 9),
            "[ Apply ]");
        tuicon_ui_render_button(
            renderer, tuicon_ui_cancel_button(ui->layout.custom_baud_popup),
            "[ Cancel ]");
    }
    if (ui->hex_open) {
        TuiconRect modal = ui->layout.custom_baud_popup;
        TuiconRect input = { modal.x + 2, modal.y + 4, modal.width - 4, 1 };
        tuicon_ui_box(renderer, modal, " HEX Send ", true);
        tuicon_ui_text(renderer, modal.x + 2, modal.y + 2, modal.width - 4,
                       "Enter hexadecimal bytes, separated by spaces or commas.",
                       TUICON_COLOR_TEXT, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_fill(renderer, input, TUICON_COLOR_TEXT, TUICON_COLOR_BLUE_BG);
        tuicon_ui_text(renderer, input.x, input.y, input.width, "HEX> ",
                       TUICON_COLOR_YELLOW, TUICON_COLOR_BLUE_BG, TUICON_ATTR_BOLD);
        tuicon_ui_text(renderer, input.x + 5, input.y, input.width - 5,
                       ui->hex_editor, TUICON_COLOR_TEXT,
                       TUICON_COLOR_BLUE_BG, TUICON_ATTR_NONE);
        cursor_x = input.x + 5 + (int)ui->hex_editor_length;
        cursor_y = input.y;
        if (cursor_x >= input.x + input.width) cursor_x = input.x + input.width - 1;
        show_cursor = true;
        tuicon_ui_render_button(
            renderer, tuicon_ui_footer_button(modal, 2, 8), "[ Send ]");
        tuicon_ui_render_button(
            renderer, tuicon_ui_cancel_button(modal), "[ Cancel ]");
    }
    if (ui->log_open) {
        TuiconRect modal = tuicon_ui_capture_log_modal(ui);
        tuicon_ui_box(renderer, modal, " Capture Log ", true);
        tuicon_ui_text(renderer, modal.x + 2, modal.y + 2, modal.width - 4,
                       ui->logging_enabled ? "Logging: ON" : "Logging: OFF", TUICON_COLOR_YELLOW,
                       TUICON_COLOR_PANEL_BG, TUICON_ATTR_BOLD);
        tuicon_ui_text(renderer, modal.x + 2, modal.y + 4, modal.width - 4,
                       ui->log_raw ? "Format: raw direction + length + bytes" : "Format: text HEX records",
                       TUICON_COLOR_TEXT, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_text(renderer, modal.x + 2, modal.y + 6, modal.width - 4,
                       "File: ./tuicon-capture-tab-<id>.log", TUICON_COLOR_MUTED, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_render_button(
            renderer, tuicon_ui_footer_button(modal, 2, 10), "[ Toggle ]");
        tuicon_ui_render_button(
            renderer, tuicon_ui_footer_button(modal, 13, 10), "[ Format ]");
        tuicon_ui_render_button(
            renderer, tuicon_ui_cancel_button(modal), "[ Cancel ]");
    }
    if (ui->batch_send_open) {
        tuicon_ui_render_batch(ui, renderer, &cursor_x, &cursor_y);
        show_cursor = true;
    }
    if (ui->help_open) {
        TuiconRect modal = tuicon_ui_help_modal(ui);
        tuicon_ui_box(renderer, modal, " Help ", true);
        tuicon_ui_text(renderer, modal.x + 2, modal.y + 2, modal.width - 4,
                       "PgUp/PgDn/wheel: scroll | End: live | Home: oldest (in scrollback).", TUICON_COLOR_CYAN,
                       TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_text(renderer, modal.x + 2, modal.y + 4, modal.width - 4,
                       "F2 Ports | F3 Settings | F4 HEX | F5 refresh (Ports) | F6 Log | F7 name | F8/F9 tabs",
                       TUICON_COLOR_TEXT, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_text(renderer, modal.x + 2, modal.y + 5, modal.width - 4,
                       "Drag terminal text to select. Ctrl+C copies; Ctrl+V sends this tab's selection.", TUICON_COLOR_TEXT,
                       TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_text(renderer, modal.x + 2, modal.y + 6, modal.width - 4,
                       "Ctrl+N new text editor | Ctrl+T new serial terminal | Ctrl+W close tab",
                       TUICON_COLOR_TEXT, TUICON_COLOR_PANEL_BG, TUICON_ATTR_NONE);
        tuicon_ui_render_button(
            renderer, tuicon_ui_cancel_button(modal), "[ Cancel ]");
    }
    tuicon_ui_render_new_tab_menu(ui, renderer);
    if (ui->ports_open || (ui->settings_open && !ui->custom_baud_open) || ui->log_open || ui->help_open ||
        ui->close_confirm_open || ui->new_tab_menu_open) show_cursor = false;
    if (ui->suppress_cursor) show_cursor = false;
    tuicon_renderer_set_cursor(renderer, show_cursor, cursor_x, cursor_y, ui->cursor_style);
}
