#ifndef TUICON_UI_H
#define TUICON_UI_H

#include <stdbool.h>
#include <stddef.h>
#include "tuicon/action.h"
#include "tuicon/input.h"
#include "tuicon/renderer.h"
#include "tuicon/serial.h"
#include "tuicon/terminal_emulator.h"

typedef struct TuiconRect { int x; int y; int width; int height; } TuiconRect;
enum {
    TUICON_UI_TAB_CAPACITY = 32, TUICON_TAB_TITLE_CAPACITY = 49, TUICON_UI_CLIPBOARD_CAPACITY = 4096,
    TUICON_UI_SETTING_COUNT = 8
};
typedef struct TuiconTabLabel {
    const char *title;
    bool connected;
    bool dirty;
    char kind_marker;
} TuiconTabLabel;
typedef enum TuiconFocus { TUICON_FOCUS_PORTS, TUICON_FOCUS_TERMINAL, TUICON_FOCUS_CONNECTION,
                           TUICON_FOCUS_EDITOR, TUICON_FOCUS_SEND, TUICON_FOCUS_STATUS, TUICON_FOCUS_COUNT } TuiconFocus;
typedef enum TuiconViewMode { TUICON_VIEW_ASCII, TUICON_VIEW_HEX, TUICON_VIEW_MIXED } TuiconViewMode;
typedef struct TuiconLayout {
    TuiconRect ports, terminal, connection, editor, send_button, status, tab_bar, tab_new;
    TuiconRect top_ports, top_settings, top_hex, top_refresh, top_log, ports_popup, settings_popup, settings_choice_popup, custom_baud_popup;
    TuiconRect editor_top_open, editor_top_save_as, editor_top_find;
    TuiconRect editor_top_lines, editor_top_lint, editor_top_settings;
    TuiconRect editor_top_help;
    TuiconRect tabs[TUICON_UI_TAB_CAPACITY];
    bool compact;
    bool too_small;
} TuiconLayout;
typedef struct TuiconUi {
    TuiconLayout layout;
    TuiconFocus focus;
    TuiconViewMode view_mode;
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
    TuiconCursorStyle cursor_style;
    unsigned setting_index;
    unsigned setting_choice;
    unsigned setting_choice_scroll;
    unsigned tab_target;
    size_t selected_port;
    char ports[TUICON_SERIAL_PORT_CAPACITY][TUICON_SERIAL_PATH_CAPACITY];
    size_t port_count;
    char editor[1024];
    size_t editor_length;
    size_t editor_cursor;
    uint8_t terminal_input[8];
    size_t terminal_input_length;
    uint8_t clipboard[TUICON_UI_CLIPBOARD_CAPACITY];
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
    char rename[TUICON_TAB_TITLE_CAPACITY];
    size_t rename_length;
    char status[160];
} TuiconUi;

void tuicon_ui_init(TuiconUi *ui);
void tuicon_ui_calculate_layout(TuiconLayout *layout, int columns, int rows);
bool tuicon_ui_hit(const TuiconRect *rectangle, int x, int y);
TuiconAction tuicon_ui_input_action(TuiconUi *ui, const TuiconInputEvent *event);
TuiconAction tuicon_ui_input_action_for_terminal(TuiconUi *ui, const TuiconTerminalEmulator *emulator,
                                                 const TuiconInputEvent *event);
bool tuicon_ui_terminal_selection_range(const TuiconUi *ui, const TuiconBuffer *buffer, int x, int y,
                                        size_t *start, size_t *end);
void tuicon_ui_render(TuiconUi *ui, TuiconRenderer *renderer, const TuiconSerial *serial,
                      const TuiconTerminalEmulator *emulator,
                      const TuiconTabLabel *tabs, size_t tab_count, size_t active_tab);
void tuicon_ui_set_status(TuiconUi *ui, const char *message);
void tuicon_ui_text(TuiconRenderer *renderer, int x, int y, int limit, const char *text,
                    uint8_t foreground, uint8_t background, uint8_t attributes);
void tuicon_ui_fill(TuiconRenderer *renderer, TuiconRect rectangle, uint8_t foreground,
                    uint8_t background);
void tuicon_ui_box(TuiconRenderer *renderer, TuiconRect rectangle, const char *title,
                   bool focused);
void tuicon_ui_render_tabs(TuiconUi *ui, TuiconRenderer *renderer, const TuiconTabLabel *tabs,
                           size_t tab_count, size_t active_tab);
void tuicon_ui_render_new_tab_menu(const TuiconUi *ui, TuiconRenderer *renderer);
TuiconAction tuicon_ui_new_tab_menu_action(TuiconUi *ui,
                                           const TuiconInputEvent *event);

#endif
