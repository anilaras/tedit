#include "tedit/ui.h"

#include <string.h>
#include <stdio.h>

enum {
    TEDIT_MIN_COLUMNS = 32, TEDIT_MIN_ROWS = 10, TEDIT_TOP_ROWS = 2,
    TEDIT_BOTTOM_ROWS = 2, TEDIT_MENU_PORTS_WIDTH = 15, TEDIT_MENU_SETTINGS_WIDTH = 19,
    TEDIT_MENU_HEX_WIDTH = 12, TEDIT_MENU_REFRESH_WIDTH = 15, TEDIT_MENU_LOG_WIDTH = 11
};

void tedit_ui_init(TeditUi *ui) {
    if (ui == NULL) return;
    memset(ui, 0, sizeof(*ui)); ui->focus = TEDIT_FOCUS_TERMINAL; ui->view_mode = TEDIT_VIEW_ASCII; ui->follow = true;
    ui->wrap_text = true; ui->cursor_style = TEDIT_CURSOR_BLOCK;
    (void)snprintf(ui->status, sizeof(ui->status), "Ready. Press F2 to select a port.");
}

void tedit_ui_calculate_layout(TeditLayout *layout, int columns, int rows) {
    int content_top = TEDIT_TOP_ROWS, content_height;
    if (layout == NULL) return;
    memset(layout, 0, sizeof(*layout));
    layout->too_small = columns < TEDIT_MIN_COLUMNS || rows < TEDIT_MIN_ROWS;
    if (layout->too_small) return;
    content_height = rows - TEDIT_TOP_ROWS - TEDIT_BOTTOM_ROWS;
    layout->compact = columns < 60;
    layout->top_ports = (TeditRect){ 10, 1, TEDIT_MENU_PORTS_WIDTH, 1 };
    layout->top_settings = (TeditRect){ 10 + TEDIT_MENU_PORTS_WIDTH + 1, 1, TEDIT_MENU_SETTINGS_WIDTH, 1 };
    layout->top_hex = (TeditRect){ layout->top_settings.x + TEDIT_MENU_SETTINGS_WIDTH + 1, 1,
                                    TEDIT_MENU_HEX_WIDTH, 1 };
    layout->top_refresh = (TeditRect){ layout->top_hex.x + TEDIT_MENU_HEX_WIDTH + 1, 1,
                                        TEDIT_MENU_REFRESH_WIDTH, 1 };
    layout->top_log = (TeditRect){ layout->top_refresh.x + TEDIT_MENU_REFRESH_WIDTH + 1, 1,
                                    TEDIT_MENU_LOG_WIDTH, 1 };
    layout->tab_bar = (TeditRect){ 8, 0, columns - 8, 1 };
    layout->terminal = (TeditRect){ 1, content_top, columns - 2, content_height };
    layout->status = (TeditRect){ 0, rows - TEDIT_BOTTOM_ROWS, columns, TEDIT_BOTTOM_ROWS };
    layout->ports_popup = (TeditRect){ columns / 8, rows / 6, columns / 3, rows * 2 / 3 };
    layout->settings_popup = (TeditRect){ columns / 2, rows / 6, columns * 3 / 8, rows * 2 / 3 };
    layout->settings_choice_popup = (TeditRect){ columns / 3, rows / 4, columns / 3, rows / 2 };
    layout->custom_baud_popup = (TeditRect){ columns / 4, rows / 3, columns / 2, rows / 3 };
    layout->ports = layout->ports_popup;
    layout->connection = layout->settings_popup;
}

bool tedit_ui_hit(const TeditRect *rectangle, int x, int y) {
    return rectangle != NULL && rectangle->width > 0 && rectangle->height > 0 && x >= rectangle->x && y >= rectangle->y &&
           x < rectangle->x + rectangle->width && y < rectangle->y + rectangle->height;
}
