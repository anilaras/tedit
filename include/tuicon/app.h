#ifndef TUICON_APP_H
#define TUICON_APP_H

#include <stdbool.h>
#include "tuicon/input.h"
#include "tuicon/renderer.h"
#include "tuicon/serial.h"
#include "tuicon/terminal.h"
#include "tuicon/ui.h"

typedef struct TuiconApp {
    TuiconTerminal terminal;
    TuiconRenderer renderer;
    TuiconInputDecoder input;
    TuiconSerial serial;
    TuiconUi ui;
    int log_fd;
    bool should_quit;
    bool needs_redraw;
} TuiconApp;

int tuicon_app_run(void);

#endif
