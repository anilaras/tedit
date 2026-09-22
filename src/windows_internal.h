#ifndef TUICON_WINDOWS_INTERNAL_H
#define TUICON_WINDOWS_INTERNAL_H
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* Internal Windows-only helpers. Converted strings are caller-owned. */
wchar_t *tuicon_windows_wide(const char *text);
char *tuicon_windows_utf8(const wchar_t *text);
short tuicon_windows_serial_events(int fd, short events);
size_t tuicon_windows_serial_handles(int fd, short events, void **handles, size_t capacity);
bool tuicon_windows_input_ready(void);
ssize_t tuicon_windows_read_input(uint8_t *data, size_t capacity);
#endif
