#include "tuicon/terminal.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum { TUICON_SIGNAL_RESIZE = 1, TUICON_SIGNAL_EXIT = 2 };
static volatile sig_atomic_t signal_flags;

static void tuicon_terminal_signal_handler(int signal_number) {
    if (signal_number == SIGWINCH) signal_flags |= TUICON_SIGNAL_RESIZE;
    else signal_flags |= TUICON_SIGNAL_EXIT;
}

bool tuicon_terminal_write_all(int fd, const char *data, unsigned length) {
    unsigned offset = 0U;
    while (offset < length) {
        ssize_t result = write(fd, data + offset, (size_t)(length - offset));
        if (result > 0) { offset += (unsigned)result; continue; }
        if (result < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
}

void tuicon_terminal_install_signal_handlers(void) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = tuicon_terminal_signal_handler;
    (void)sigemptyset(&action.sa_mask);
    action.sa_flags = 0;
    (void)sigaction(SIGWINCH, &action, NULL);
    (void)sigaction(SIGINT, &action, NULL);
    (void)sigaction(SIGTERM, &action, NULL);
    (void)sigaction(SIGHUP, &action, NULL);
}

int tuicon_terminal_take_signals(void) { int flags = (int)signal_flags; signal_flags = 0; return flags; }

bool tuicon_terminal_refresh_size(TuiconTerminal *terminal) {
    struct winsize size;
    if (terminal == NULL || ioctl(terminal->output_fd, TIOCGWINSZ, &size) != 0) return false;
    terminal->columns = size.ws_col == 0U ? 80 : (int)size.ws_col;
    terminal->rows = size.ws_row == 0U ? 24 : (int)size.ws_row;
    return true;
}

bool tuicon_terminal_start(TuiconTerminal *terminal, int input_fd, int output_fd, char *error, unsigned error_size) {
    struct termios raw;
    const char *enable = "\x1b[?1049h\x1b[?25l\x1b[?1000h\x1b[?1006h\x1b[?2004h";
    if (terminal == NULL || !isatty(input_fd) || !isatty(output_fd)) {
        if (error != NULL && error_size > 0U) (void)snprintf(error, error_size, "TUICON requires an interactive terminal");
        return false;
    }
    memset(terminal, 0, sizeof(*terminal)); terminal->input_fd = input_fd; terminal->output_fd = output_fd;
    if (tcgetattr(input_fd, &terminal->saved_termios) != 0) goto failure;
    terminal->has_saved_termios = true;
    raw = terminal->saved_termios;
    raw.c_iflag &= (tcflag_t)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= (tcflag_t)~OPOST;
    raw.c_cflag |= CS8;
    raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0;
    if (tcsetattr(input_fd, TCSAFLUSH, &raw) != 0) goto failure;
    if (!tuicon_terminal_write_all(output_fd, enable, (unsigned)strlen(enable))) goto failure;
    terminal->active = true;
    (void)tuicon_terminal_refresh_size(terminal);
    return true;
failure:
    if (error != NULL && error_size > 0U) (void)snprintf(error, error_size, "terminal setup failed: %s", strerror(errno));
    tuicon_terminal_restore(terminal);
    return false;
}

void tuicon_terminal_restore(TuiconTerminal *terminal) {
    const char *disable = "\x1b[?2004l\x1b[?1006l\x1b[?1000l\x1b[?25h\x1b[?1049l\x1b[0m";
    if (terminal == NULL) return;
    if (terminal->active) (void)tuicon_terminal_write_all(terminal->output_fd, disable, (unsigned)strlen(disable));
    if (terminal->has_saved_termios) (void)tcsetattr(terminal->input_fd, TCSAFLUSH, &terminal->saved_termios);
    terminal->active = false;
}
