#include "tedit/system_clipboard.h"
#include "tedit/terminal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

bool test_system_clipboard(void);

static bool clipboard_test_write(int fd, const uint8_t *data, size_t length) {
    while (length > 0U) {
        ssize_t count = write(fd, data, length);
        if (count <= 0) return false;
        data += (size_t)count; length -= (size_t)count;
    }
    return true;
}

static bool clipboard_test_script(const char *path, const char *content) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
    bool ok;
    if (fd < 0) return false;
    ok = clipboard_test_write(fd, (const uint8_t *)content, strlen(content)) &&
         fchmod(fd, 0700) == 0 && close(fd) == 0;
    if (!ok) (void)close(fd);
    return ok;
}

static TeditClipboardProcessResult clipboard_test_wait(
    TeditSystemClipboard *clipboard) {
    size_t attempts;
    for (attempts = 0U; attempts < 50U; attempts++) {
        struct pollfd descriptor = {
            .fd = clipboard->fd,
            .events = tedit_system_clipboard_events(clipboard),
            .revents = 0
        };
        TeditClipboardProcessResult result;
        if (descriptor.fd >= 0 && descriptor.events != 0) {
            (void)poll(&descriptor, 1U, 100);
        } else {
            /*
             * Once the producer pipe is drained/closed, completion is
             * reported by waitpid().  Give the helper a scheduling point
             * instead of exhausting this bounded loop in a tight spin.
             */
            (void)poll(NULL, 0U, 10);
        }
        result = tedit_system_clipboard_process(clipboard,
                                                 descriptor.revents);
        if (result != TEDIT_CLIPBOARD_PROCESS_NONE) return result;
    }
    return TEDIT_CLIPBOARD_PROCESS_FAILED;
}

/*
 * Starts paste with the test's own stdin holding bytes and stderr on a pipe.
 * The helper must see /dev/null on stdin (its `cat` adds nothing) and its
 * stderr must not reach ours.
 */
static bool clipboard_test_isolated_paste(TeditSystemClipboard *clipboard) {
    int input[2] = { -1, -1 }, errors[2] = { -1, -1 };
    int saved_input = dup(STDIN_FILENO), saved_error = dup(STDERR_FILENO);
    bool started = false, quiet = false;
    char noise[16];
    if (saved_input < 0 || saved_error < 0 || pipe(input) != 0 || pipe(errors) != 0 ||
        write(input[1], "leak", 4U) != 4 || close(input[1]) != 0) goto done;
    input[1] = -1;
    if (dup2(input[0], STDIN_FILENO) < 0 || dup2(errors[1], STDERR_FILENO) < 0) goto done;
    started = tedit_system_clipboard_start_paste(clipboard);
done:
    if (saved_input >= 0) { (void)dup2(saved_input, STDIN_FILENO); (void)close(saved_input); }
    if (saved_error >= 0) { (void)dup2(saved_error, STDERR_FILENO); (void)close(saved_error); }
    if (input[0] >= 0) (void)close(input[0]);
    if (input[1] >= 0) (void)close(input[1]);
    if (errors[1] >= 0) (void)close(errors[1]);
    if (started && clipboard_test_wait(clipboard) == TEDIT_CLIPBOARD_PROCESS_COMPLETE && errors[0] >= 0) {
        /* All writers are gone once the helper exited: EOF means no noise. */
        quiet = read(errors[0], noise, sizeof(noise)) == 0;
    }
    if (errors[0] >= 0) (void)close(errors[0]);
    return quiet;
}

/*
 * A copy helper that exits without reading must fail the copy and must not
 * kill TEDIT.  Runs in a child so a SIGPIPE death is observable.
 * use_handlers == false: default SIGPIPE; POLLERR/POLLHUP must stop writing.
 * use_handlers == true: TEDIT's handlers (SIGPIPE ignored); a stale POLLOUT
 * write must fail with EPIPE instead.
 */
