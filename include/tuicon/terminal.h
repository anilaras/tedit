#ifndef TUICON_TERMINAL_H
#define TUICON_TERMINAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <termios.h>

typedef struct TuiconTerminal {
    int input_fd;
    int output_fd;
    struct termios saved_termios;
    bool has_saved_termios;
    bool active;
    int columns;
    int rows;
} TuiconTerminal;

bool tuicon_terminal_start(TuiconTerminal *terminal, int input_fd, int output_fd, char *error, unsigned error_size);
void tuicon_terminal_restore(TuiconTerminal *terminal);
bool tuicon_terminal_refresh_size(TuiconTerminal *terminal);
bool tuicon_terminal_write_all(int fd, const char *data, unsigned length);
bool tuicon_terminal_copy_to_clipboard(const TuiconTerminal *terminal, const uint8_t *data, size_t length);
void tuicon_terminal_install_signal_handlers(void);
int tuicon_terminal_take_signals(void);

#endif
