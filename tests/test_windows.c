#include "tuicon/app.h"
#include "tuicon/file.h"
#include "tuicon/file_browser.h"
#include "tuicon/input.h"
#include "tuicon/terminal.h"
#include "../src/windows_internal.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool test_windows_pty(void);
bool test_buffer(void);
bool test_document(void);
bool test_editor(void);
bool test_editor_ui(void);
bool test_input_decoder(void);
bool test_terminal_emulator(void);
bool test_text_escape(void);
bool test_ui_layout(void);

static bool fail(int line) {
    (void)fprintf(stderr, "Windows regression failed at line %d (errno=%d, win32=%lu)\n",
                   line, errno, GetLastError());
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
    TuiconDocument document;
    TuiconFileInfo info;
    TuiconFileBrowser browser;
    CHECK(fd >= 0);
    CHECK(write(fd, original, sizeof(original)) == sizeof(original));
    CHECK(close(fd) == 0);
    CHECK(snprintf(unicode_path, sizeof(unicode_path), "%s-\xc5\x9f\xc4\xb1\xc4\x9f.bin", path) > 0);
    CHECK(rename(path, unicode_path) == 0);
    CHECK(realpath(unicode_path, canonical) != NULL && strchr(canonical, '\\') == NULL);
    tuicon_document_init(&document, 1024U, 1024U);
    CHECK(tuicon_file_load(canonical, "binary", &document, &info, error, sizeof(error)) == TUICON_FILE_OK);
    CHECK(document.length == sizeof(original));
    CHECK(tuicon_document_copy(&document, 0U, bytes, sizeof(bytes)) == sizeof(original));
    CHECK(memcmp(bytes, original, sizeof(original)) == 0);
    CHECK(tuicon_document_set(&document, (const uint8_t *)"new\r\n", 5U));
    CHECK(tuicon_file_save(&document, &info, false, error, sizeof(error)) == TUICON_FILE_OK);
    fd = open(canonical, O_RDONLY | O_NOFOLLOW);
    CHECK(fd >= 0 && read(fd, bytes, sizeof(bytes)) == 5 && memcmp(bytes, "new\r\n", 5U) == 0);
    CHECK(close(fd) == 0);
    fd = open(canonical, O_WRONLY | O_APPEND);
    CHECK(fd >= 0 && write(fd, "!", 1U) == 1 && close(fd) == 0);
    CHECK(tuicon_file_save(&document, &info, false, error, sizeof(error)) == TUICON_FILE_CONFLICT);
    CHECK(tuicon_file_save(&document, &info, true, error, sizeof(error)) == TUICON_FILE_OK);
    tuicon_file_browser_init(&browser);
    CHECK(tuicon_file_browser_open(&browser, TUICON_FILE_BROWSER_OPEN, TUICON_FILE_BROWSER_OPEN_DOCUMENT,
                                   1U, canonical, error, sizeof(error)));
    CHECK(browser.entry_count > 0U);
    tuicon_file_browser_destroy(&browser);
    CHECK(unlink(canonical) == 0);
    CHECK(tuicon_file_prepare_new(canonical, &info, error, sizeof(error)) == TUICON_FILE_OK);
    CHECK(tuicon_file_save(&document, &info, false, error, sizeof(error)) == TUICON_FILE_OK);
    CHECK(unlink(canonical) == 0);
    tuicon_document_destroy(&document);
    return true;
}
static bool test_windows_serial(void) {
    TuiconSerial serial;
    TuiconSerialConfig config;
    TuiconAppOptions *options = malloc(sizeof(*options));
    char error[256];
    const char *arguments[] = { "tuicon", "COM12", "--baud", "250000" };
    unsigned number;
    CHECK(options != NULL);
    CHECK(tuicon_win_com_name("com12", &number) && number == 12U);
    CHECK(tuicon_win_com_name("\\\\.\\COM123", &number) && number == 123U);
    CHECK(!tuicon_win_com_name("COM0", NULL) && !tuicon_win_com_name("COM1/file", NULL));
    CHECK(!tuicon_win_com_name("COM99999999999999", NULL));
    CHECK(tuicon_app_parse_options(4, arguments, options, error, sizeof(error)));
    CHECK(options->startup_count == 1U && options->startup[0].kind == TUICON_STARTUP_DEVICE);
    free(options);
    tuicon_serial_init(&serial);
    tuicon_serial_config_default(&config);
    CHECK(tuicon_serial_config_valid(&config));
    config.baud_rate = 250000U;
    CHECK(tuicon_serial_config_valid(&config));
    config.parity = (TuiconParity)-1;
    CHECK(!tuicon_serial_config_valid(&config));
    tuicon_serial_config_default(&config);
    CHECK(!tuicon_serial_open(&serial, "COM1/file", &config, error, sizeof(error)) && serial.fd == -1);
    {
        uint8_t *full = calloc(1U, serial.tx.capacity);
        CHECK(full != NULL && tuicon_serial_queue(&serial, full, serial.tx.capacity));
        CHECK(!tuicon_serial_queue(&serial, (const uint8_t *)"x", 1U));
        free(full);
    }
    tuicon_serial_destroy(&serial);
    return true;
}

