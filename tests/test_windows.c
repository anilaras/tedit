#include "tedit/app.h"
#include "tedit/file.h"
#include "tedit/file_browser.h"
#include "tedit/input.h"
#include "tedit/terminal.h"
#include "../src/windows_internal.h"
#include <winioctl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

bool test_windows_pty(void);
bool test_buffer(void);
bool test_document(void);
bool test_editor(void);
bool test_editor_ui(void);
bool test_input_decoder(void);
bool test_terminal_emulator(void);
bool test_text_escape(void);
bool test_ui_layout(void);

static const char console_log[] = "build/windows-native/test/console-child.log";
static bool console_child;
static bool fail(int line) {
    int saved_errno = errno;
    DWORD saved_error = GetLastError();
    FILE *log = console_child ? fopen(console_log, "ab") : NULL;
    (void)fprintf(log != NULL ? log : stderr, "Windows regression failed at line %d (errno=%d, win32=%lu)\n",
                  line, saved_errno, saved_error);
    if (log != NULL) (void)fclose(log);
    return false;
}
#define CHECK(value) do { if (!(value)) return fail(__LINE__); } while (0)

static bool test_windows_files(void) {
    char path[4096] = "build/windows-native/test/io-XXXXXX";
    char unicode_path[4096];
    char canonical[4096];
    char error[256];
    static const uint8_t original[] = { 'A', '\r', '\n', 0x1a, 0, 0xff };
    uint8_t bytes[16];
    int fd = mkstemp(path);
    TeditDocument document;
    TeditFileInfo info;
    TeditFileBrowser browser;
    CHECK(fd >= 0);
    CHECK(write(fd, original, sizeof(original)) == sizeof(original));
    CHECK(close(fd) == 0);
    CHECK(snprintf(unicode_path, sizeof(unicode_path), "%s-\xc5\x9f\xc4\xb1\xc4\x9f.bin", path) > 0);
    CHECK(rename(path, unicode_path) == 0);
    CHECK(realpath(unicode_path, canonical) != NULL && strchr(canonical, '\\') == NULL);
    tedit_document_init(&document, 1024U, 1024U);
    CHECK(tedit_file_load(canonical, "binary", &document, &info, error, sizeof(error)) == TEDIT_FILE_OK);
    CHECK(document.length == sizeof(original));
    CHECK(tedit_document_copy(&document, 0U, bytes, sizeof(bytes)) == sizeof(original));
    CHECK(memcmp(bytes, original, sizeof(original)) == 0);
    CHECK(tedit_document_set(&document, (const uint8_t *)"new\r\n", 5U));
    CHECK(tedit_file_save(&document, &info, false, error, sizeof(error)) == TEDIT_FILE_OK);
    fd = open(canonical, O_RDONLY | O_NOFOLLOW);
    CHECK(fd >= 0 && read(fd, bytes, sizeof(bytes)) == 5 && memcmp(bytes, "new\r\n", 5U) == 0);
    CHECK(close(fd) == 0);
    fd = open(canonical, O_WRONLY | O_APPEND);
    CHECK(fd >= 0 && write(fd, "!", 1U) == 1 && close(fd) == 0);
    CHECK(tedit_file_save(&document, &info, false, error, sizeof(error)) == TEDIT_FILE_CONFLICT);
    CHECK(tedit_file_save(&document, &info, true, error, sizeof(error)) == TEDIT_FILE_OK);
    tedit_file_browser_init(&browser);
    CHECK(tedit_file_browser_open(&browser, TEDIT_FILE_BROWSER_OPEN, TEDIT_FILE_BROWSER_OPEN_DOCUMENT,
                                   1U, canonical, error, sizeof(error)));
    CHECK(browser.entry_count > 0U);
    tedit_file_browser_destroy(&browser);
    CHECK(unlink(canonical) == 0);
    CHECK(tedit_file_prepare_new(canonical, &info, error, sizeof(error)) == TEDIT_FILE_OK);
    CHECK(tedit_file_save(&document, &info, false, error, sizeof(error)) == TEDIT_FILE_OK);
    CHECK(unlink(canonical) == 0);
    tedit_document_destroy(&document);
    return true;
}
static bool make_test_directory(const char *stem, char *path, size_t capacity) {
    int fd;
    if (snprintf(path, capacity, "build/windows-native/test/%s-XXXXXX", stem) <= 0) return false;
    fd = mkstemp(path);
    if (fd < 0 || close(fd) != 0 || unlink(path) != 0) return false;
    return CreateDirectoryA(path, NULL) != 0;
}
static bool write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    size_t length = strlen(text);
    bool ok = file != NULL && fwrite(text, 1U, length, file) == length;
    if (file != NULL && fclose(file) != 0) ok = false;
    return ok;
}
static bool file_equals(const char *path, const char *expected) {
    char text[256];
    FILE *file = fopen(path, "rb");
    size_t length;
    if (file == NULL) return false;
    length = fread(text, 1U, sizeof(text) - 1U, file);
    (void)fclose(file);
    text[length] = '\0';
    return strcmp(text, expected) == 0;
}
static unsigned directory_entries(const char *directory) {
    DIR *stream = opendir(directory);
    struct dirent *entry;
    unsigned count = 0U;
    if (stream == NULL) return 0U;
    while ((entry = readdir(stream)) != NULL) {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) count++;
    }
    (void)closedir(stream);
    return count;
}
static bool load_set_save(const char *path, const char *text, TeditFileInfo *info) {
    TeditDocument document;
    char error[256];
    bool ok;
    tedit_document_init(&document, 1024U, 1024U);
    ok = tedit_file_load(path, NULL, &document, info, error, sizeof(error)) == TEDIT_FILE_OK &&
         tedit_document_set(&document, (const uint8_t *)text, strlen(text)) &&
         tedit_file_save(&document, info, false, error, sizeof(error)) == TEDIT_FILE_OK;
    if (!ok) (void)fprintf(stderr, "save of %s failed: %s\n", path, error);
    tedit_document_destroy(&document);
    return ok;
}
/* Saving keeps POSIX rename semantics for read-only files and Windows metadata of the original. */
static bool test_windows_save_metadata(void) {
    char directory[4096], path[4200], stream[4300], system[MAX_PATH];
    TeditFileInfo info;
    FILETIME created = { 0x5a5a0000U, 0x01d00000U }, after_create, ignored;
    HANDLE handle;
    DWORD attributes;
    CHECK(make_test_directory("save", directory, sizeof(directory)));
    CHECK(snprintf(path, sizeof(path), "%s/readonly.txt", directory) > 0);
    CHECK(write_text(path, "old\n") && SetFileAttributesA(path, FILE_ATTRIBUTE_READONLY));
    CHECK(access(path, W_OK) != 0 && access(path, R_OK) == 0);
    CHECK(load_set_save(path, "new\n", &info) && info.read_only);
    CHECK(load_set_save(path, "newer\n", &info));
    CHECK(file_equals(path, "newer\n"));
    attributes = GetFileAttributesA(path);
    CHECK(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0U);
    CHECK(directory_entries(directory) == 1U);
    CHECK(unlink(path) == 0 && directory_entries(directory) == 0U);

    CHECK(snprintf(path, sizeof(path), "%s/hidden.txt", directory) > 0);
    CHECK(snprintf(stream, sizeof(stream), "%s:tedit-test", path) > 0);
    CHECK(write_text(path, "old\n") && write_text(stream, "meta"));
    handle = CreateFileA(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                         0U, NULL);
    CHECK(handle != INVALID_HANDLE_VALUE);
    CHECK(SetFileTime(handle, &created, NULL, NULL));
    CloseHandle(handle);
    CHECK(SetFileAttributesA(path, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE));
    CHECK(access(path, W_OK) == 0);
    CHECK(load_set_save(path, "new\n", &info) && !info.read_only);
    CHECK(file_equals(path, "new\n") && file_equals(stream, "meta"));
    attributes = GetFileAttributesA(path);
    CHECK(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) != 0U &&
          (attributes & FILE_ATTRIBUTE_READONLY) == 0U);
    handle = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0U, NULL);
    CHECK(handle != INVALID_HANDLE_VALUE);
    CHECK(GetFileTime(handle, &after_create, &ignored, &ignored));
    CloseHandle(handle);
    CHECK(after_create.dwLowDateTime == created.dwLowDateTime && after_create.dwHighDateTime == created.dwHighDateTime);
    CHECK(directory_entries(directory) == 1U);
    CHECK(unlink(path) == 0 && RemoveDirectoryA(directory));

    /* Effective access, not only the read-only attribute: system files deny writes by ACL. */
    CHECK(GetSystemDirectoryA(system, MAX_PATH) > 0U);
    CHECK(snprintf(path, sizeof(path), "%s\\kernel32.dll", system) > 0);
    CHECK(access(path, R_OK) == 0 && access(path, W_OK) != 0);
    return true;
}
static wchar_t *extended_path(const char *path) {
    char absolute[4096];
    wchar_t *wide, *result;
    size_t length, index;
    if (tedit_win_fullpath(path, absolute, sizeof(absolute)) == NULL) return NULL;
    wide = tedit_windows_wide(absolute);
    if (wide == NULL) return NULL;
    length = wcslen(wide);
    result = malloc((length + 5U) * sizeof(*result));
    if (result != NULL) {
        wmemcpy(result, L"\\\\?\\", 4U);
        for (index = 0U; index <= length; index++) result[4U + index] = wide[index] == L'/' ? L'\\' : wide[index];
    }
    free(wide);
    return result;
}
/* Paths beyond MAX_PATH work without a long-path manifest (tests.exe has none), names that are
 * not valid UTF-16 do not end a directory listing, and only name surrogates count as links. */
