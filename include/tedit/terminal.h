#ifndef TEDIT_TERMINAL_H
#define TEDIT_TERMINAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#ifndef _WIN32
#include <termios.h>
#endif

typedef struct TeditTerminal {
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
} TeditTerminal;

bool tedit_terminal_start(TeditTerminal *terminal, int input_fd, int output_fd, char *error, unsigned error_size);
/* Returns bytes, zero for non-key input, or -1 on error. Never waits for a full line. */
ssize_t tedit_terminal_read_input(TeditTerminal *terminal, uint8_t *data, size_t capacity);
void tedit_terminal_restore(TeditTerminal *terminal);
bool tedit_terminal_refresh_size(TeditTerminal *terminal);
bool tedit_terminal_write_all(int fd, const char *data, unsigned length);
bool tedit_terminal_copy_to_clipboard(const TeditTerminal *terminal, const uint8_t *data, size_t length);
void tedit_terminal_install_signal_handlers(void);
int tedit_terminal_take_signals(void);

#endif