static bool clipboard_test_early_exit(bool use_handlers) {
    pid_t child;
    int status;
    (void)fflush(stdout); (void)fflush(stderr);
    child = fork();
    if (child < 0) return false;
    if (child == 0) {
        enum { LARGE = 1024 * 1024 };
        TeditSystemClipboard clipboard;
        uint8_t *large = calloc(1U, LARGE);
        short revents = 0;
        unsigned attempts;
        if (use_handlers) tedit_terminal_install_signal_handlers();
        tedit_system_clipboard_init(&clipboard, LARGE);
        if (large == NULL || !tedit_system_clipboard_start_copy(&clipboard, large, LARGE, false)) _exit(2);
        for (attempts = 0U; attempts < 500U && (revents & (POLLERR | POLLHUP)) == 0; attempts++) {
            struct pollfd descriptor = { .fd = clipboard.fd, .events = POLLOUT, .revents = 0 };
            (void)poll(NULL, 0U, 10);
            (void)poll(&descriptor, 1U, 0);
            revents = descriptor.revents;
        }
        if ((revents & (POLLERR | POLLHUP)) == 0) _exit(3);
        if (tedit_system_clipboard_process(&clipboard, use_handlers ? POLLOUT : revents) !=
            TEDIT_CLIPBOARD_PROCESS_FAILED) _exit(4);
        tedit_system_clipboard_destroy(&clipboard);
        free(large);
        _exit(0);
    }
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool test_system_clipboard(void) {
    char directory[] = "/tmp/tedit-clipboard-test-XXXXXX";
    char copy_program[4096] = { 0 }, paste_program[4096] = { 0 };
    char copied_path[4096] = { 0 }, copy_script[8192];
    const char *path_environment = getenv("PATH");
    const char *wayland_environment = getenv("WAYLAND_DISPLAY");
    const char *display_environment = getenv("DISPLAY");
    char *saved_path = path_environment != NULL ? strdup(path_environment) : NULL;
    char *saved_wayland = wayland_environment != NULL ?
                          strdup(wayland_environment) : NULL;
    char *saved_display = display_environment != NULL ?
                          strdup(display_environment) : NULL;
    static const uint8_t copied[] = "internal bytes";
    static const uint8_t pasted[] = "external bytes";
    TeditSystemClipboard clipboard;
    const uint8_t *result_data;
    size_t result_length;
    int result, fd = -1;
    bool ok = false;
    if (mkdtemp(directory) == NULL) goto done;
    result = snprintf(copy_program, sizeof(copy_program), "%s/wl-copy", directory);
    if (result < 0 || (size_t)result >= sizeof(copy_program)) goto done;
    result = snprintf(paste_program, sizeof(paste_program), "%s/wl-paste", directory);
    if (result < 0 || (size_t)result >= sizeof(paste_program)) goto done;
    result = snprintf(copied_path, sizeof(copied_path), "%s/copied", directory);
    if (result < 0 || (size_t)result >= sizeof(copied_path)) goto done;
    result = snprintf(copy_script, sizeof(copy_script),
                      "#!/bin/sh\n/bin/cat > '%s'\n", copied_path);
    if (result < 0 || (size_t)result >= sizeof(copy_script) ||
        !clipboard_test_script(copy_program, copy_script) ||
        !clipboard_test_script(paste_program,
                               "#!/bin/sh\nprintf 'external bytes'\n/bin/cat\n"
                               "printf 'helper noise' >&2\n") ||
        setenv("PATH", directory, 1) != 0 ||
        setenv("WAYLAND_DISPLAY", "tedit-test", 1) != 0 ||
        unsetenv("DISPLAY") != 0) goto done;
    tedit_system_clipboard_init(&clipboard, 1024U);
    if (!tedit_system_clipboard_start_copy(&clipboard, copied,
                                            sizeof(copied) - 1U, false) ||
        clipboard_test_wait(&clipboard) != TEDIT_CLIPBOARD_PROCESS_COMPLETE) {
        tedit_system_clipboard_destroy(&clipboard); goto done;
    }
    fd = open(copied_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        tedit_system_clipboard_destroy(&clipboard); goto done;
    }
    {
        uint8_t data[32];
        ssize_t count = read(fd, data, sizeof(data));
        (void)close(fd); fd = -1;
        if (count != (ssize_t)(sizeof(copied) - 1U) ||
            memcmp(data, copied, sizeof(copied) - 1U) != 0) {
            tedit_system_clipboard_destroy(&clipboard); goto done;
        }
    }
    if (!clipboard_test_isolated_paste(&clipboard)) {
        tedit_system_clipboard_destroy(&clipboard); goto done;
    }
    result_data = tedit_system_clipboard_data(&clipboard, &result_length);
    if (result_length != sizeof(pasted) - 1U ||
        memcmp(result_data, pasted, result_length) != 0) {
        tedit_system_clipboard_destroy(&clipboard); goto done;
    }
    tedit_system_clipboard_destroy(&clipboard);
    /* Copy helper that exits immediately while a large copy is pending. */
    if (unlink(copy_program) != 0 ||
        !clipboard_test_script(copy_program, "#!/bin/sh\nexit 0\n") ||
        !clipboard_test_early_exit(false) || !clipboard_test_early_exit(true)) goto done;
    ok = true;
done:
    if (saved_path != NULL) (void)setenv("PATH", saved_path, 1);
    else (void)unsetenv("PATH");
    if (saved_wayland != NULL) (void)setenv("WAYLAND_DISPLAY", saved_wayland, 1);
    else (void)unsetenv("WAYLAND_DISPLAY");
    if (saved_display != NULL) (void)setenv("DISPLAY", saved_display, 1);
    else (void)unsetenv("DISPLAY");
    free(saved_path); free(saved_wayland); free(saved_display);
    if (fd >= 0) (void)close(fd);
    if (copied_path[0] != '\0') (void)unlink(copied_path);
    if (copy_program[0] != '\0') (void)unlink(copy_program);
    if (paste_program[0] != '\0') (void)unlink(paste_program);
    (void)rmdir(directory);
    return ok;
}
