#include "../src/windows_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool test_windows_pty(void);
typedef struct TeditTestCapture {
    HANDLE pipe;
    HANDLE ready;
    char bytes[1024U * 1024U];
    size_t length;
} TeditTestCapture;
typedef struct TeditTestSession {
    HANDLE input_write, output_read, reader;
    HPCON console;
    PROCESS_INFORMATION process;
    STARTUPINFOEXW startup;
    bool attributes_ready;
    TeditTestCapture *capture;
} TeditTestSession;

static DWORD WINAPI capture_output(void *context) {
    TeditTestCapture *capture = context;
    char buffer[4096];
    DWORD count;
    while (ReadFile(capture->pipe, buffer, sizeof(buffer), &count, NULL) && count > 0U) {
        size_t available = sizeof(capture->bytes) - 1U - capture->length;
        size_t keep = count < available ? count : available;
        memcpy(capture->bytes + capture->length, buffer, keep);
        capture->length += keep;
        capture->bytes[capture->length] = '\0';
        if (capture->length >= 1024U) SetEvent(capture->ready);
    }
    return 0U;
}
static bool captured_text(const TeditTestCapture *capture, const char *expected) {
    char text[256];
    size_t used = 0U, index;
    enum { PLAIN, ESCAPE, CSI } state = PLAIN;
    for (index = 0U; index < capture->length; index++) {
        unsigned char byte = (unsigned char)capture->bytes[index];
        if (state == PLAIN) {
            if (byte == 0x1bU) state = ESCAPE;
            else if (byte >= 32U && byte < 127U) {
                if (used == sizeof(text) - 1U) {
                    memmove(text, text + 1, --used);
                }
                text[used++] = (char)byte; text[used] = '\0';
                if (strstr(text, expected) != NULL) return true;
            }
        } else if (state == ESCAPE) state = byte == '[' ? CSI : PLAIN;
        else if (byte >= 0x40U && byte <= 0x7eU) state = PLAIN;
    }
    return false;
}
static void session_close(TeditTestSession *session) {
    if (session->process.hProcess != NULL) {
        if (WaitForSingleObject(session->process.hProcess, 0U) != WAIT_OBJECT_0) {
            (void)TerminateProcess(session->process.hProcess, 1U);
            (void)WaitForSingleObject(session->process.hProcess, 1000U);
        }
        CloseHandle(session->process.hThread); CloseHandle(session->process.hProcess);
        session->process.hProcess = NULL;
    }
    if (session->console != NULL) { ClosePseudoConsole(session->console); session->console = NULL; }
    if (session->reader != NULL) {
        if (WaitForSingleObject(session->reader, 5000U) != WAIT_OBJECT_0) {
            (void)CancelSynchronousIo(session->reader);
            (void)WaitForSingleObject(session->reader, INFINITE);
        }
        CloseHandle(session->reader); session->reader = NULL;
    }
    if (session->attributes_ready) DeleteProcThreadAttributeList(session->startup.lpAttributeList);
    free(session->startup.lpAttributeList);
    if (session->input_write != NULL) CloseHandle(session->input_write);
    if (session->output_read != NULL) CloseHandle(session->output_read);
    if (session->capture != NULL && session->capture->ready != NULL) CloseHandle(session->capture->ready);
    free(session->capture);
    memset(session, 0, sizeof(*session));
}
/* Starts the real application in a pseudoconsole and waits for its first screen. */
static bool session_start(TeditTestSession *session, wchar_t *command) {
    HANDLE input_read = NULL, output_write = NULL;
    SIZE_T attribute_size = 0U;
    HANDLE saved_input = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE saved_output = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE saved_error = GetStdHandle(STD_ERROR_HANDLE);
    BOOL created;
    memset(session, 0, sizeof(*session));
    session->startup.StartupInfo.cb = sizeof(session->startup);
    session->capture = calloc(1U, sizeof(*session->capture));
    if (session->capture == NULL) return false;
    session->capture->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (session->capture->ready == NULL || !CreatePipe(&input_read, &session->input_write, NULL, 0U) ||
        !CreatePipe(&session->output_read, &output_write, NULL, 0U)) goto failure;
    if (FAILED(CreatePseudoConsole((COORD){100, 30}, input_read, output_write, 0U, &session->console))) goto failure;
    CloseHandle(input_read); input_read = NULL;
    CloseHandle(output_write); output_write = NULL;
    (void)InitializeProcThreadAttributeList(NULL, 1U, 0U, &attribute_size);
    session->startup.lpAttributeList = malloc(attribute_size);
    if (session->startup.lpAttributeList == NULL ||
        !InitializeProcThreadAttributeList(session->startup.lpAttributeList, 1U, 0U, &attribute_size)) goto failure;
    session->attributes_ready = true;
    if (!UpdateProcThreadAttribute(session->startup.lpAttributeList, 0U, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                    session->console, sizeof(session->console), NULL, NULL)) goto failure;
    session->capture->pipe = session->output_read;
    session->reader = CreateThread(NULL, 0U, capture_output, session->capture, 0U, NULL);
    if (session->reader == NULL) goto failure;
    /* Do not pass the test runner's redirected, non-inherited pipe handles
     * to the console child. Let ConPTY initialize its standard console handles. */
    SetStdHandle(STD_INPUT_HANDLE, NULL);
    SetStdHandle(STD_OUTPUT_HANDLE, NULL);
    SetStdHandle(STD_ERROR_HANDLE, NULL);
    created = CreateProcessW(NULL, command, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT,
                              NULL, NULL, &session->startup.StartupInfo, &session->process);
    SetStdHandle(STD_INPUT_HANDLE, saved_input);
    SetStdHandle(STD_OUTPUT_HANDLE, saved_output);
    SetStdHandle(STD_ERROR_HANDLE, saved_error);
    if (!created) { session->process.hProcess = NULL; goto failure; }
    if (WaitForSingleObject(session->capture->ready, 5000U) != WAIT_OBJECT_0) goto failure;
    /* Let the application finish its first poll before input arrives. */
    Sleep(300U);
    return true;
failure:
    if (input_read != NULL) CloseHandle(input_read);
    if (output_write != NULL) CloseHandle(output_write);
    session_close(session);
    return false;
}
static bool session_write(TeditTestSession *session, const char *data, size_t length) {
    DWORD count;
    return WriteFile(session->input_write, data, (DWORD)length, &count, NULL) && count == (DWORD)length;
}
static bool session_exit(TeditTestSession *session, DWORD timeout) {
    DWORD exit_code = 1U;
    if (WaitForSingleObject(session->process.hProcess, timeout) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(session->process.hProcess, &exit_code) || exit_code != 0U) {
        (void)fprintf(stderr, "ConPTY child did not exit cleanly (exit=%lu)\n", exit_code);
        return false;
    }
    ClosePseudoConsole(session->console); session->console = NULL;
    return WaitForSingleObject(session->reader, 5000U) == WAIT_OBJECT_0;
}
static void session_log(const TeditTestSession *session) {
    FILE *log = fopen("build/windows-native/test/console-output.log", "wb");
    if (session->capture == NULL) return;
    if (log != NULL) {
        (void)fwrite(session->capture->bytes, 1U, session->capture->length, log); (void)fclose(log);
    }
    (void)fprintf(stderr, "ConPTY test failed; captured=%zu bytes\n", session->capture->length);
}
static bool read_text_file(const char *path, char *text, size_t capacity, size_t *length) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    *length = fread(text, 1U, capacity - 1U, file);
    text[*length] = '\0';
    (void)fclose(file);
    return true;
}
/* Exercise the real application event loop: create a serial tab, resize, exit. */
static bool test_pty_serial_tab(void) {
    TeditTestSession session;
    wchar_t command[] = L"build\\windows-native\\test\\tedit.exe";
    bool ok;
    if (!session_start(&session, command)) return false;
    ok = session_write(&session, "\024", 1U);
    Sleep(150U);
    ok = ok && SUCCEEDED(ResizePseudoConsole(session.console, (COORD){80, 24}));
    Sleep(150U);
    ok = ok && session_write(&session, "\021", 1U) && session_exit(&session, 10000U) &&
         captured_text(session.capture, "Terminal") && captured_text(session.capture, "DISCONNECTED");
    if (!ok) session_log(&session);
    session_close(&session);
    return ok;
}
/* A bracketed paste must reach the editor as a paste (no auto-indent stair-stepping),
 * and a burst of typed input must be consumed in batches, not one record per redraw. */
