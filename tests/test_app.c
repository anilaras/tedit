#include "tedit/app.h"
#include "tedit/plugin_trust.h"
#include "tedit/syntax_plugin.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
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
        _exit(tedit_app_run(NULL) == 1 ? 0 : 1);
    }
    do {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    return waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool test_app_enable_persistent_test_plugin(
    const char *temporary, char *marker, size_t marker_capacity) {
#if TEDIT_HAVE_DLOPEN
    TeditSyntaxPluginIdentity identity;
    char error[TEDIT_APP_ERROR_CAPACITY];
    struct stat status;
    int result = snprintf(
        marker, marker_capacity, "%s/plugin-loaded", temporary);
    if (result < 0 || (size_t)result >= marker_capacity ||
        !tedit_syntax_plugin_inspect(
            "build/test-fake-syntax.so", &identity,
            error, sizeof(error)) ||
        !tedit_plugin_trust_add(&identity, error, sizeof(error)) ||
        !tedit_plugin_registry_add(&identity, error, sizeof(error)) ||
        setenv("TEDIT_TEST_PLUGIN_MARKER", marker, 1) != 0 ||
        !test_app_noninteractive_startup() ||
        stat(marker, &status) != 0 || status.st_size <= 0) {
        return false;
    }
#else
    (void)temporary;
    (void)marker;
    (void)marker_capacity;
    if (!test_app_noninteractive_startup()) return false;
#endif
    return true;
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
        _exit(tedit_app_run(NULL));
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

static bool test_app_spawn_pty(int *master_out, pid_t *child_out) {
    struct winsize size = { .ws_row = 24U, .ws_col = 80U };
    char *slave_name;
    pid_t child;
    int master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0) {
        if (master >= 0) (void)close(master);
        return false;
    }
    slave_name = ptsname(master);
    if (slave_name == NULL || ioctl(master, TIOCSWINSZ, &size) != 0) {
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
        if (slave < 0 || dup2(slave, STDIN_FILENO) < 0 ||
            dup2(slave, STDOUT_FILENO) < 0 || dup2(slave, STDERR_FILENO) < 0) {
            _exit(2);
        }
        if (slave > STDERR_FILENO) (void)close(slave);
        (void)close(master);
        _exit(tedit_app_run(NULL));
    }
    *master_out = master;
    *child_out = child;
    return true;
}

/*
 * The renderer only redraws changed cells, so text has to be checked on a
 * reconstructed screen.  Only absolute cursor positioning matters for that;
 * every non-ASCII character is recorded as '?'.
 */
typedef struct TestAppScreen {
    char rows[24][81];
    int x, y, state, parameters[2], parameter_count;
} TestAppScreen;

static TestAppScreen test_app_screen;

static void test_app_screen_reset(void) {
    int row;
    memset(&test_app_screen, 0, sizeof(test_app_screen));
    for (row = 0; row < 24; row++) memset(test_app_screen.rows[row], ' ', 80U);
}

static void test_app_screen_feed(const uint8_t *data, size_t length) {
    TestAppScreen *screen = &test_app_screen;
    size_t index;
    for (index = 0U; index < length; index++) {
        uint8_t byte = data[index];
        if (screen->state == 1) {
            screen->state = byte == (uint8_t)'[' ? 2 : 0;
            screen->parameters[0] = screen->parameters[1] = 0;
            screen->parameter_count = 0;
        } else if (screen->state == 2) {
            if (byte >= (uint8_t)'0' && byte <= (uint8_t)'9') {
                int *value = &screen->parameters[screen->parameter_count];
                if (*value < 1000) *value = *value * 10 + (byte - (uint8_t)'0');
            } else if (byte == (uint8_t)';') {
                if (screen->parameter_count < 1) screen->parameter_count++;
            } else if (byte >= 0x40U && byte <= 0x7eU) {
                if (byte == (uint8_t)'H') {
                    screen->y = screen->parameters[0] > 0 ? screen->parameters[0] - 1 : 0;
                    screen->x = screen->parameters[1] > 0 ? screen->parameters[1] - 1 : 0;
                }
                screen->state = 0;
            }
        } else if (byte == 0x1bU) {
            screen->state = 1;
        } else if (byte >= 0x20U && byte != 0x7fU && (byte & 0xc0U) != 0x80U) {
            if (screen->y >= 0 && screen->y < 24 && screen->x >= 0 && screen->x < 80) {
                screen->rows[screen->y][screen->x] = byte < 0x80U ? (char)byte : '?';
            }
            screen->x++;
        }
    }
}

static bool test_app_screen_contains(const char *needle) {
    int row;
    for (row = 0; row < 24; row++) {
        if (strstr(test_app_screen.rows[row], needle) != NULL) return true;
    }
    return false;
}

/*
 * Reads screen output for up to timeout_ms.  Returns true once needle is on
 * the screen, or after the full wait when needle is NULL (used to let queued
 * keys be processed).
 */
static bool test_app_pty_expect(int master, const char *needle, int timeout_ms) {
    uint8_t raw[4096];
    struct pollfd descriptor = { .fd = master, .events = POLLIN, .revents = 0 };
    int waited;
    for (waited = 0; waited < timeout_ms; waited += 20) {
        descriptor.revents = 0;
        if (poll(&descriptor, 1U, 20) > 0 && (descriptor.revents & POLLIN) != 0) {
            ssize_t count = read(master, raw, sizeof(raw));
            if (count > 0) {
                test_app_screen_feed(raw, (size_t)count);
                if (needle != NULL && test_app_screen_contains(needle)) return true;
            }
        }
    }
    return needle == NULL;
}

static bool test_app_pty_send(int master, const char *keys, const char *needle) {
    size_t length = strlen(keys);
    return write(master, keys, length) == (ssize_t)length &&
           test_app_pty_expect(master, needle, needle != NULL ? 2000 : 300);
}

static bool test_app_finish_child(pid_t child, int master, bool *exited_early) {
    int status = 0, attempt;
    pid_t waited = waitpid(child, &status, WNOHANG);
    bool exited = waited == child;
    *exited_early = exited;
    if (!exited) {
        /* Quit, discarding whatever is still unsaved. */
        (void)test_app_pty_send(master, "\x11", "Unsaved Changes");
        (void)test_app_pty_send(master, "d", NULL);
    }
    for (attempt = 0; attempt < 100 && !exited; attempt++) {
        waited = waitpid(child, &status, WNOHANG);
        if (waited == child) exited = true;
        else (void)test_app_pty_expect(master, NULL, 20);
    }
    if (!exited) {
        (void)kill(child, SIGKILL);
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
    }
    (void)close(master);
    return exited && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/*
 * Cancelling the file browser opened by "Save" in the quit prompt must cancel
 * the quit.  It used to stay armed, so discarding an unrelated tab later
 * resumed the quit and the next Discard exited the application.
 */
static bool test_app_quit_cancel_through_browser(void) {
    int master;
    pid_t child;
    bool exited_early = true, steps;
    test_app_screen_reset();
    if (!test_app_spawn_pty(&master, &child)) return false;
    steps = test_app_pty_expect(master, "Text 1", 2000) &&
            test_app_pty_send(master, "x", NULL) &&
            test_app_pty_send(master, "\x11", "Unsaved Changes") &&
            test_app_pty_send(master, "s", "File Browser") &&
            test_app_pty_send(master, "\x1b", NULL) &&
            test_app_pty_send(master, "\x0e", "Text 2") &&
            test_app_pty_send(master, "y", NULL) &&
            test_app_pty_send(master, "\x17", "Unsaved Changes") &&
            test_app_pty_send(master, "d", NULL) &&
            test_app_pty_send(master, "d", NULL);
    return test_app_finish_child(child, master, &exited_early) && steps && !exited_early;
}

/*
 * A bracketed paste is inserted as one edit: a single undo removes all of it.
 * It used to be one undo step per pasted byte.
 */
static bool test_app_paste_single_undo(void) {
    int master;
    pid_t child;
    bool exited_early = true, steps;
    test_app_screen_reset();
    if (!test_app_spawn_pty(&master, &child)) return false;
    steps = test_app_pty_expect(master, "Text 1", 2000) &&
            test_app_pty_send(master, "\x1b[200~PQXZ1\r\nPQXZ2\x1b[201~", "PQXZ2") &&
            test_app_screen_contains("PQXZ1") &&
            test_app_pty_send(master, "\x1a", NULL) &&
            !test_app_screen_contains("PQXZ1") && !test_app_screen_contains("PQXZ");
    return test_app_finish_child(child, master, &exited_early) && steps && !exited_early;
}

bool test_app(void) {
    char temporary[] = "/tmp/tedit-app-config-XXXXXX";
    char directory[TEDIT_FILE_PATH_CAPACITY];
    char trust_path[TEDIT_FILE_PATH_CAPACITY];
    char registry_path[TEDIT_FILE_PATH_CAPACITY];
    char marker[TEDIT_FILE_PATH_CAPACITY] = "";
    const char *current_xdg = getenv("XDG_CONFIG_HOME");
    const char *current_marker = getenv("TEDIT_TEST_PLUGIN_MARKER");
    char *saved_xdg = current_xdg != NULL ? strdup(current_xdg) : NULL;
    char *saved_marker =
        current_marker != NULL ? strdup(current_marker) : NULL;
    bool had_xdg = current_xdg != NULL;
    bool had_marker = current_marker != NULL;
    bool ok;
    int result;
    if ((had_xdg && saved_xdg == NULL) ||
        (had_marker && saved_marker == NULL)) {
        free(saved_xdg);
        free(saved_marker);
        return false;
    }
    if (mkdtemp(temporary) == NULL ||
        setenv("XDG_CONFIG_HOME", temporary, 1) != 0) {
        (void)rmdir(temporary);
        free(saved_xdg);
        free(saved_marker);
        return false;
    }
    ok = test_app_enable_persistent_test_plugin(
             temporary, marker, sizeof(marker)) &&
         test_app_editor_default() && test_app_quit_cancel_through_browser() &&
         test_app_paste_single_undo();
    result = snprintf(
        directory, sizeof(directory), "%s/tedit", temporary);
    if (result >= 0 && (size_t)result < sizeof(directory)) {
        result = snprintf(
            trust_path, sizeof(trust_path),
            "%s/trusted-plugins", directory);
        if (result >= 0 && (size_t)result < sizeof(trust_path)) {
            (void)unlink(trust_path);
        }
        result = snprintf(
            registry_path, sizeof(registry_path),
            "%s/enabled-plugins", directory);
        if (result >= 0 && (size_t)result < sizeof(registry_path)) {
            (void)unlink(registry_path);
        }
        (void)rmdir(directory);
    }
    (void)unlink(marker);
    (void)rmdir(temporary);
    if ((had_xdg &&
         setenv("XDG_CONFIG_HOME", saved_xdg, 1) != 0) ||
        (!had_xdg && unsetenv("XDG_CONFIG_HOME") != 0)) {
        ok = false;
    }
    if ((had_marker &&
         setenv("TEDIT_TEST_PLUGIN_MARKER", saved_marker, 1) != 0) ||
        (!had_marker && unsetenv("TEDIT_TEST_PLUGIN_MARKER") != 0)) {
        ok = false;
    }
    free(saved_xdg);
    free(saved_marker);
    return ok;
}
