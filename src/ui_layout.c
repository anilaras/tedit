#include "tuicon/ui.h"

#include <string.h>
#include <stdio.h>

enum {
    TUICON_MIN_COLUMNS = 32, TUICON_MIN_ROWS = 10, TUICON_TOP_ROWS = 2,
    TUICON_BOTTOM_ROWS = 2, TUICON_MENU_PORTS_WIDTH = 15, TUICON_MENU_SETTINGS_WIDTH = 19,
    TUICON_MENU_HEX_WIDTH = 12, TUICON_MENU_REFRESH_WIDTH = 15, TUICON_MENU_LOG_WIDTH = 11
};

void tuicon_ui_init(TuiconUi *ui) {
    if (ui == NULL) return;
    memset(ui, 0, sizeof(*ui)); ui->focus = TUICON_FOCUS_PORTS; ui->view_mode = TUICON_VIEW_ASCII; ui->follow = true;
    ui->wrap_text = true; ui->cursor_style = TUICON_CURSOR_BLOCK;
    (void)snprintf(ui->status, sizeof(ui->status), "Ready. Select a port and use Ctrl+O.");
}

void tuicon_ui_calculate_layout(TuiconLayout *layout, int columns, int rows) {
    int content_top = TUICON_TOP_ROWS, content_height;
    if (layout == NULL) return;
    memset(layout, 0, sizeof(*layout));
    layout->too_small = columns < TUICON_MIN_COLUMNS || rows < TUICON_MIN_ROWS;
    if (layout->too_small) return;
    content_height = rows - TUICON_TOP_ROWS - TUICON_BOTTOM_ROWS;
    layout->compact = columns < 60;
    layout->top_ports = (TuiconRect){ 10, 1, TUICON_MENU_PORTS_WIDTH, 1 };
    layout->top_settings = (TuiconRect){ 10 + TUICON_MENU_PORTS_WIDTH + 1, 1, TUICON_MENU_SETTINGS_WIDTH, 1 };
    layout->top_hex = (TuiconRect){ layout->top_settings.x + TUICON_MENU_SETTINGS_WIDTH + 1, 1,
                                    TUICON_MENU_HEX_WIDTH, 1 };
    layout->top_refresh = (TuiconRect){ layout->top_hex.x + TUICON_MENU_HEX_WIDTH + 1, 1,
                                        TUICON_MENU_REFRESH_WIDTH, 1 };
    layout->top_log = (TuiconRect){ layout->top_refresh.x + TUICON_MENU_REFRESH_WIDTH + 1, 1,
                                    TUICON_MENU_LOG_WIDTH, 1 };
    layout->tab_bar = (TuiconRect){ 8, 0, columns - 8, 1 };
    layout->terminal = (TuiconRect){ 1, content_top, columns - 2, content_height };
    layout->status = (TuiconRect){ 0, rows - TUICON_BOTTOM_ROWS, columns, TUICON_BOTTOM_ROWS };
    layout->ports_popup = (TuiconRect){ columns / 8, rows / 6, columns / 3, rows * 2 / 3 };
    layout->settings_popup = (TuiconRect){ columns / 2, rows / 6, columns * 3 / 8, rows * 2 / 3 };
    layout->settings_choice_popup = (TuiconRect){ columns / 3, rows / 4, columns / 3, rows / 2 };
    layout->custom_baud_popup = (TuiconRect){ columns / 4, rows / 3, columns / 2, rows / 3 };
    layout->ports = layout->ports_popup;
    layout->connection = layout->settings_popup;
}

bool tuicon_ui_hit(const TuiconRect *rectangle, int x, int y) {
    return rectangle != NULL && rectangle->width > 0 && rectangle->height > 0 && x >= rectangle->x && y >= rectangle->y &&
           x < rectangle->x + rectangle->width && y < rectangle->y + rectangle->height;
}
