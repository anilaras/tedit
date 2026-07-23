#ifndef TUICON_APP_H
#define TUICON_APP_H

#include <stdbool.h>
#include <stdio.h>
#include "tuicon/input.h"
#include "tuicon/editor.h"
#include "tuicon/file_browser.h"
#include "tuicon/renderer.h"
#include "tuicon/serial.h"
#include "tuicon/system_clipboard.h"
#include "tuicon/terminal.h"
#include "tuicon/terminal_emulator.h"
#include "tuicon/ui.h"

enum { TUICON_TAB_CAPACITY = TUICON_UI_TAB_CAPACITY };
enum { TUICON_APP_ERROR_CAPACITY = 160 };
enum { TUICON_STARTUP_PATH_CAPACITY = 32, TUICON_PLUGIN_PATH_CAPACITY = 16 };

typedef enum TuiconTabKind {
    TUICON_TAB_SERIAL,
    TUICON_TAB_TEXT_EDITOR,
    TUICON_TAB_HEX_EDITOR
} TuiconTabKind;

typedef enum TuiconStartupKind {
    TUICON_STARTUP_DEVICE,
    TUICON_STARTUP_FILE,
    TUICON_STARTUP_TEXT
} TuiconStartupKind;

typedef struct TuiconStartupItem {
    TuiconStartupKind kind;
    char value[TUICON_FILE_PATH_CAPACITY];
} TuiconStartupItem;

typedef struct TuiconAppOptions {
    TuiconSerialConfig serial_config;
    TuiconCursorStyle cursor_style;
    char device[TUICON_SERIAL_PATH_CAPACITY];
    char encoding[TUICON_FILE_ENCODING_CAPACITY];
    TuiconStartupItem startup[TUICON_STARTUP_PATH_CAPACITY];
    size_t startup_count;
    char syntax_definitions[TUICON_PLUGIN_PATH_CAPACITY][TUICON_FILE_PATH_CAPACITY];
    size_t syntax_definition_count;
    char syntax_plugins[TUICON_PLUGIN_PATH_CAPACITY][TUICON_FILE_PATH_CAPACITY];
    size_t syntax_plugin_count;
    bool connect_on_start;
    bool osc52_enabled;
    bool show_help;
    bool show_version;
} TuiconAppOptions;
typedef struct TuiconTab {
    TuiconUi ui;
    TuiconTabKind kind;
    union {
        struct {
            TuiconSerial serial;
            TuiconTerminalEmulator emulator;
            int log_fd;
        };
        TuiconEditor editor;
    };
    unsigned id;
    char title[TUICON_TAB_TITLE_CAPACITY];
} TuiconTab;

typedef struct TuiconClipboard {
    uint8_t *data;
    size_t length;
    size_t capacity;
    bool is_binary;
} TuiconClipboard;

typedef struct TuiconApp {
    TuiconTerminal terminal;
    TuiconRenderer renderer;
    TuiconInputDecoder input;
    TuiconTab tabs[TUICON_TAB_CAPACITY];
    size_t tab_count;
    size_t active_tab;
    unsigned next_tab_id;
    TuiconClipboard clipboard;
    TuiconSystemClipboard system_clipboard;
    TuiconFileBrowser file_browser;
    unsigned clipboard_paste_tab_id;
    bool clipboard_paste_pending;
    TuiconSyntaxDefinition syntax_definitions[TUICON_PLUGIN_PATH_CAPACITY];
    size_t syntax_definition_count;
    TuiconSyntaxPlugin syntax_plugins[TUICON_PLUGIN_PATH_CAPACITY];
    size_t syntax_plugin_count;
    TuiconSyntaxPluginIdentity pending_plugin_identity;
    unsigned pending_plugin_owner_id;
    bool pending_plugin_active;
    char ports[TUICON_SERIAL_PORT_CAPACITY][TUICON_SERIAL_PATH_CAPACITY];
    size_t port_count;
    bool should_quit;
    bool quit_after_dirty;
    bool osc52_enabled;
    bool needs_redraw;
} TuiconApp;

bool tuicon_app_parse_options(int argc, const char *const argv[], TuiconAppOptions *options,
                              char *error, size_t error_capacity);
void tuicon_app_print_usage(const char *program, FILE *stream);
int tuicon_app_run(const TuiconAppOptions *options);

#endif