static bool test_pty_paste_and_burst(void) {
    static const char path[] = "build/windows-native/test/pty-paste.txt";
    static const char paste[] = "\033[200~    one\n    two\n    three\n\033[201~";
    TeditTestSession session;
    wchar_t command[] = L"build\\windows-native\\test\\tedit.exe build\\windows-native\\test\\pty-paste.txt";
    char *burst = malloc(2000U), text[8192];
    size_t length = 0U, index, letters = 0U;
    ULONGLONG started;
    bool ok;
    (void)DeleteFileA(path);
    if (burst == NULL) return false;
    memset(burst, 'a', 2000U);
    if (!session_start(&session, command)) { free(burst); return false; }
    ok = session_write(&session, paste, sizeof(paste) - 1U);
    Sleep(200U);
    started = GetTickCount64();
    ok = ok && session_write(&session, burst, 2000U) && session_write(&session, "\023", 1U);
    Sleep(200U);
    ok = ok && session_write(&session, "\021", 1U) && session_exit(&session, 15000U);
    /* One record per loop pass took over a minute for this burst. */
    if (ok && GetTickCount64() - started > 10000U) {
        (void)fprintf(stderr, "Typed burst took %llu ms\n", GetTickCount64() - started); ok = false;
    }
    ok = ok && read_text_file(path, text, sizeof(text), &length);
    if (ok) {
        for (index = 0U; index < length; index++) letters += text[index] == 'a';
        ok = strncmp(text, "    one\n    two\n    three\n", 26U) == 0 && letters == 2000U;
        if (!ok) (void)fprintf(stderr, "Pasted file content: %.60s (letters=%zu)\n", text, letters);
    }
    if (!ok) session_log(&session);
    session_close(&session);
    (void)DeleteFileA(path);
    free(burst);
    return ok;
}
bool test_windows_pty(void) {
    return test_pty_serial_tab() && test_pty_paste_and_burst();
}
