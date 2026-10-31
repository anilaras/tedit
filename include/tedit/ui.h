#ifndef TEDIT_UI_H
#define TEDIT_UI_H

#include <stdbool.h>
#include <stddef.h>
#include "tedit/action.h"
#include "tedit/input.h"
#include "tedit/renderer.h"
#include "tedit/serial.h"
#include "tedit/terminal_emulator.h"

typedef struct TeditRect { int x; int y; int width; int height; } TeditRect;
enum {
    TEDIT_UI_TAB_CAPACITY = 32, TEDIT_TAB_TITLE_CAPACITY = 49, TEDIT_UI_CLIPBOARD_CAPACITY = 4096,
    TEDIT_UI_SETTING_COUNT = 8
};
typedef struct TeditTabLabel {
    const char *title;
    bool connected;
    bool dirty;
    char kind_marker;
} TeditTabLabel;
typedef enum TeditFocus { TEDIT_FOCUS_PORTS, TEDIT_FOCUS_TERMINAL, TEDIT_FOCUS_CONNECTION,
                           TEDIT_FOCUS_EDITOR, TEDIT_FOCUS_SEND, TEDIT_FOCUS_STATUS, TEDIT_FOCUS_COUNT } TeditFocus;
typedef enum TeditViewMode { TEDIT_VIEW_ASCII, TEDIT_VIEW_HEX, TEDIT_VIEW_MIXED } TeditViewMode;
typedef struct TeditLayout {
    TeditRect ports, terminal, connection, editor, send_button, status, tab_bar, tab_new;
    TeditRect top_ports, top_settings, top_hex, top_refresh, top_log, ports_popup, settings_popup, settings_choice_popup, custom_baud_popup;
    TeditRect editor_top_open, editor_top_save_as, editor_top_find;
    TeditRect editor_top_lines, editor_top_lint, editor_top_settings;
    TeditRect editor_top_help;
    TeditRect tabs[TEDIT_UI_TAB_CAPACITY];
    bool compact;
    bool too_small;
} TeditLayout;
typedef struct TeditUi {
    TeditLayout layout;
    TeditFocus focus;
    TeditViewMode view_mode;
    bool follow;
    bool help_open;
    bool batch_send_open;
    bool ports_open;
    bool settings_open;
    bool hex_open;
    bool log_open;
    bool settings_choice_open;
    bool custom_baud_open;
    bool rename_open;
    bool close_confirm_open;
    bool new_tab_menu_open;
    bool suppress_cursor;
    bool wrap_text;
    TeditCursorStyle cursor_style;
    unsigned setting_index;
    unsigned setting_choice;
    unsigned setting_choice_scroll;
    unsigned tab_target;
    size_t selected_port;
    char ports[TEDIT_SERIAL_PORT_CAPACITY][TEDIT_SERIAL_PATH_CAPACITY];
    size_t port_count;
    char editor[1024];
    size_t editor_length;
    size_t editor_cursor;
    uint8_t terminal_input[8];
    size_t terminal_input_length;
    uint8_t clipboard[TEDIT_UI_CLIPBOARD_CAPACITY];
    size_t clipboard_length;
    size_t selection_start;
    size_t selection_end;
    size_t selection_anchor_start;
    size_t selection_anchor_end;
    int selection_anchor_x;
    int selection_anchor_y;
    int selection_mouse_x;
    int selection_mouse_y;
    bool selection_active;
    bool selection_dragging;
    bool selection_moved;
    size_t scroll_offset; /* Rendered rows in terminal view, bytes in HEX view. */
    char hex_editor[1024];
    size_t hex_editor_length;
    bool logging_enabled;
    bool log_raw;
    char custom_baud[16];
    size_t custom_baud_length;
    char rename[TEDIT_TAB_TITLE_CAPACITY];
    size_t rename_length;
    char status[160];
} TeditUi;

void tedit_ui_init(TeditUi *ui);
void tedit_ui_calculate_layout(TeditLayout *layout, int columns, int rows);
bool tedit_ui_hit(const TeditRect *rectangle, int x, int y);
TeditAction tedit_ui_input_action(TeditUi *ui, const TeditInputEvent *event);
TeditAction tedit_ui_input_action_for_terminal(TeditUi *ui, const TeditTerminalEmulator *emulator,
                                                 const TeditInputEvent *event);
bool tedit_ui_terminal_selection_range(const TeditUi *ui, const TeditBuffer *buffer, int x, int y,
                                        size_t *start, size_t *end);
void tedit_ui_render(TeditUi *ui, TeditRenderer *renderer, const TeditSerial *serial,
                      const TeditTerminalEmulator *emulator,
                      const TeditTabLabel *tabs, size_t tab_count, size_t active_tab);
void tedit_ui_set_status(TeditUi *ui, const char *message);
void tedit_ui_text(TeditRenderer *renderer, int x, int y, int limit, const char *text,
                    uint8_t foreground, uint8_t background, uint8_t attributes);
void tedit_ui_fill(TeditRenderer *renderer, TeditRect rectangle, uint8_t foreground,
                    uint8_t background);
void tedit_ui_box(TeditRenderer *renderer, TeditRect rectangle, const char *title,
                   bool focused);
void tedit_ui_render_tabs(TeditUi *ui, TeditRenderer *renderer, const TeditTabLabel *tabs,
                           size_t tab_count, size_t active_tab);
void tedit_ui_render_new_tab_menu(const TeditUi *ui, TeditRenderer *renderer);
TeditAction tedit_ui_new_tab_menu_action(TeditUi *ui,
                                           const TeditInputEvent *event);

#endif
