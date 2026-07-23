#include "tuicon/app.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

bool test_app(void);

static bool test_app_noninteractive_startup(void) {
    pid_t child;
    pid_t waited;
    int status;

    child = fork();
    if (child < 0) return false;
    if (child == 0) {
        /*
         * Force the non-interactive startup path even when make test is run
         * from a terminal.  A signal here catches startup stack regressions.
         */
        (void)close(STDIN_FILENO);
        (void)close(STDOUT_FILENO);
        (void)close(STDERR_FILENO);
        _exit(tuicon_app_run(NULL) == 1 ? 0 : 1);
    }
    do {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    return waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static size_t test_app_strip_ansi(const uint8_t *input, size_t length,
                                  char *output, size_t capacity) {
    enum { TEST_TEXT, TEST_ESCAPE, TEST_CSI } state = TEST_TEXT;
    size_t input_index;
    size_t output_length = 0U;
    for (input_index = 0U; input_index < length; input_index++) {
        uint8_t byte = input[input_index];
        if (state == TEST_TEXT) {
            if (byte == 0x1bU) {
                state = TEST_ESCAPE;
            } else if (byte >= 0x20U && byte != 0x7fU &&
                       output_length + 1U < capacity) {
                output[output_length++] = (char)byte;
            }
        } else if (state == TEST_ESCAPE) {
            state = byte == (uint8_t)'[' ? TEST_CSI : TEST_TEXT;
        } else if (byte >= 0x40U && byte <= 0x7eU) {
            state = TEST_TEXT;
        }
    }
    if (capacity > 0U) output[output_length] = '\0';
    return output_length;
}

static bool test_app_editor_default(void) {
    uint8_t raw[65536];
    uint8_t discard[4096];
    char visible[65536];
    char *slave_name;
    struct winsize size = { .ws_row = 24U, .ws_col = 80U };
    struct pollfd descriptor;
    size_t raw_length = 0U;
    pid_t child;
    int master;
    int status = 0;
    int attempt;
    bool found = false;
    bool serial_found = false;
    bool text_from_serial_found = false;
    bool exited = false;

    master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0) {
        if (master >= 0) (void)close(master);
        return false;
    }
    slave_name = ptsname(master);
    if (slave_name == NULL ||
        ioctl(master, TIOCSWINSZ, &size) != 0) {
        (void)close(master);
        return false;
    }
    child = fork();
    if (child < 0) {
        (void)close(master);
        return false;
    }
    if (child == 0) {
        int slave;
        if (setsid() < 0) _exit(2);
        slave = open(slave_name, O_RDWR);
        if (slave < 0 ||
            dup2(slave, STDIN_FILENO) < 0 ||
            dup2(slave, STDOUT_FILENO) < 0 ||
            dup2(slave, STDERR_FILENO) < 0) {
            _exit(2);
        }
        if (slave > STDERR_FILENO) (void)close(slave);
        (void)close(master);
        _exit(tuicon_app_run(NULL));
    }
    descriptor = (struct pollfd){
        .fd = master, .events = POLLIN, .revents = 0
    };
    for (attempt = 0; attempt < 40 && !found; attempt++) {
        int poll_result = poll(&descriptor, 1U, 50);
        if (poll_result > 0 && (descriptor.revents & POLLIN) != 0) {
            ssize_t count = read(
                master, raw + raw_length, sizeof(raw) - raw_length);
            if (count > 0) {
                raw_length += (size_t)count;
                (void)test_app_strip_ansi(
                    raw, raw_length, visible, sizeof(visible));
                found = strstr(visible, "Text 1") != NULL &&
                        strstr(visible, "text editor") != NULL;
            }
        }
    }
    if (found) {
        const uint8_t new_serial = 20U;
        (void)write(master, &new_serial, 1U);
        for (attempt = 0; attempt < 40 && !serial_found; attempt++) {
            int poll_result = poll(&descriptor, 1U, 50);
            if (poll_result > 0 && (descriptor.revents & POLLIN) != 0 &&
                raw_length < sizeof(raw)) {
                ssize_t count = read(
                    master, raw + raw_length, sizeof(raw) - raw_length);
                if (count > 0) {
                    raw_length += (size_t)count;
                    (void)test_app_strip_ansi(
                        raw, raw_length, visible, sizeof(visible));
                    serial_found = strstr(visible, "Terminal 2") != NULL;
                }
            }
        }
    }
    if (serial_found) {
        const uint8_t new_text = 14U;
        (void)write(master, &new_text, 1U);
        for (attempt = 0; attempt < 40 && !text_from_serial_found; attempt++) {
            int poll_result = poll(&descriptor, 1U, 50);
            if (poll_result > 0 && (descriptor.revents & POLLIN) != 0 &&
                raw_length < sizeof(raw)) {
                ssize_t count = read(
                    master, raw + raw_length, sizeof(raw) - raw_length);
                if (count > 0) {
                    raw_length += (size_t)count;
                    (void)test_app_strip_ansi(
                        raw, raw_length, visible, sizeof(visible));
                    text_from_serial_found =
                        strstr(visible, "Text 3") != NULL;
                }
            }
        }
    }
    {
        const uint8_t quit = 17U;
        (void)write(master, &quit, 1U);
    }
    for (attempt = 0; attempt < 100; attempt++) {
        pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child) {
            exited = true;
            break;
        }
        if (waited < 0 && errno != EINTR) break;
        descriptor.revents = 0;
        if (poll(&descriptor, 1U, 10) > 0 &&
            (descriptor.revents & POLLIN) != 0) {
            (void)read(master, discard, sizeof(discard));
        }
    }
    if (!exited) {
        (void)kill(child, SIGTERM);
        for (attempt = 0; attempt < 100; attempt++) {
            pid_t waited = waitpid(child, &status, WNOHANG);
            if (waited == child) {
                exited = true;
                break;
            }
            if (waited < 0 && errno != EINTR) break;
            descriptor.revents = 0;
            if (poll(&descriptor, 1U, 10) > 0 &&
                (descriptor.revents & POLLIN) != 0) {
                (void)read(master, discard, sizeof(discard));
            }
        }
    }
    if (!exited) {
        (void)kill(child, SIGKILL);
        while (waitpid(child, &status, 0) < 0 &&
               errno == EINTR) {
        }
    }
    (void)close(master);
    return found && serial_found && text_from_serial_found &&
           exited && WIFEXITED(status) &&
           WEXITSTATUS(status) == 0;
}

bool test_app(void) {
    return test_app_noninteractive_startup() &&
           test_app_editor_default();
}
