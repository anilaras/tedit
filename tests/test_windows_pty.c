#include "../src/windows_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool test_windows_pty(void);
typedef struct TuiconTestCapture {
    HANDLE pipe;
    HANDLE ready;
    char bytes[1024U * 1024U];
    size_t length;
} TuiconTestCapture;

static DWORD WINAPI capture_output(void *context) {
    TuiconTestCapture *capture = context;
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
static bool captured_text(const TuiconTestCapture *capture, const char *expected) {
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
bool test_windows_pty(void) {
    HANDLE input_read = NULL, input_write = NULL, output_read = NULL, output_write = NULL, reader = NULL;
    HPCON console = NULL;
    STARTUPINFOEXW startup;
    PROCESS_INFORMATION process = { 0 };
    SIZE_T attribute_size = 0U;
    TuiconTestCapture *capture = calloc(1U, sizeof(*capture));
    wchar_t command[] = L"build\\windows-native\\test\\tuicon.exe";
    DWORD count, exit_code = 1U;
    bool ok = false, attributes_ready = false;
    HRESULT result;
    memset(&startup, 0, sizeof(startup));
    startup.StartupInfo.cb = sizeof(startup);
    if (capture == NULL) return false;
    capture->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (capture->ready == NULL || !CreatePipe(&input_read, &input_write, NULL, 0U) ||
        !CreatePipe(&output_read, &output_write, NULL, 0U)) goto cleanup;
    result = CreatePseudoConsole((COORD){100, 30}, input_read, output_write, 0U, &console);
    if (FAILED(result)) goto cleanup;
    CloseHandle(input_read); input_read = NULL;
    CloseHandle(output_write); output_write = NULL;
    (void)InitializeProcThreadAttributeList(NULL, 1U, 0U, &attribute_size);
    startup.lpAttributeList = malloc(attribute_size);
    if (startup.lpAttributeList == NULL ||
        !InitializeProcThreadAttributeList(startup.lpAttributeList, 1U, 0U, &attribute_size)) goto cleanup;
    attributes_ready = true;
    if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0U, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                    console, sizeof(console), NULL, NULL)) goto cleanup;
    capture->pipe = output_read;
    reader = CreateThread(NULL, 0U, capture_output, capture, 0U, NULL);
    if (reader == NULL) goto cleanup;
    {
        HANDLE saved_input = GetStdHandle(STD_INPUT_HANDLE);
        HANDLE saved_output = GetStdHandle(STD_OUTPUT_HANDLE);
        HANDLE saved_error = GetStdHandle(STD_ERROR_HANDLE);
        BOOL created;
        /* Do not pass the test runner's redirected, non-inherited pipe handles
         * to the console child. Let ConPTY initialize its standard console handles. */
        SetStdHandle(STD_INPUT_HANDLE, NULL);
        SetStdHandle(STD_OUTPUT_HANDLE, NULL);
        SetStdHandle(STD_ERROR_HANDLE, NULL);
        created = CreateProcessW(NULL, command, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT,
                                  NULL, NULL, &startup.StartupInfo, &process);
        SetStdHandle(STD_INPUT_HANDLE, saved_input);
        SetStdHandle(STD_OUTPUT_HANDLE, saved_output);
        SetStdHandle(STD_ERROR_HANDLE, saved_error);
        if (!created) goto cleanup;
    }
    if (WaitForSingleObject(capture->ready, 5000U) != WAIT_OBJECT_0) goto cleanup;
    /* Exercise the real application event loop: create a serial tab, resize, exit. */
    if (!WriteFile(input_write, "\024", 1U, &count, NULL) || count != 1U) goto cleanup;
    Sleep(150U);
    if (FAILED(ResizePseudoConsole(console, (COORD){80, 24}))) goto cleanup;
    Sleep(150U);
    if (!WriteFile(input_write, "\021", 1U, &count, NULL) || count != 1U) goto cleanup;
    if (WaitForSingleObject(process.hProcess, 10000U) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(process.hProcess, &exit_code) || exit_code != 0U) goto cleanup;
    ClosePseudoConsole(console); console = NULL;
    if (WaitForSingleObject(reader, 5000U) != WAIT_OBJECT_0) goto cleanup;
    ok = captured_text(capture, "Terminal") && captured_text(capture, "DISCONNECTED");
cleanup:
    if (process.hProcess != NULL) {
        if (WaitForSingleObject(process.hProcess, 0U) != WAIT_OBJECT_0) {
            (void)TerminateProcess(process.hProcess, 1U);
            (void)WaitForSingleObject(process.hProcess, 1000U);
        }
        CloseHandle(process.hThread); CloseHandle(process.hProcess);
    }
    if (console != NULL) ClosePseudoConsole(console);
    if (reader != NULL) {
        if (WaitForSingleObject(reader, 5000U) != WAIT_OBJECT_0) {
            (void)CancelSynchronousIo(reader);
            (void)WaitForSingleObject(reader, INFINITE);
        }
        CloseHandle(reader);
    }
    if (!ok) {
        FILE *log = fopen("build/windows-native/test/console-output.log", "wb");
        if (log != NULL) { (void)fwrite(capture->bytes, 1U, capture->length, log); (void)fclose(log); }
        (void)fprintf(stderr, "ConPTY test failed; exit=%lu; captured=%zu bytes\n", exit_code, capture->length);
    }
    if (attributes_ready) DeleteProcThreadAttributeList(startup.lpAttributeList);
    free(startup.lpAttributeList);
    if (input_read != NULL) CloseHandle(input_read);
    if (input_write != NULL) CloseHandle(input_write);
    if (output_read != NULL) CloseHandle(output_read);
    if (output_write != NULL) CloseHandle(output_write);
    if (capture->ready != NULL) CloseHandle(capture->ready);
    free(capture);
    return ok;
}
