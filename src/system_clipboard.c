#include "tedit/system_clipboard.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum { TEDIT_CLIPBOARD_TIMEOUT_SECONDS = 3 };

static bool tedit_system_clipboard_program_exists(const char *program) {
    const char *path = getenv("PATH"), *position;
    if (path == NULL || program == NULL) return false;
    position = path;
    while (true) {
        const char *end = strchr(position, ':');
        size_t directory_length = end != NULL ? (size_t)(end - position) : strlen(position);
        char candidate[4096];
        int result;
        if (directory_length == 0U) {
            result = snprintf(candidate, sizeof(candidate), "./%s", program);
        } else if (directory_length <= 4000U) {
            result = snprintf(candidate, sizeof(candidate), "%.*s/%s",
                              (int)directory_length, position, program);
        } else {
            result = -1;
        }
        if (result > 0 && (size_t)result < sizeof(candidate) &&
            access(candidate, X_OK) == 0) return true;
        if (end == NULL) break;
        position = end + 1;
    }
    return false;
}

static TeditClipboardBackend tedit_system_clipboard_backend(
    TeditClipboardJobKind kind) {
    if (getenv("WAYLAND_DISPLAY") != NULL &&
        tedit_system_clipboard_program_exists(
            kind == TEDIT_CLIPBOARD_JOB_COPY ? "wl-copy" : "wl-paste")) {
        return TEDIT_CLIPBOARD_BACKEND_WAYLAND;
    }
    if (getenv("DISPLAY") != NULL &&
        tedit_system_clipboard_program_exists("xclip")) {
        return TEDIT_CLIPBOARD_BACKEND_XCLIP;
    }
    if (getenv("DISPLAY") != NULL &&
        tedit_system_clipboard_program_exists("xsel")) {
        return TEDIT_CLIPBOARD_BACKEND_XSEL;
    }
#if defined(__APPLE__)
    if (tedit_system_clipboard_program_exists(
            kind == TEDIT_CLIPBOARD_JOB_COPY ? "pbcopy" : "pbpaste")) {
        return TEDIT_CLIPBOARD_BACKEND_MACOS;
    }
#else
    (void)kind;
#endif
    return TEDIT_CLIPBOARD_BACKEND_NONE;
}

void tedit_system_clipboard_init(TeditSystemClipboard *clipboard,
                                  size_t max_bytes) {
    if (clipboard == NULL) return;
    memset(clipboard, 0, sizeof(*clipboard));
    clipboard->pid = -1; clipboard->fd = -1; clipboard->max_bytes = max_bytes;
}

static void tedit_system_clipboard_cancel(TeditSystemClipboard *clipboard,
                                           bool keep_result) {
    if (clipboard->fd >= 0) {
        (void)close(clipboard->fd); clipboard->fd = -1;
    }
    if (clipboard->pid > 0) {
        int status;
        (void)kill(clipboard->pid, SIGKILL);
        while (waitpid(clipboard->pid, &status, 0) < 0 && errno == EINTR) {
        }
        clipboard->pid = -1;
    }
    clipboard->kind = TEDIT_CLIPBOARD_JOB_NONE;
    clipboard->backend = TEDIT_CLIPBOARD_BACKEND_NONE;
    clipboard->offset = 0U;
    if (!keep_result) {
        free(clipboard->data); clipboard->data = NULL;
        clipboard->length = 0U; clipboard->capacity = 0U;
    }
}

void tedit_system_clipboard_destroy(TeditSystemClipboard *clipboard) {
    if (clipboard == NULL) return;
    tedit_system_clipboard_cancel(clipboard, false);
    memset(clipboard, 0, sizeof(*clipboard));
    clipboard->pid = -1; clipboard->fd = -1;
}

/*
 * Helper stdio: the data pipe on one side and /dev/null everywhere else, so
 * helper diagnostics never draw over the TUI and helpers never read the raw
 * terminal.  SIGPIPE is ignored by TEDIT; restore the default for the child.
 */
