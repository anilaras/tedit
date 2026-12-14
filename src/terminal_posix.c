#include "tedit/terminal.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/*
 * One flag per event: a read-modify-write of a shared bit mask in the main
 * flow could overwrite a bit that a handler sets concurrently.  A flag is
 * only cleared after it was observed as set, so a signal arriving between the
 * read and the clear is coalesced with the one already being handled.
 */
static volatile sig_atomic_t resize_pending;
static volatile sig_atomic_t terminate_pending;
static volatile sig_atomic_t suspend_pending;
static volatile sig_atomic_t resume_pending;

static void tedit_terminal_signal_handler(int signal_number) {
    if (signal_number == SIGWINCH) resize_pending = 1;
    else if (signal_number == SIGTSTP) suspend_pending = 1;
    else if (signal_number == SIGCONT) resume_pending = 1;
    else terminate_pending = 1;
}

bool tedit_terminal_write_all(int fd, const char *data, unsigned length) {
    unsigned offset = 0U;
    while (offset < length) {
        ssize_t result = write(fd, data + offset, (size_t)(length - offset));
        if (result > 0) { offset += (unsigned)result; continue; }
        if (result < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
}

bool tedit_terminal_copy_to_clipboard(const TeditTerminal *terminal, const uint8_t *data, size_t length) {
    enum { TEDIT_TERMINAL_CLIPBOARD_MAX = 4096, TEDIT_CLIPBOARD_OUTPUT_CAPACITY = 5472 };
    char output[TEDIT_CLIPBOARD_OUTPUT_CAPACITY];
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t index = 0U, used = 0U;
    if (terminal == NULL || !terminal->active || data == NULL || length == 0U || length > TEDIT_TERMINAL_CLIPBOARD_MAX) return false;
    output[used++] = '\033'; output[used++] = ']'; output[used++] = '5'; output[used++] = '2';
    output[used++] = ';'; output[used++] = 'c'; output[used++] = ';';
    while (index < length) {
        uint32_t group = (uint32_t)data[index++] << 16U;
        size_t remaining = length - index;
        if (remaining > 0U) group |= (uint32_t)data[index++] << 8U;
        if (remaining > 1U) group |= (uint32_t)data[index++];
        output[used++] = alphabet[(group >> 18U) & 0x3fU];
        output[used++] = alphabet[(group >> 12U) & 0x3fU];
        output[used++] = remaining > 0U ? alphabet[(group >> 6U) & 0x3fU] : '=';
        output[used++] = remaining > 1U ? alphabet[group & 0x3fU] : '=';
    }
    output[used++] = '\a';
    return tedit_terminal_write_all(terminal->output_fd, output, (unsigned)used);
}

void tedit_terminal_install_signal_handlers(void) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = tedit_terminal_signal_handler;
    (void)sigemptyset(&action.sa_mask);
    action.sa_flags = 0;
    (void)sigaction(SIGWINCH, &action, NULL);
    (void)sigaction(SIGINT, &action, NULL);
    (void)sigaction(SIGTERM, &action, NULL);
    (void)sigaction(SIGHUP, &action, NULL);
    (void)sigaction(SIGTSTP, &action, NULL);
    (void)sigaction(SIGCONT, &action, NULL);
    /* A clipboard helper or linter that exits early must produce EPIPE, not
     * kill TEDIT with the terminal still raw and unsaved work in memory. */
    action.sa_handler = SIG_IGN;
    (void)sigaction(SIGPIPE, &action, NULL);
}

static int tedit_terminal_take_flag(volatile sig_atomic_t *flag, int bit) {
    if (*flag == 0) return 0;
    *flag = 0;
    return bit;
}

int tedit_terminal_take_signals(void) {
    return tedit_terminal_take_flag(&resize_pending, TEDIT_TERMINAL_SIGNAL_RESIZE) |
           tedit_terminal_take_flag(&terminate_pending, TEDIT_TERMINAL_SIGNAL_TERMINATE) |
           tedit_terminal_take_flag(&suspend_pending, TEDIT_TERMINAL_SIGNAL_SUSPEND) |
           tedit_terminal_take_flag(&resume_pending, TEDIT_TERMINAL_SIGNAL_RESUMED);
}

bool tedit_terminal_refresh_size(TeditTerminal *terminal) {
    struct winsize size;
    if (terminal == NULL || ioctl(terminal->output_fd, TIOCGWINSZ, &size) != 0) return false;
    terminal->columns = size.ws_col == 0U ? 80 : (int)size.ws_col;
    terminal->rows = size.ws_row == 0U ? 24 : (int)size.ws_row;
    return true;
}

bool tedit_terminal_start(TeditTerminal *terminal, int input_fd, int output_fd, char *error, unsigned error_size) {
    struct termios raw;
    const char *enable = "\x1b[?1049h\x1b[?25l\x1b[?1002h\x1b[?1006h\x1b[?2004h";
    if (terminal == NULL || !isatty(input_fd) || !isatty(output_fd)) {
        if (error != NULL && error_size > 0U) (void)snprintf(error, error_size, "TEDIT requires an interactive terminal");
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
    terminal->active = true;
    if (!tedit_terminal_write_all(output_fd, enable, (unsigned)strlen(enable))) goto failure;
    (void)tedit_terminal_refresh_size(terminal);
    return true;
failure:
    if (error != NULL && error_size > 0U) (void)snprintf(error, error_size, "terminal setup failed: %s", strerror(errno));
    tedit_terminal_restore(terminal);
    return false;
}

ssize_t tedit_terminal_read_input(TeditTerminal *terminal, uint8_t *data, size_t capacity) {
    return read(terminal->input_fd, data, capacity);
}

void tedit_terminal_restore(TeditTerminal *terminal) {
    const char *disable = "\x1b[?2004l\x1b[?1006l\x1b[?1002l\x1b[?1000l\x1b[0 q\x1b[?25h\x1b[?1049l\x1b[0m";
    if (terminal == NULL) return;
    if (terminal->active) (void)tedit_terminal_write_all(terminal->output_fd, disable, (unsigned)strlen(disable));
    if (terminal->has_saved_termios) (void)tcsetattr(terminal->input_fd, TCSAFLUSH, &terminal->saved_termios);
    terminal->active = false;
}
