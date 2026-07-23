#include "tuicon/system_clipboard.h"

#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static TuiconClipboardProcessResult clipboard_test_wait(
    TuiconSystemClipboard *clipboard) {
    size_t attempts;
    for (attempts = 0U; attempts < 50U; attempts++) {
        struct pollfd descriptor = {
            .fd = clipboard->fd,
            .events = tuicon_system_clipboard_events(clipboard),
            .revents = 0
        };
        TuiconClipboardProcessResult result;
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
        result = tuicon_system_clipboard_process(clipboard,
                                                 descriptor.revents);
        if (result != TUICON_CLIPBOARD_PROCESS_NONE) return result;
    }
    return TUICON_CLIPBOARD_PROCESS_FAILED;
}

bool test_system_clipboard(void) {
    char directory[] = "/tmp/tuicon-clipboard-test-XXXXXX";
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
    TuiconSystemClipboard clipboard;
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
                               "#!/bin/sh\nprintf 'external bytes'\n") ||
        setenv("PATH", directory, 1) != 0 ||
        setenv("WAYLAND_DISPLAY", "tuicon-test", 1) != 0 ||
        unsetenv("DISPLAY") != 0) goto done;
    tuicon_system_clipboard_init(&clipboard, 1024U);
    if (!tuicon_system_clipboard_start_copy(&clipboard, copied,
                                            sizeof(copied) - 1U, false) ||
        clipboard_test_wait(&clipboard) != TUICON_CLIPBOARD_PROCESS_COMPLETE) {
        tuicon_system_clipboard_destroy(&clipboard); goto done;
    }
    fd = open(copied_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        tuicon_system_clipboard_destroy(&clipboard); goto done;
    }
    {
        uint8_t data[32];
        ssize_t count = read(fd, data, sizeof(data));
        (void)close(fd); fd = -1;
        if (count != (ssize_t)(sizeof(copied) - 1U) ||
            memcmp(data, copied, sizeof(copied) - 1U) != 0) {
            tuicon_system_clipboard_destroy(&clipboard); goto done;
        }
    }
    if (!tuicon_system_clipboard_start_paste(&clipboard) ||
        clipboard_test_wait(&clipboard) != TUICON_CLIPBOARD_PROCESS_COMPLETE) {
        tuicon_system_clipboard_destroy(&clipboard); goto done;
    }
    result_data = tuicon_system_clipboard_data(&clipboard, &result_length);
    if (result_length != sizeof(pasted) - 1U ||
        memcmp(result_data, pasted, result_length) != 0) {
        tuicon_system_clipboard_destroy(&clipboard); goto done;
    }
    tuicon_system_clipboard_destroy(&clipboard);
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