static void tedit_system_clipboard_child(TeditClipboardJobKind kind,
                                          TeditClipboardBackend backend,
                                          bool binary, int data_fd) {
    int null_fd = open("/dev/null", O_RDWR | O_NOCTTY);
    sigset_t empty;
    (void)signal(SIGPIPE, SIG_DFL);
    (void)sigemptyset(&empty);
    (void)sigprocmask(SIG_SETMASK, &empty, NULL);
    if (null_fd < 0) _exit(126);
    if (kind == TEDIT_CLIPBOARD_JOB_COPY) {
        if (dup2(data_fd, STDIN_FILENO) < 0 || dup2(null_fd, STDOUT_FILENO) < 0) _exit(126);
    } else if (dup2(null_fd, STDIN_FILENO) < 0 || dup2(data_fd, STDOUT_FILENO) < 0) {
        _exit(126);
    }
    if (dup2(null_fd, STDERR_FILENO) < 0) _exit(126);
    if (null_fd > STDERR_FILENO) (void)close(null_fd);
    if (data_fd > STDERR_FILENO) (void)close(data_fd);
    switch (backend) {
    case TEDIT_CLIPBOARD_BACKEND_WAYLAND:
        if (kind == TEDIT_CLIPBOARD_JOB_COPY) {
            execlp("wl-copy", "wl-copy", "--type",
                   binary ? "application/octet-stream" : "text/plain;charset=utf-8",
                   (char *)NULL);
        } else {
            execlp("wl-paste", "wl-paste", "--no-newline", (char *)NULL);
        }
        break;
    case TEDIT_CLIPBOARD_BACKEND_XCLIP:
        if (kind == TEDIT_CLIPBOARD_JOB_COPY) {
            execlp("xclip", "xclip", "-selection", "clipboard", "-in",
                   (char *)NULL);
        } else {
            execlp("xclip", "xclip", "-selection", "clipboard", "-out",
                   (char *)NULL);
        }
        break;
    case TEDIT_CLIPBOARD_BACKEND_XSEL:
        if (kind == TEDIT_CLIPBOARD_JOB_COPY) {
            execlp("xsel", "xsel", "--clipboard", "--input", (char *)NULL);
        } else {
            execlp("xsel", "xsel", "--clipboard", "--output", (char *)NULL);
        }
        break;
    case TEDIT_CLIPBOARD_BACKEND_MACOS:
        execlp(kind == TEDIT_CLIPBOARD_JOB_COPY ? "pbcopy" : "pbpaste",
               kind == TEDIT_CLIPBOARD_JOB_COPY ? "pbcopy" : "pbpaste",
               (char *)NULL);
        break;
    case TEDIT_CLIPBOARD_BACKEND_NONE: break;
    }
    _exit(errno == ENOENT ? 127 : 126);
}

static bool tedit_system_clipboard_start(TeditSystemClipboard *clipboard,
                                          TeditClipboardJobKind kind,
                                          TeditClipboardBackend backend,
                                          bool binary) {
    int pipes[2], parent_fd, child_fd, flags;
    pid_t child;
    if (backend == TEDIT_CLIPBOARD_BACKEND_NONE || pipe(pipes) != 0) return false;
    /* Close-on-exec before fork: no other helper may inherit either end
     * (dup2() in the child clears the flag on the stdio copy). */
    if (fcntl(pipes[0], F_SETFD, FD_CLOEXEC) != 0 || fcntl(pipes[1], F_SETFD, FD_CLOEXEC) != 0) {
        (void)close(pipes[0]); (void)close(pipes[1]); return false;
    }
    if (kind == TEDIT_CLIPBOARD_JOB_COPY) {
        parent_fd = pipes[1]; child_fd = pipes[0];
    } else {
        parent_fd = pipes[0]; child_fd = pipes[1];
    }
    child = fork();
    if (child == 0) {
        (void)close(parent_fd);
        tedit_system_clipboard_child(kind, backend, binary, child_fd);
    }
    (void)close(child_fd);
    if (child < 0) {
        (void)close(parent_fd); return false;
    }
    flags = fcntl(parent_fd, F_GETFL, 0);
    if (flags < 0 || fcntl(parent_fd, F_SETFL, flags | O_NONBLOCK) != 0 ||
        clock_gettime(CLOCK_MONOTONIC, &clipboard->deadline) != 0) {
        int status;
        (void)close(parent_fd); (void)kill(child, SIGKILL);
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
        return false;
    }
    clipboard->deadline.tv_sec += TEDIT_CLIPBOARD_TIMEOUT_SECONDS;
    clipboard->kind = kind; clipboard->backend = backend;
    clipboard->pid = child; clipboard->fd = parent_fd; clipboard->binary = binary;
    return true;
}