static bool console_key(WORD key, wchar_t character, DWORD modifiers, TuiconKey expected, int control) {
    INPUT_RECORD record = { .EventType = KEY_EVENT };
    DWORD written;
    uint8_t bytes[128];
    TuiconInputDecoder decoder;
    TuiconInputEvent event;
    ssize_t count;
    record.Event.KeyEvent.bKeyDown = TRUE;
    record.Event.KeyEvent.wRepeatCount = 1U;
    record.Event.KeyEvent.wVirtualKeyCode = key;
    record.Event.KeyEvent.uChar.UnicodeChar = character;
    record.Event.KeyEvent.dwControlKeyState = modifiers;
    CHECK(WriteConsoleInputW(GetStdHandle(STD_INPUT_HANDLE), &record, 1U, &written) && written == 1U);
    count = tuicon_windows_read_input(bytes, sizeof(bytes));
    CHECK(count > 0);
    tuicon_input_init(&decoder);
    tuicon_input_feed(&decoder, bytes, (size_t)count);
    CHECK(tuicon_input_next(&decoder, &event));
    CHECK(event.key == expected);
    if (expected == TUICON_KEY_CONTROL) CHECK(event.control == control);
    return true;
}
static bool test_console_child(void) {
    TuiconTerminal terminal;
    DWORD input_mode, output_mode, restored;
    UINT input_cp = GetConsoleCP(), output_cp = GetConsoleOutputCP();
    CONSOLE_CURSOR_INFO cursor_before, cursor_after;
    char error[256];
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    CHECK(GetConsoleMode(input, &input_mode) && GetConsoleMode(output, &output_mode));
    CHECK(GetConsoleCursorInfo(output, &cursor_before));
    CHECK(tuicon_terminal_start(&terminal, 0, 1, error, sizeof(error)));
    CHECK(FlushConsoleInputBuffer(input));
    CHECK(console_key('Q', 17, LEFT_CTRL_PRESSED, TUICON_KEY_CONTROL, 17));
    CHECK(console_key(VK_SPACE, 0, LEFT_CTRL_PRESSED, TUICON_KEY_CONTROL, 0));
    CHECK(console_key(VK_BACK, 8, 0U, TUICON_KEY_BACKSPACE, 0));
    CHECK(console_key(VK_TAB, 9, SHIFT_PRESSED, TUICON_KEY_SHIFT_TAB, 0));
    CHECK(console_key(VK_PRIOR, 0, 0U, TUICON_KEY_PAGE_UP, 0));
    CHECK(console_key(VK_NEXT, 0, 0U, TUICON_KEY_PAGE_DOWN, 0));
    CHECK(console_key(VK_F1, 0, 0U, TUICON_KEY_F1, 0));
    {
        INPUT_RECORD wheel = { .EventType = MOUSE_EVENT };
        DWORD written;
        uint8_t bytes[128];
        TuiconInputDecoder decoder;
        TuiconInputEvent event;
        ssize_t count;
        wheel.Event.MouseEvent.dwEventFlags = MOUSE_WHEELED;
        wheel.Event.MouseEvent.dwButtonState = (DWORD)(60U << 16U);
        wheel.Event.MouseEvent.dwMousePosition = (COORD){10, 10};
        CHECK(WriteConsoleInputW(input, &wheel, 1U, &written));
        CHECK(tuicon_windows_read_input(bytes, sizeof(bytes)) == 0);
        CHECK(!tuicon_windows_input_ready());
        CHECK(WriteConsoleInputW(input, &wheel, 1U, &written));
        count = tuicon_windows_read_input(bytes, sizeof(bytes));
        CHECK(count > 0);
        tuicon_input_init(&decoder);
        tuicon_input_feed(&decoder, bytes, (size_t)count);
        CHECK(tuicon_input_next(&decoder, &event) && event.mouse_wheel && event.mouse_button == 0);
    }
    {
        static const char paste[] = "\033[200~x\033[201~";
        TuiconInputDecoder decoder;
        TuiconInputEvent event;
        size_t index;
        bool found = false;
        tuicon_input_init(&decoder);
        for (index = 0U; index < sizeof(paste) - 1U; index++) {
            INPUT_RECORD record = { .EventType = KEY_EVENT };
            uint8_t bytes[128];
            DWORD written;
            ssize_t count;
            record.Event.KeyEvent.bKeyDown = TRUE;
            record.Event.KeyEvent.wRepeatCount = 1U;
            record.Event.KeyEvent.uChar.UnicodeChar = (wchar_t)paste[index];
            CHECK(WriteConsoleInputW(input, &record, 1U, &written));
            count = tuicon_windows_read_input(bytes, sizeof(bytes));
            CHECK(count > 0);
            tuicon_input_feed(&decoder, bytes, (size_t)count);
            while (tuicon_input_next(&decoder, &event)) {
                if (event.key == TUICON_KEY_PASTE && event.byte == 'x') found = true;
            }
        }
        CHECK(found);
    }
    tuicon_terminal_restore(&terminal);
    tuicon_terminal_restore(&terminal);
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
    CHECK(CreateProcessW(executable, command, NULL, NULL, FALSE, CREATE_NEW_CONSOLE,
                          NULL, NULL, &startup, &process));
    if (WaitForSingleObject(process.hProcess, 15000U) != WAIT_OBJECT_0) {
        (void)TerminateProcess(process.hProcess, 1U);
        (void)WaitForSingleObject(process.hProcess, 1000U);
    }
    CHECK(GetExitCodeProcess(process.hProcess, &status));
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
    CHECK(status == 0U);
    return true;
}
int main(int argc, char *argv[]) {
    bool ok = true;
    if (argc == 2 && strcmp(argv[1], "--console-test") == 0) return test_console_child() ? 0 : 1;
#define RUN(test) do { bool result = test(); \
    printf("%s: %s\n", #test, result ? "passed" : "FAILED"); ok &= result; } while (0)
    RUN(test_buffer); RUN(test_document); RUN(test_editor); RUN(test_editor_ui);
    RUN(test_input_decoder); RUN(test_terminal_emulator); RUN(test_ui_layout);
    RUN(test_windows_files); RUN(test_windows_serial); RUN(test_windows_console); RUN(test_windows_pty);
    return ok ? 0 : 1;
}
