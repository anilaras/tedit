#ifndef TUICON_APP_H
#define TUICON_APP_H

#include <stdbool.h>
#include "tuicon/input.h"
#include "tuicon/renderer.h"
#include "tuicon/serial.h"
#include "tuicon/terminal.h"
#include "tuicon/ui.h"

enum { TUICON_TAB_CAPACITY = TUICON_UI_TAB_CAPACITY };
typedef struct TuiconTab {
    TuiconSerial serial;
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

int tuicon_app_run(void);

#endif
