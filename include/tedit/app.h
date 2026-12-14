#ifndef TEDIT_APP_H
#define TEDIT_APP_H

#include <stdbool.h>
#include <stdio.h>
#include "tedit/input.h"
#include "tedit/editor.h"
#include "tedit/file_browser.h"
#include "tedit/renderer.h"
#include "tedit/serial.h"
#include "tedit/system_clipboard.h"
#include "tedit/terminal.h"
#include "tedit/terminal_emulator.h"
#include "tedit/ui.h"

enum { TEDIT_TAB_CAPACITY = TEDIT_UI_TAB_CAPACITY };
enum { TEDIT_APP_ERROR_CAPACITY = 160 };
enum { TEDIT_STARTUP_PATH_CAPACITY = 32, TEDIT_PLUGIN_PATH_CAPACITY = 16 };

typedef enum TeditTabKind {
    TEDIT_TAB_SERIAL,
    TEDIT_TAB_TEXT_EDITOR,
    TEDIT_TAB_HEX_EDITOR
} TeditTabKind;

typedef enum TeditStartupKind {
    TEDIT_STARTUP_DEVICE,
    TEDIT_STARTUP_FILE,
    TEDIT_STARTUP_TEXT
} TeditStartupKind;

typedef struct TeditStartupItem {
    TeditStartupKind kind;
    char value[TEDIT_FILE_PATH_CAPACITY];
} TeditStartupItem;

typedef struct TeditAppOptions {
    TeditSerialConfig serial_config;
    TeditCursorStyle cursor_style;
    char device[TEDIT_SERIAL_PATH_CAPACITY];
    char encoding[TEDIT_FILE_ENCODING_CAPACITY];
    TeditStartupItem startup[TEDIT_STARTUP_PATH_CAPACITY];
    size_t startup_count;
    char syntax_definitions[TEDIT_PLUGIN_PATH_CAPACITY][TEDIT_FILE_PATH_CAPACITY];
    size_t syntax_definition_count;
    char syntax_plugins[TEDIT_PLUGIN_PATH_CAPACITY][TEDIT_FILE_PATH_CAPACITY];
    size_t syntax_plugin_count;
    bool connect_on_start;
    bool osc52_enabled;
    bool show_help;
    bool show_version;
} TeditAppOptions;
typedef struct TeditTab {
    TeditUi ui;
    TeditTabKind kind;
    union {
        struct {
            TeditSerial serial;
            TeditTerminalEmulator emulator;
            int log_fd;
        };
        TeditEditor editor;
    };
    unsigned id;
    char title[TEDIT_TAB_TITLE_CAPACITY];
} TeditTab;

typedef struct TeditClipboard {
    uint8_t *data;
    size_t length;
    size_t capacity;
    bool is_binary;
} TeditClipboard;

typedef struct TeditApp {
    TeditTerminal terminal;
    TeditRenderer renderer;
    TeditInputDecoder input;
    TeditTab tabs[TEDIT_TAB_CAPACITY];
    size_t tab_count;
    size_t active_tab;
    unsigned next_tab_id;
    TeditClipboard clipboard;
    TeditSystemClipboard system_clipboard;
    TeditFileBrowser file_browser;
    unsigned clipboard_paste_tab_id;
    bool clipboard_paste_pending;
    TeditSyntaxDefinition syntax_definitions[TEDIT_PLUGIN_PATH_CAPACITY];
    size_t syntax_definition_count;
    TeditSyntaxPlugin syntax_plugins[TEDIT_PLUGIN_PATH_CAPACITY];
    size_t syntax_plugin_count;
    TeditSyntaxPluginIdentity pending_plugin_identity;
    unsigned pending_plugin_owner_id;
    bool pending_plugin_active;
    char ports[TEDIT_SERIAL_PORT_CAPACITY][TEDIT_SERIAL_PATH_CAPACITY];
    size_t port_count;
    bool should_quit;
    /* Set for non-interactive exits (signal, hangup, I/O failure); dirty
     * editor tabs are then written to recovery files before exit. */
    const char *exit_reason;
    bool quit_after_dirty;
    bool osc52_enabled;
    bool needs_redraw;
} TeditApp;

bool tedit_app_parse_options(int argc, const char *const argv[], TeditAppOptions *options,
                              char *error, size_t error_capacity);
void tedit_app_print_usage(const char *program, FILE *stream);
int tedit_app_run(const TeditAppOptions *options);
/* Serial capture log helpers (also used by tests). The open helper refuses
 * symlinks, FIFOs/devices, and files owned by other users; returns -1 then. */
int tedit_app_capture_log_open(const char *path);
bool tedit_app_capture_log_hex(int fd, const char *direction, const uint8_t *data, size_t length);

#endif
