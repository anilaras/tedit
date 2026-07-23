#ifndef TUICON_APP_H
#define TUICON_APP_H

#include <stdbool.h>
#include <stdio.h>
#include "tuicon/input.h"
#include "tuicon/renderer.h"
#include "tuicon/serial.h"
#include "tuicon/terminal.h"
#include "tuicon/terminal_emulator.h"
#include "tuicon/ui.h"

enum { TUICON_TAB_CAPACITY = TUICON_UI_TAB_CAPACITY };
enum { TUICON_APP_ERROR_CAPACITY = 160 };

typedef struct TuiconAppOptions {
    TuiconSerialConfig serial_config;
    TuiconCursorStyle cursor_style;
    char device[TUICON_SERIAL_PATH_CAPACITY];
    bool connect_on_start;
    bool show_help;
    bool show_version;
} TuiconAppOptions;
typedef struct TuiconTab {
    TuiconSerial serial;
    TuiconTerminalEmulator emulator;
    TuiconUi ui;
    int log_fd;
    unsigned id;
    char title[TUICON_TAB_TITLE_CAPACITY];
} TuiconTab;

typedef struct TuiconApp {
    TuiconTerminal terminal;
    TuiconRenderer renderer;
    TuiconInputDecoder input;
    TuiconTab tabs[TUICON_TAB_CAPACITY];
    size_t tab_count;
    size_t active_tab;
    unsigned next_tab_id;
    char ports[TUICON_SERIAL_PORT_CAPACITY][TUICON_SERIAL_PATH_CAPACITY];
    size_t port_count;
    bool should_quit;
    bool needs_redraw;
} TuiconApp;

bool tuicon_app_parse_options(int argc, const char *const argv[], TuiconAppOptions *options,
                              char *error, size_t error_capacity);
void tuicon_app_print_usage(const char *program, FILE *stream);
int tuicon_app_run(const TuiconAppOptions *options);

#endif
