#include "tedit/system_clipboard.h"
#include "windows_internal.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static UINT tedit_windows_binary_format(void) {
    return RegisterClipboardFormatW(L"TEDIT.Binary.v1");
}
/* Another application may hold the clipboard briefly (clipboard managers, remote desktop).
 * Retry for at most about 100 ms before reporting failure. */
static bool tedit_windows_open_clipboard(void) {
    for (unsigned attempt = 0U; attempt < 10U; attempt++) {
        if (OpenClipboard(GetConsoleWindow())) return true;
        if (attempt < 9U) Sleep(10U);
    }
    return false;
}
void tedit_system_clipboard_init(TeditSystemClipboard *clipboard, size_t max_bytes) {
    if (clipboard == NULL) return;
    memset(clipboard, 0, sizeof(*clipboard));
    clipboard->fd = -1; clipboard->pid = -1; clipboard->max_bytes = max_bytes;
}
void tedit_system_clipboard_clear_result(TeditSystemClipboard *clipboard) {
    if (clipboard == NULL) return;
    free(clipboard->data);
    clipboard->data = NULL; clipboard->length = 0U; clipboard->capacity = 0U;
    clipboard->kind = TEDIT_CLIPBOARD_JOB_NONE; clipboard->binary = false;
}
void tedit_system_clipboard_destroy(TeditSystemClipboard *clipboard) {
    tedit_system_clipboard_clear_result(clipboard);
}
bool tedit_system_clipboard_start_copy(TeditSystemClipboard *clipboard,
                                        const uint8_t *data, size_t length, bool binary) {
    HGLOBAL text_handle = NULL, binary_handle = NULL;
    wchar_t *wide;
    UINT format = tedit_windows_binary_format();
    bool result = false;
    int wide_count = 0;
    if (clipboard == NULL || (data == NULL && length > 0U) || length > clipboard->max_bytes ||
        length > INT_MAX || format == 0U) return false;
    tedit_system_clipboard_clear_result(clipboard);
    if (binary) {
        uint8_t *target;
        if (length > SIZE_MAX - sizeof(uint64_t)) return false;
        binary_handle = GlobalAlloc(GMEM_MOVEABLE, sizeof(uint64_t) + length);
        if (binary_handle == NULL) return false;
        target = GlobalLock(binary_handle);
        if (target == NULL) goto cleanup;
        {
            uint64_t stored_length = (uint64_t)length;
            memcpy(target, &stored_length, sizeof(stored_length));
        }
        if (length > 0U) memcpy(target + sizeof(uint64_t), data, length);
        GlobalUnlock(binary_handle);
    } else {
        if (length > 0U) {
            wide_count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)data, (int)length, NULL, 0);
            if (wide_count == 0) return false;
        }
        text_handle = GlobalAlloc(GMEM_MOVEABLE, ((size_t)wide_count + 1U) * sizeof(wchar_t));
        if (text_handle == NULL) return false;
        wide = GlobalLock(text_handle);
        if (wide == NULL) goto cleanup;
        if (wide_count > 0 && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)data,
                                                 (int)length, wide, wide_count) != wide_count) {
            GlobalUnlock(text_handle); goto cleanup;
        }
        wide[wide_count] = L'\0';
        GlobalUnlock(text_handle);
    }
    if (!tedit_windows_open_clipboard()) goto cleanup;
    if (EmptyClipboard()) {
        if (binary_handle != NULL && SetClipboardData(format, binary_handle) != NULL) {
            binary_handle = NULL; result = true;
        }
        if (text_handle != NULL && SetClipboardData(CF_UNICODETEXT, text_handle) != NULL) {
            text_handle = NULL; result = true;
        }
    }
    CloseClipboard();
    if (result) clipboard->kind = TEDIT_CLIPBOARD_JOB_COPY;
cleanup:
    if (binary_handle != NULL) GlobalFree(binary_handle);
    if (text_handle != NULL) GlobalFree(text_handle);
    return result;
}
bool tedit_system_clipboard_start_paste(TeditSystemClipboard *clipboard) {
    UINT format = tedit_windows_binary_format();
    HGLOBAL handle;
    const void *source;
    SIZE_T size;
    bool result = false;
    if (clipboard == NULL || !tedit_windows_open_clipboard()) return false;
    tedit_system_clipboard_clear_result(clipboard);
    if (format != 0U && IsClipboardFormatAvailable(format)) {
        uint64_t length;
        handle = GetClipboardData(format);
        size = handle != NULL ? GlobalSize(handle) : 0U;
        source = size >= sizeof(length) ? GlobalLock(handle) : NULL;
        if (source != NULL) {
            memcpy(&length, source, sizeof(length));
            if (length <= clipboard->max_bytes && length <= size - sizeof(length)) {
                clipboard->data = malloc(length > 0U ? (size_t)length : 1U);
                if (clipboard->data != NULL) {
                    memcpy(clipboard->data, (const uint8_t *)source + sizeof(length), (size_t)length);
                    clipboard->length = (size_t)length; clipboard->binary = true; result = true;
                }
            }
            GlobalUnlock(handle);
        }
    } else {
        handle = GetClipboardData(CF_UNICODETEXT);
        size = handle != NULL ? GlobalSize(handle) : 0U;
        source = size >= sizeof(wchar_t) && size / sizeof(wchar_t) <= clipboard->max_bytes + 1U ?
                 GlobalLock(handle) : NULL;
        if (source != NULL) {
            const wchar_t *wide = source;
            size_t length = 0U;
            int bytes = 0;
            while (length < size / sizeof(wchar_t) && wide[length] != L'\0') length++;
            if (length < size / sizeof(wchar_t) && length <= INT_MAX) {
                if (length > 0U) bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, (int)length,
                                                           NULL, 0, NULL, NULL);
                if ((length == 0U || bytes > 0) && (size_t)bytes <= clipboard->max_bytes) {
                    clipboard->data = malloc(bytes > 0 ? (size_t)bytes : 1U);
                    if (clipboard->data != NULL && (bytes == 0 ||
                        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, (int)length,
                                            (char *)clipboard->data, bytes, NULL, NULL) == bytes)) {
                        clipboard->length = (size_t)bytes; result = true;
                    }
                }
            }
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    if (result) clipboard->kind = TEDIT_CLIPBOARD_JOB_PASTE;
    else tedit_system_clipboard_clear_result(clipboard);
    return result;
}
short tedit_system_clipboard_events(const TeditSystemClipboard *clipboard) {
    (void)clipboard; return 0;
}
TeditClipboardProcessResult tedit_system_clipboard_process(TeditSystemClipboard *clipboard, short revents) {
    (void)revents;
    if (clipboard == NULL || clipboard->kind == TEDIT_CLIPBOARD_JOB_NONE) return TEDIT_CLIPBOARD_PROCESS_NONE;
    clipboard->kind = TEDIT_CLIPBOARD_JOB_NONE;
    return TEDIT_CLIPBOARD_PROCESS_COMPLETE;
}
const uint8_t *tedit_system_clipboard_data(const TeditSystemClipboard *clipboard, size_t *length) {
    if (length != NULL) *length = clipboard != NULL ? clipboard->length : 0U;
    return clipboard != NULL ? clipboard->data : NULL;
}
