#ifndef TEDIT_SYSTEM_CLIPBOARD_H
#define TEDIT_SYSTEM_CLIPBOARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

typedef enum TeditClipboardJobKind {
    TEDIT_CLIPBOARD_JOB_NONE,
    TEDIT_CLIPBOARD_JOB_COPY,
    TEDIT_CLIPBOARD_JOB_PASTE
} TeditClipboardJobKind;

typedef enum TeditClipboardBackend {
    TEDIT_CLIPBOARD_BACKEND_NONE,
    TEDIT_CLIPBOARD_BACKEND_WAYLAND,
    TEDIT_CLIPBOARD_BACKEND_XCLIP,
    TEDIT_CLIPBOARD_BACKEND_XSEL,
    TEDIT_CLIPBOARD_BACKEND_MACOS
} TeditClipboardBackend;

typedef enum TeditClipboardProcessResult {
    TEDIT_CLIPBOARD_PROCESS_NONE,
    TEDIT_CLIPBOARD_PROCESS_COMPLETE,
    TEDIT_CLIPBOARD_PROCESS_FAILED
} TeditClipboardProcessResult;

typedef struct TeditSystemClipboard {
    TeditClipboardJobKind kind;
    TeditClipboardBackend backend;
    pid_t pid;
    int fd;
    uint8_t *data;
    size_t length;
    size_t offset;
    size_t capacity;
    size_t max_bytes;
    struct timespec deadline;
    bool binary;
} TeditSystemClipboard;

void tedit_system_clipboard_init(TeditSystemClipboard *clipboard,
                                  size_t max_bytes);
void tedit_system_clipboard_destroy(TeditSystemClipboard *clipboard);
bool tedit_system_clipboard_start_copy(TeditSystemClipboard *clipboard,
                                        const uint8_t *data, size_t length,
                                        bool binary);
bool tedit_system_clipboard_start_paste(TeditSystemClipboard *clipboard);
short tedit_system_clipboard_events(const TeditSystemClipboard *clipboard);
TeditClipboardProcessResult tedit_system_clipboard_process(
    TeditSystemClipboard *clipboard, short revents);
const uint8_t *tedit_system_clipboard_data(
    const TeditSystemClipboard *clipboard, size_t *length);
void tedit_system_clipboard_clear_result(TeditSystemClipboard *clipboard);

#endif