bool tedit_system_clipboard_start_copy(TeditSystemClipboard *clipboard,
                                        const uint8_t *data, size_t length,
                                        bool binary) {
    TeditClipboardBackend backend;
    uint8_t *copy;
    if (clipboard == NULL || (data == NULL && length != 0U) ||
        length > clipboard->max_bytes) return false;
    backend = tedit_system_clipboard_backend(TEDIT_CLIPBOARD_JOB_COPY);
    if (backend == TEDIT_CLIPBOARD_BACKEND_NONE) return false;
    copy = malloc(length > 0U ? length : 1U);
    if (copy == NULL) return false;
    if (length > 0U) memcpy(copy, data, length);
    tedit_system_clipboard_cancel(clipboard, false);
    clipboard->data = copy; clipboard->length = length; clipboard->capacity = length;
    if (!tedit_system_clipboard_start(clipboard, TEDIT_CLIPBOARD_JOB_COPY,
                                       backend, binary)) {
        free(clipboard->data); clipboard->data = NULL;
        clipboard->length = 0U; clipboard->capacity = 0U;
        return false;
    }
    return true;
}

bool tedit_system_clipboard_start_paste(TeditSystemClipboard *clipboard) {
    TeditClipboardBackend backend;
    if (clipboard == NULL) return false;
    backend = tedit_system_clipboard_backend(TEDIT_CLIPBOARD_JOB_PASTE);
    if (backend == TEDIT_CLIPBOARD_BACKEND_NONE) return false;
    tedit_system_clipboard_cancel(clipboard, false);
    return tedit_system_clipboard_start(clipboard, TEDIT_CLIPBOARD_JOB_PASTE,
                                         backend, false);
}

short tedit_system_clipboard_events(const TeditSystemClipboard *clipboard) {
    if (clipboard == NULL || clipboard->fd < 0 ||
        clipboard->kind == TEDIT_CLIPBOARD_JOB_NONE) return 0;
    return clipboard->kind == TEDIT_CLIPBOARD_JOB_COPY ? POLLOUT : POLLIN;
}

static bool tedit_system_clipboard_reserve(TeditSystemClipboard *clipboard,
                                            size_t wanted) {
    size_t next = clipboard->capacity > 0U ? clipboard->capacity : 4096U;
    uint8_t *data;
    if (wanted <= clipboard->capacity) return true;
    if (wanted > clipboard->max_bytes) return false;
    while (next < wanted) {
        if (next > clipboard->max_bytes / 2U) {
            next = clipboard->max_bytes; break;
        }
        next *= 2U;
    }
    data = realloc(clipboard->data, next);
    if (data == NULL) return false;
    clipboard->data = data; clipboard->capacity = next; return true;
}

static bool tedit_system_clipboard_transfer(TeditSystemClipboard *clipboard,
                                             short revents) {
    if (clipboard->kind == TEDIT_CLIPBOARD_JOB_COPY && clipboard->fd >= 0 &&
        (revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
        /* The helper closed its input early: writing now would only raise
         * SIGPIPE/EPIPE, and the copy is incomplete either way. */
        return false;
    }
    if (clipboard->kind == TEDIT_CLIPBOARD_JOB_COPY &&
        (revents & POLLOUT) != 0 && clipboard->fd >= 0) {
        while (clipboard->offset < clipboard->length) {
            ssize_t count = write(clipboard->fd, clipboard->data + clipboard->offset,
                                  clipboard->length - clipboard->offset);
            if (count > 0) clipboard->offset += (size_t)count;
            else if (count < 0 && errno == EINTR) continue;
            else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
            else return false;
        }
        if (clipboard->offset == clipboard->length) {
            (void)close(clipboard->fd); clipboard->fd = -1;
        }
    } else if (clipboard->kind == TEDIT_CLIPBOARD_JOB_PASTE &&
               (revents & (POLLIN | POLLHUP)) != 0 && clipboard->fd >= 0) {
        uint8_t buffer[8192];
        while (true) {
            ssize_t count = read(clipboard->fd, buffer, sizeof(buffer));
            if (count > 0) {
                size_t wanted = clipboard->length + (size_t)count;
                if (wanted < clipboard->length || wanted > clipboard->max_bytes ||
                    !tedit_system_clipboard_reserve(clipboard, wanted)) return false;
                memcpy(clipboard->data + clipboard->length, buffer, (size_t)count);
                clipboard->length = wanted;
            } else if (count < 0 && errno == EINTR) {
                continue;
            } else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                break;
            } else {
                (void)close(clipboard->fd); clipboard->fd = -1; break;
            }
        }
    }
    return (revents & (POLLERR | POLLNVAL)) == 0;
}