static bool test_windows_paths(void) {
    char directory[4096], deep[4096], path[4200], canonical[4096], error[256];
    wchar_t *wide;
    TeditDocument document;
    TeditFileInfo info;
    struct stat status;
    DIR *stream;
    struct dirent *entry;
    unsigned depth = 0U, found = 0U, index;
    size_t length;
    CHECK(make_test_directory("paths", directory, sizeof(directory)));
    CHECK(tedit_win_fullpath(directory, deep, sizeof(deep)) != NULL);
    while (strlen(deep) < 320U) {
        length = strlen(deep);
        CHECK(snprintf(deep + length, sizeof(deep) - length, "/segment-%u-0123456789abcdefghijklmnopqrstuvwxyz",
                       depth++) > 0);
        wide = extended_path(deep);
        CHECK(wide != NULL && CreateDirectoryW(wide, NULL));
        free(wide);
    }
    CHECK(snprintf(path, sizeof(path), "%s/long-file.txt", deep) > 0);
    tedit_document_init(&document, 1024U, 1024U);
    CHECK(tedit_file_prepare_new(path, &info, error, sizeof(error)) == TEDIT_FILE_OK);
    CHECK(tedit_document_set(&document, (const uint8_t *)"long\n", 5U));
    CHECK(tedit_file_save(&document, &info, false, error, sizeof(error)) == TEDIT_FILE_OK);
    CHECK(load_set_save(path, "longer\n", &info));
    CHECK(realpath(path, canonical) != NULL && strncmp(canonical, "//?/", 4U) != 0 && strlen(canonical) > 320U);
    CHECK(stat(canonical, &status) == 0 && status.st_size == 7);
    CHECK(access(canonical, W_OK) == 0);
    CHECK(directory_entries(deep) == 1U);
    tedit_document_destroy(&document);
    CHECK(unlink(canonical) == 0);
    for (index = depth; index > 0U; index--) {
        wide = extended_path(deep);
        CHECK(wide != NULL && RemoveDirectoryW(wide));
        free(wide);
        *strrchr(deep, '/') = '\0';
    }

    CHECK(snprintf(path, sizeof(path), "%s/good.txt", directory) > 0 && write_text(path, "x"));
    {
        HANDLE handle;
        wchar_t *base = extended_path(directory), name[4200];
        CHECK(base != NULL);
        CHECK(swprintf(name, 4200U, L"%ls\\bad-%lc.txt", base, (wint_t)0xd800U) > 0);
        free(base);
        handle = CreateFileW(name, GENERIC_WRITE, 0U, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        CHECK(handle != INVALID_HANDLE_VALUE);
        CloseHandle(handle);
        stream = opendir(directory);
        CHECK(stream != NULL);
        errno = 0;
        while ((entry = readdir(stream)) != NULL) found += strcmp(entry->d_name, "good.txt") == 0;
        CHECK(errno == 0);
        (void)closedir(stream);
        CHECK(found == 1U);
        CHECK(DeleteFileW(name));
    }
    {
        /* A third-party reparse tag without the name-surrogate bit is file data, not a link. */
        union { REPARSE_GUID_DATA_BUFFER header; unsigned char bytes[64]; } reparse;
        HANDLE handle;
        DWORD returned;
        memset(&reparse, 0, sizeof(reparse));
        reparse.header.ReparseTag = 0x00000099UL;
        reparse.header.ReparseGuid.Data1 = 0x7465646dUL;
        handle = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                             OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
        CHECK(handle != INVALID_HANDLE_VALUE);
        if (DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, &reparse, REPARSE_GUID_DATA_BUFFER_HEADER_SIZE,
                            NULL, 0U, &returned, NULL)) {
            CHECK(lstat(path, &status) == 0 && !S_ISLNK(status.st_mode) && S_ISREG(status.st_mode));
            CHECK(DeviceIoControl(handle, FSCTL_DELETE_REPARSE_POINT, &reparse,
                                  REPARSE_GUID_DATA_BUFFER_HEADER_SIZE, NULL, 0U, &returned, NULL));
            /* The same tag with the name-surrogate bit is treated as a link and refused by O_NOFOLLOW. */
            reparse.header.ReparseTag = 0x20000099UL;
            if (DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, &reparse, REPARSE_GUID_DATA_BUFFER_HEADER_SIZE,
                                NULL, 0U, &returned, NULL)) {
                CHECK(lstat(path, &status) == 0 && S_ISLNK(status.st_mode));
                CHECK(open(path, O_RDONLY | O_NOFOLLOW) < 0 && errno == EACCES);
                CHECK(DeviceIoControl(handle, FSCTL_DELETE_REPARSE_POINT, &reparse,
                                      REPARSE_GUID_DATA_BUFFER_HEADER_SIZE, NULL, 0U, &returned, NULL));
            }
        }
        CloseHandle(handle);
    }
    CHECK(unlink(path) == 0 && RemoveDirectoryA(directory));
    return true;
}
static bool test_windows_serial(void) {
    TeditSerial serial;
    TeditSerialConfig config;
    DCB dcb;
    TeditAppOptions *options = malloc(sizeof(*options));
    char error[256];
    const char *arguments[] = { "tedit", "COM12", "--baud", "250000" };
    unsigned number;
    CHECK(options != NULL);
    CHECK(tedit_win_com_name("com12", &number) && number == 12U);
    CHECK(tedit_win_com_name("\\\\.\\COM123", &number) && number == 123U);
    CHECK(!tedit_win_com_name("COM0", NULL) && !tedit_win_com_name("COM1/file", NULL));
    CHECK(!tedit_win_com_name("COM99999999999999", NULL));
    CHECK(tedit_app_parse_options(4, arguments, options, error, sizeof(error)));
    CHECK(options->startup_count == 1U && options->startup[0].kind == TEDIT_STARTUP_DEVICE);
    free(options);
    tedit_serial_init(&serial);
    tedit_serial_config_default(&config);
    CHECK(tedit_serial_config_valid(&config));
    config.baud_rate = 250000U;
    CHECK(tedit_serial_config_valid(&config));
    config.parity = (TeditParity)-1;
    CHECK(!tedit_serial_config_valid(&config));
    tedit_serial_config_default(&config);
    CHECK(!tedit_serial_open(&serial, "COM1/file", &config, error, sizeof(error)) && serial.fd == -1);
    {
        uint8_t *full = calloc(1U, serial.tx.capacity);
        CHECK(full != NULL && tedit_serial_queue(&serial, full, serial.tx.capacity));
        CHECK(!tedit_serial_queue(&serial, (const uint8_t *)"x", 1U));
        free(full);
    }
    tedit_serial_destroy(&serial);
    /* The configured modem-line levels are applied, never left to the driver's previous state. */
    tedit_serial_config_default(&config);
    memset(&dcb, 0, sizeof(dcb));
    dcb.fDtrControl = DTR_CONTROL_ENABLE; dcb.fRtsControl = RTS_CONTROL_ENABLE; dcb.fAbortOnError = TRUE;
    tedit_win_serial_dcb(&config, &dcb);
    CHECK(dcb.fDtrControl == (config.dtr ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE));
    CHECK(dcb.fRtsControl == (config.rts ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE));
    CHECK(!dcb.fAbortOnError && !dcb.fErrorChar && dcb.fBinary && dcb.BaudRate == 115200U && dcb.ByteSize == 8U);
    config.dtr = true; config.rts = true;
    tedit_win_serial_dcb(&config, &dcb);
    CHECK(dcb.fDtrControl == DTR_CONTROL_ENABLE && dcb.fRtsControl == RTS_CONTROL_ENABLE);
    config.dtr = false; config.rts = false;
    tedit_win_serial_dcb(&config, &dcb);
    CHECK(dcb.fDtrControl == DTR_CONTROL_DISABLE && dcb.fRtsControl == RTS_CONTROL_DISABLE);
    config.dtr = true; config.flow_control = TEDIT_FLOW_HARDWARE; config.parity = TEDIT_PARITY_EVEN;
    tedit_win_serial_dcb(&config, &dcb);
    CHECK(dcb.fDtrControl == DTR_CONTROL_ENABLE && dcb.fRtsControl == RTS_CONTROL_HANDSHAKE && dcb.fOutxCtsFlow);
    CHECK(dcb.fParity && dcb.Parity == EVENPARITY && !dcb.fOutX && !dcb.fInX);
    return true;
}
static bool test_windows_control_events(void) {
    CHECK(tedit_win_console_control_flags(CTRL_C_EVENT) == 4);
    CHECK(tedit_win_console_control_flags(CTRL_BREAK_EVENT) == 4);
    CHECK(tedit_win_console_control_flags(CTRL_CLOSE_EVENT) == 2);
    CHECK(tedit_win_console_control_flags(CTRL_LOGOFF_EVENT) == 2);
    CHECK(tedit_win_console_control_flags(CTRL_SHUTDOWN_EVENT) == 2);
    CHECK(tedit_win_console_control_flags(99U) == 0);
    return true;
}
static bool write_key(WORD key, wchar_t character, DWORD modifiers, BOOL down, WORD repeat) {
    INPUT_RECORD record = { .EventType = KEY_EVENT };
    DWORD written;
    record.Event.KeyEvent.bKeyDown = down;
    record.Event.KeyEvent.wRepeatCount = repeat;
    record.Event.KeyEvent.wVirtualKeyCode = key;
    record.Event.KeyEvent.uChar.UnicodeChar = character;
    record.Event.KeyEvent.dwControlKeyState = modifiers;
    return WriteConsoleInputW(GetStdHandle(STD_INPUT_HANDLE), &record, 1U, &written) && written == 1U;
}
/* Input arriving faster than the redraw loop is drained in batches, within the caller's capacity. */
static bool test_console_batches(void) {
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    INPUT_RECORD *burst = calloc(600U, sizeof(*burst));
    uint8_t bytes[4096];
    DWORD written;
    size_t index, total = 0U;
    ssize_t count;
    CHECK(burst != NULL);
    for (index = 0U; index < 600U; index++) {
        burst[index].EventType = KEY_EVENT;
        burst[index].Event.KeyEvent.bKeyDown = (index % 2U) == 0U;
        burst[index].Event.KeyEvent.wRepeatCount = 1U;
        burst[index].Event.KeyEvent.uChar.UnicodeChar = L'b';
    }
    CHECK(WriteConsoleInputW(input, burst, 600U, &written) && written == 600U);
    free(burst);
    CHECK(tedit_windows_read_input(bytes, 64U) == 64);
    count = tedit_windows_read_input(bytes, sizeof(bytes));
    CHECK(count == 236);
    for (index = 0U; index < (size_t)count; index++) CHECK(bytes[index] == 'b');
    CHECK(!tedit_windows_input_ready() && tedit_windows_read_input(bytes, sizeof(bytes)) == 0);
    /* Repeated keys and multi-byte sequences may be split across reads without loss. A VT-input
     * console encodes an injected record once, ignoring its repeat count, so use raw records. */
    CHECK(GetConsoleMode(input, &mode) && SetConsoleMode(input, mode & ~(DWORD)ENABLE_VIRTUAL_TERMINAL_INPUT));
    CHECK(write_key('C', L'c', 0U, TRUE, 5U));
    CHECK(tedit_windows_read_input(bytes, 3U) == 3 && tedit_windows_input_ready());
    CHECK(tedit_windows_read_input(bytes + 3, sizeof(bytes) - 3U) == 2 && memcmp(bytes, "ccccc", 5U) == 0);
    CHECK(SetConsoleMode(input, mode));
    CHECK(write_key(0U, (wchar_t)0xd83dU, 0U, TRUE, 1U));
    CHECK(tedit_windows_read_input(bytes, sizeof(bytes)) == 0);
    CHECK(write_key(0U, (wchar_t)0xde00U, 0U, TRUE, 1U));
    while (total < 4U) {
        count = tedit_windows_read_input(bytes + total, 1U);
        CHECK(count == 1);
        total += (size_t)count;
    }
    CHECK(memcmp(bytes, "\xf0\x9f\x98\x80", 4U) == 0);
    /* Alt+numpad delivers the composed character on the Alt key-up record. */
    CHECK(write_key(VK_MENU, 0U, LEFT_ALT_PRESSED, TRUE, 1U));
    CHECK(write_key(VK_NUMPAD2, 0U, LEFT_ALT_PRESSED | NUMLOCK_ON, TRUE, 1U));
    CHECK(write_key(VK_NUMPAD2, 0U, LEFT_ALT_PRESSED | NUMLOCK_ON, FALSE, 1U));
    CHECK(write_key(VK_MENU, (wchar_t)0x00e9U, NUMLOCK_ON, FALSE, 1U));
    CHECK(tedit_windows_read_input(bytes, sizeof(bytes)) == 2 && memcmp(bytes, "\xc3\xa9", 2U) == 0);
    for (total = 0U, count = 1; count > 0; total += (size_t)count) {
        count = tedit_windows_read_input(bytes + total, sizeof(bytes) - total);
        CHECK(count >= 0);
    }
    CHECK(total == 0U);
    return true;
}
/* Ctrl+Break asks the application to quit (its unsaved-changes prompt) instead of terminating. */
static bool test_console_break(void) {
    int flags = 0;
    unsigned attempt;
    (void)tedit_terminal_take_signals();
    CHECK(GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, 0U));
    for (attempt = 0U; attempt < 200U && (flags & 4) == 0; attempt++) {
        Sleep(10U);
        flags |= tedit_terminal_take_signals();
    }
    CHECK((flags & 4) != 0 && (flags & 2) == 0);
    return true;
}

