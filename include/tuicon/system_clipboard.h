#ifndef TUICON_SYSTEM_CLIPBOARD_H
#define TUICON_SYSTEM_CLIPBOARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

typedef enum TuiconClipboardJobKind {
    TUICON_CLIPBOARD_JOB_NONE,
    TUICON_CLIPBOARD_JOB_COPY,
    TUICON_CLIPBOARD_JOB_PASTE
} TuiconClipboardJobKind;

typedef enum TuiconClipboardBackend {
    TUICON_CLIPBOARD_BACKEND_NONE,
    TUICON_CLIPBOARD_BACKEND_WAYLAND,
    TUICON_CLIPBOARD_BACKEND_XCLIP,
    TUICON_CLIPBOARD_BACKEND_XSEL,
    TUICON_CLIPBOARD_BACKEND_MACOS
} TuiconClipboardBackend;

typedef enum TuiconClipboardProcessResult {
    TUICON_CLIPBOARD_PROCESS_NONE,
    TUICON_CLIPBOARD_PROCESS_COMPLETE,
    TUICON_CLIPBOARD_PROCESS_FAILED
} TuiconClipboardProcessResult;

typedef struct TuiconSystemClipboard {
    TuiconClipboardJobKind kind;
    TuiconClipboardBackend backend;
    pid_t pid;
    int fd;
    uint8_t *data;
    size_t length;
    size_t offset;
    size_t capacity;
    size_t max_bytes;
    struct timespec deadline;
    bool binary;
} TuiconSystemClipboard;

void tuicon_system_clipboard_init(TuiconSystemClipboard *clipboard,
                                  size_t max_bytes);
void tuicon_system_clipboard_destroy(TuiconSystemClipboard *clipboard);
bool tuicon_system_clipboard_start_copy(TuiconSystemClipboard *clipboard,
                                        const uint8_t *data, size_t length,
                                        bool binary);
bool tuicon_system_clipboard_start_paste(TuiconSystemClipboard *clipboard);
short tuicon_system_clipboard_events(const TuiconSystemClipboard *clipboard);
TuiconClipboardProcessResult tuicon_system_clipboard_process(
    TuiconSystemClipboard *clipboard, short revents);
const uint8_t *tuicon_system_clipboard_data(
    const TuiconSystemClipboard *clipboard, size_t *length);
void tuicon_system_clipboard_clear_result(TuiconSystemClipboard *clipboard);

#endif