TeditClipboardProcessResult tedit_system_clipboard_process(
    TeditSystemClipboard *clipboard, short revents) {
    struct timespec now;
    int status;
    pid_t result;
    TeditClipboardJobKind completed_kind;
    bool incomplete;
    if (clipboard == NULL || clipboard->kind == TEDIT_CLIPBOARD_JOB_NONE) {
        return TEDIT_CLIPBOARD_PROCESS_NONE;
    }
    if (!tedit_system_clipboard_transfer(clipboard, revents)) {
        tedit_system_clipboard_cancel(clipboard, false);
        return TEDIT_CLIPBOARD_PROCESS_FAILED;
    }
    result = waitpid(clipboard->pid, &status, WNOHANG);
    if (result == clipboard->pid) {
        clipboard->pid = -1;
        if (clipboard->kind == TEDIT_CLIPBOARD_JOB_PASTE && clipboard->fd >= 0 &&
            !tedit_system_clipboard_transfer(clipboard, POLLIN | POLLHUP)) {
            tedit_system_clipboard_cancel(clipboard, false);
            return TEDIT_CLIPBOARD_PROCESS_FAILED;
        }
        if (clipboard->fd >= 0) {
            (void)close(clipboard->fd); clipboard->fd = -1;
        }
        completed_kind = clipboard->kind;
        /* A copy helper that exited before reading everything did not
         * receive the clipboard contents, whatever its exit status. */
        incomplete = completed_kind == TEDIT_CLIPBOARD_JOB_COPY &&
                     clipboard->offset < clipboard->length;
        clipboard->kind = TEDIT_CLIPBOARD_JOB_NONE;
        clipboard->backend = TEDIT_CLIPBOARD_BACKEND_NONE;
        clipboard->offset = 0U;
        if (incomplete || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            free(clipboard->data); clipboard->data = NULL;
            clipboard->length = 0U; clipboard->capacity = 0U;
            return TEDIT_CLIPBOARD_PROCESS_FAILED;
        }
        if (completed_kind == TEDIT_CLIPBOARD_JOB_COPY) {
            free(clipboard->data); clipboard->data = NULL;
            clipboard->length = 0U; clipboard->capacity = 0U;
        }
        return TEDIT_CLIPBOARD_PROCESS_COMPLETE;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0 &&
        (now.tv_sec > clipboard->deadline.tv_sec ||
         (now.tv_sec == clipboard->deadline.tv_sec &&
          now.tv_nsec >= clipboard->deadline.tv_nsec))) {
        tedit_system_clipboard_cancel(clipboard, false);
        return TEDIT_CLIPBOARD_PROCESS_FAILED;
    }
    return TEDIT_CLIPBOARD_PROCESS_NONE;
}

const uint8_t *tedit_system_clipboard_data(
    const TeditSystemClipboard *clipboard, size_t *length) {
    if (length != NULL) *length = clipboard != NULL ? clipboard->length : 0U;
    return clipboard != NULL ? clipboard->data : NULL;
}

void tedit_system_clipboard_clear_result(TeditSystemClipboard *clipboard) {
    if (clipboard == NULL || clipboard->kind != TEDIT_CLIPBOARD_JOB_NONE) return;
    free(clipboard->data); clipboard->data = NULL;
    clipboard->length = 0U; clipboard->capacity = 0U; clipboard->offset = 0U;
}