static bool console_key(WORD key, wchar_t character, DWORD modifiers, TeditKey expected, int control) {
    INPUT_RECORD record = { .EventType = KEY_EVENT };
    DWORD written;
    uint8_t bytes[128];
    TeditInputDecoder decoder;
    TeditInputEvent event;
    ssize_t count;
    record.Event.KeyEvent.bKeyDown = TRUE;
    record.Event.KeyEvent.wRepeatCount = 1U;
    record.Event.KeyEvent.wVirtualKeyCode = key;
    record.Event.KeyEvent.uChar.UnicodeChar = character;
    record.Event.KeyEvent.dwControlKeyState = modifiers;
    CHECK(WriteConsoleInputW(GetStdHandle(STD_INPUT_HANDLE), &record, 1U, &written) && written == 1U);
    count = tedit_windows_read_input(bytes, sizeof(bytes));
    CHECK(count > 0);
    tedit_input_init(&decoder);
    tedit_input_feed(&decoder, bytes, (size_t)count);
    CHECK(tedit_input_next(&decoder, &event));
    CHECK(event.key == expected);
    if (expected == TEDIT_KEY_CONTROL) CHECK(event.control == control);
    return true;
}
static bool test_console_child(void) {
    TeditTerminal terminal;
    DWORD input_mode, output_mode, restored;
    UINT input_cp = GetConsoleCP(), output_cp = GetConsoleOutputCP();
    CONSOLE_CURSOR_INFO cursor_before, cursor_after;
    char error[256];
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    CHECK(GetConsoleMode(input, &input_mode) && GetConsoleMode(output, &output_mode));
    CHECK(GetConsoleCursorInfo(output, &cursor_before));
    CHECK(tedit_terminal_start(&terminal, 0, 1, error, sizeof(error)));
    CHECK(FlushConsoleInputBuffer(input));
    CHECK(GetConsoleMode(input, &restored) && (restored & ENABLE_VIRTUAL_TERMINAL_INPUT) != 0U);
    CHECK(test_console_batches());
    CHECK(test_console_break());
    CHECK(console_key('Q', 17, LEFT_CTRL_PRESSED, TEDIT_KEY_CONTROL, 17));
    CHECK(console_key(VK_SPACE, 0, LEFT_CTRL_PRESSED, TEDIT_KEY_CONTROL, 0));
    CHECK(console_key(VK_BACK, 8, 0U, TEDIT_KEY_BACKSPACE, 0));
    CHECK(console_key(VK_TAB, 9, SHIFT_PRESSED, TEDIT_KEY_SHIFT_TAB, 0));
    CHECK(console_key(VK_PRIOR, 0, 0U, TEDIT_KEY_PAGE_UP, 0));
    CHECK(console_key(VK_F1, 0, 0U, TEDIT_KEY_F1, 0));
    /* Consoles without VT input deliver raw key records; the record translator handles them. */
    CHECK(SetConsoleMode(input, restored & ~(DWORD)ENABLE_VIRTUAL_TERMINAL_INPUT));
    CHECK(console_key(VK_SPACE, 0, LEFT_CTRL_PRESSED, TEDIT_KEY_CONTROL, 0));
    CHECK(console_key(VK_BACK, 8, 0U, TEDIT_KEY_BACKSPACE, 0));
    CHECK(console_key(VK_TAB, 9, SHIFT_PRESSED, TEDIT_KEY_SHIFT_TAB, 0));
    CHECK(console_key(VK_PRIOR, 0, 0U, TEDIT_KEY_PAGE_UP, 0));
    CHECK(console_key(VK_NEXT, 0, 0U, TEDIT_KEY_PAGE_DOWN, 0));
    CHECK(console_key(VK_F1, 0, 0U, TEDIT_KEY_F1, 0));
    CHECK(SetConsoleMode(input, restored));
    {
        INPUT_RECORD wheel = { .EventType = MOUSE_EVENT };
        DWORD written;
        uint8_t bytes[128];
        TeditInputDecoder decoder;
        TeditInputEvent event;
        ssize_t count;
        wheel.Event.MouseEvent.dwEventFlags = MOUSE_WHEELED;
        wheel.Event.MouseEvent.dwButtonState = (DWORD)(60U << 16U);
        wheel.Event.MouseEvent.dwMousePosition = (COORD){10, 10};
        CHECK(WriteConsoleInputW(input, &wheel, 1U, &written));
        CHECK(tedit_windows_read_input(bytes, sizeof(bytes)) == 0);
        CHECK(!tedit_windows_input_ready());
        CHECK(WriteConsoleInputW(input, &wheel, 1U, &written));
        count = tedit_windows_read_input(bytes, sizeof(bytes));
        CHECK(count > 0);
        tedit_input_init(&decoder);
        tedit_input_feed(&decoder, bytes, (size_t)count);
        CHECK(tedit_input_next(&decoder, &event) && event.mouse_wheel && event.mouse_button == 0);
    }
    {
        static const char paste[] = "\033[200~x\033[201~";
        TeditInputDecoder decoder;
        TeditInputEvent event;
        size_t index;
        bool found = false;
        tedit_input_init(&decoder);
        for (index = 0U; index < sizeof(paste) - 1U; index++) {
            INPUT_RECORD record = { .EventType = KEY_EVENT };
            uint8_t bytes[128];
            DWORD written;
            ssize_t count;
            record.Event.KeyEvent.bKeyDown = TRUE;
            record.Event.KeyEvent.wRepeatCount = 1U;
            record.Event.KeyEvent.uChar.UnicodeChar = (wchar_t)paste[index];
            CHECK(WriteConsoleInputW(input, &record, 1U, &written));
            count = tedit_windows_read_input(bytes, sizeof(bytes));
            CHECK(count > 0);
            tedit_input_feed(&decoder, bytes, (size_t)count);
            while (tedit_input_next(&decoder, &event)) {
                if (event.key == TEDIT_KEY_PASTE && event.byte == 'x') found = true;
            }
        }
        CHECK(found);
    }
    tedit_terminal_restore(&terminal);
    tedit_terminal_restore(&terminal);
    CHECK(GetConsoleMode(input, &restored) && restored == input_mode);
    CHECK(GetConsoleMode(output, &restored) && restored == output_mode);
    CHECK(GetConsoleCP() == input_cp && GetConsoleOutputCP() == output_cp);
    CHECK(GetConsoleCursorInfo(output, &cursor_after) && cursor_before.dwSize == cursor_after.dwSize &&
          cursor_before.bVisible == cursor_after.bVisible);
    return true;
}
static bool test_windows_console(void) {
    wchar_t executable[4096], command[4200];
    STARTUPINFOW startup = { .cb = sizeof(startup), .dwFlags = STARTF_USESHOWWINDOW, .wShowWindow = SW_HIDE };
    PROCESS_INFORMATION process;
    DWORD status = 1U;
    CHECK(GetModuleFileNameW(NULL, executable, 4096U) > 0U);
    CHECK(swprintf(command, 4200U, L"\"%ls\" --console-test", executable) > 0);
    (void)remove(console_log);
    CHECK(CreateProcessW(executable, command, NULL, NULL, FALSE, CREATE_NEW_CONSOLE,
                          NULL, NULL, &startup, &process));
    if (WaitForSingleObject(process.hProcess, 15000U) != WAIT_OBJECT_0) {
        (void)TerminateProcess(process.hProcess, 1U);
        (void)WaitForSingleObject(process.hProcess, 1000U);
    }
    CHECK(GetExitCodeProcess(process.hProcess, &status));
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
    if (status != 0U) {
        char line[256];
        FILE *log = fopen(console_log, "rb");
        while (log != NULL && fgets(line, sizeof(line), log) != NULL) (void)fputs(line, stderr);
        if (log != NULL) (void)fclose(log);
    }
    CHECK(status == 0U);
    return true;
}
int main(int argc, char *argv[]) {
    bool ok = true;
    if (argc == 2 && strcmp(argv[1], "--console-test") == 0) {
        console_child = true;
        return test_console_child() ? 0 : 1;
    }
#define RUN(test) do { bool result = test(); \
    printf("%s: %s\n", #test, result ? "passed" : "FAILED"); ok &= result; } while (0)
    RUN(test_buffer); RUN(test_document); RUN(test_editor); RUN(test_editor_ui);
    RUN(test_input_decoder); RUN(test_terminal_emulator); RUN(test_ui_layout);
    RUN(test_windows_files); RUN(test_windows_save_metadata); RUN(test_windows_paths);
    RUN(test_windows_serial); RUN(test_windows_control_events); RUN(test_windows_console); RUN(test_windows_pty);
    return ok ? 0 : 1;
}
