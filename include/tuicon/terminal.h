#ifndef TUICON_TERMINAL_H
#define TUICON_TERMINAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#ifndef _WIN32
#include <termios.h>
#endif

typedef struct TuiconTerminal {
    int input_fd;
    int output_fd;
#ifdef _WIN32
    unsigned long saved_input_mode;
    unsigned long saved_output_mode;
    unsigned saved_input_cp;
    unsigned saved_output_cp;
    unsigned long saved_cursor_size;
    bool saved_cursor_visible;
    int saved_output_translation;
    bool has_saved_modes;
#else
    struct termios saved_termios;
    bool has_saved_termios;
#endif
    bool active;
    int columns;
    int rows;
} TuiconTerminal;

bool tuicon_terminal_start(TuiconTerminal *terminal, int input_fd, int output_fd, char *error, unsigned error_size);
/* Returns bytes, zero for non-key input, or -1 on error. Never waits for a full line. */
ssize_t tuicon_terminal_read_input(TuiconTerminal *terminal, uint8_t *data, size_t capacity);
void tuicon_terminal_restore(TuiconTerminal *terminal);
bool tuicon_terminal_refresh_size(TuiconTerminal *terminal);
bool tuicon_terminal_write_all(int fd, const char *data, unsigned length);
bool tuicon_terminal_copy_to_clipboard(const TuiconTerminal *terminal, const uint8_t *data, size_t length);
void tuicon_terminal_install_signal_handlers(void);
int tuicon_terminal_take_signals(void);

#endif
