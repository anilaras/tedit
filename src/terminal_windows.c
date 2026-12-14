#include "tedit/terminal.h"
#include "tedit/system_clipboard.h"
#include "tedit/unicode.h"
#include "windows_internal.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

/* Bits returned by tedit_terminal_take_signals(); literal values of TEDIT_TERMINAL_SIGNAL_RESIZE (1),
 * TEDIT_TERMINAL_SIGNAL_TERMINATE (2: write recovery copies, then exit) and
 * TEDIT_TERMINAL_SIGNAL_QUIT_REQUEST (4: same path as Ctrl+Q) from tedit/terminal.h. */
enum { TEDIT_WINDOWS_RESIZE = 1, TEDIT_WINDOWS_TERMINATE = 2, TEDIT_WINDOWS_QUIT = 4 };
enum { TEDIT_WINDOWS_RECORD_BATCH = 256, TEDIT_WINDOWS_RECORD_BYTES = 64 };

static volatile LONG signal_flags;
static HANDLE cleanup_event;
/* Input records already read from the console but not yet converted. */
static INPUT_RECORD records[TEDIT_WINDOWS_RECORD_BATCH];
static DWORD record_index, record_count;
/* Bytes of the record being delivered; repeats counts further copies (key repeat, wheel notches). */
static uint8_t pending[TEDIT_WINDOWS_RECORD_BYTES];
static size_t pending_length, pending_offset;
static unsigned pending_repeats;
static wchar_t high_surrogate;
static DWORD previous_buttons;
static int wheel_remainder;

int tedit_win_console_control_flags(unsigned long event) {
    switch (event) {
    case CTRL_C_EVENT: case CTRL_BREAK_EVENT: return TEDIT_WINDOWS_QUIT;
    case CTRL_CLOSE_EVENT: case CTRL_LOGOFF_EVENT: case CTRL_SHUTDOWN_EVENT: return TEDIT_WINDOWS_TERMINATE;
    default: return 0;
    }
}
static BOOL WINAPI tedit_windows_control(DWORD event) {
    int flags = tedit_win_console_control_flags(event);
    if (flags == 0) return FALSE;
    InterlockedOr(&signal_flags, (LONG)flags);
    /* Ctrl+C and Ctrl+Break only ask to quit; returning TRUE keeps the process alive so the
     * normal unsaved-changes prompt runs. Close, logoff and shutdown end the process when
     * this handler returns, so give the main thread time to write recovery copies first. */
    if (flags == TEDIT_WINDOWS_TERMINATE && cleanup_event != NULL) {
        (void)WaitForSingleObject(cleanup_event, 3000U);
    }
    return TRUE;
}
static void tedit_windows_signal(int number) {
    /* The C runtime resets a handler to SIG_DFL before calling it. */
    (void)signal(number, tedit_windows_signal);
    InterlockedOr(&signal_flags, number == SIGTERM ? TEDIT_WINDOWS_TERMINATE : TEDIT_WINDOWS_QUIT);
}
void tedit_terminal_install_signal_handlers(void) {
    (void)signal(SIGINT, tedit_windows_signal);
    (void)signal(SIGTERM, tedit_windows_signal);
#ifdef SIGBREAK
    (void)signal(SIGBREAK, tedit_windows_signal);
#endif
}
int tedit_terminal_take_signals(void) {
    return (int)InterlockedExchange(&signal_flags, 0L);
}
bool tedit_terminal_write_all(int fd, const char *data, unsigned length) {
    unsigned offset = 0U;
    while (offset < length) {
        ssize_t count = write(fd, data + offset, length - offset);
        if (count <= 0) return false;
        offset += (unsigned)count;
    }
    return true;
}
bool tedit_terminal_refresh_size(TeditTerminal *terminal) {
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (terminal == NULL ||
        !GetConsoleScreenBufferInfo((HANDLE)_get_osfhandle(terminal->output_fd), &info)) return false;
    terminal->columns = info.srWindow.Right - info.srWindow.Left + 1;
    terminal->rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    return true;
}
bool tedit_terminal_start(TeditTerminal *terminal, int input_fd, int output_fd, char *error, unsigned capacity) {
    const char *enable = "\033[?1049h\033[?25l\033[?2004h";
    HANDLE input, output;
    DWORD mode;
    CONSOLE_CURSOR_INFO cursor;
    const char *stage = "console handles";
    if (terminal == NULL) return false;
    memset(terminal, 0, sizeof(*terminal));
    terminal->input_fd = input_fd; terminal->output_fd = output_fd;
    terminal->saved_output_translation = -1;
    input = (HANDLE)_get_osfhandle(input_fd); output = (HANDLE)_get_osfhandle(output_fd);
    if (!GetConsoleMode(input, &terminal->saved_input_mode) ||
        !GetConsoleMode(output, &terminal->saved_output_mode)) goto failure;
    if (!GetConsoleCursorInfo(output, &cursor)) goto failure;
    terminal->saved_cursor_size = cursor.dwSize;
    terminal->saved_cursor_visible = cursor.bVisible != FALSE;
    stage = "console modes";
    terminal->has_saved_modes = true;
    terminal->saved_input_cp = GetConsoleCP();
    terminal->saved_output_cp = GetConsoleOutputCP();
    mode = terminal->saved_input_mode;
    mode &= ~(DWORD)(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT | ENABLE_QUICK_EDIT_MODE);
    mode |= ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT;
    /* VT input lets the console encode keys and bracketed paste exactly like a POSIX terminal.
     * Consoles without it still deliver key records, which are translated below. */
    if (!SetConsoleMode(input, mode | ENABLE_VIRTUAL_TERMINAL_INPUT) &&
        !SetConsoleMode(input, mode & ~(DWORD)ENABLE_VIRTUAL_TERMINAL_INPUT)) goto failure;
    if (!SetConsoleMode(output, terminal->saved_output_mode | ENABLE_PROCESSED_OUTPUT |
                                ENABLE_VIRTUAL_TERMINAL_PROCESSING) ||
        !SetConsoleCP(CP_UTF8) || !SetConsoleOutputCP(CP_UTF8)) goto failure;
    stage = "binary output";
    terminal->saved_output_translation = _setmode(output_fd, _O_BINARY);
    if (terminal->saved_output_translation == -1) goto failure;
    stage = "control handler";
    if (cleanup_event == NULL) cleanup_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    else ResetEvent(cleanup_event);
    if (cleanup_event == NULL || !SetConsoleCtrlHandler(tedit_windows_control, TRUE)) goto failure;
    record_index = 0U; record_count = 0U; pending_length = 0U; pending_offset = 0U; pending_repeats = 0U;
    high_surrogate = 0; previous_buttons = 0U; wheel_remainder = 0;
    stage = "initial screen";
    terminal->active = true;
    if (!tedit_terminal_write_all(output_fd, enable, (unsigned)strlen(enable)) ||
        !tedit_terminal_refresh_size(terminal)) goto failure;
    return true;
failure:
    if (error != NULL && capacity > 0U) {
        (void)snprintf(error, capacity,
                       "TEDIT requires an interactive Windows 10/11 console with VT output (%s, error %lu).",
                       stage, GetLastError());
    }
    tedit_terminal_restore(terminal);
    return false;
}
void tedit_terminal_restore(TeditTerminal *terminal) {
    const char *disable = "\033[?2004l\033[0m\033[?25h\033[?1049l";
    if (terminal == NULL) return;
    if (terminal->active) (void)tedit_terminal_write_all(terminal->output_fd, disable, (unsigned)strlen(disable));
    if (terminal->has_saved_modes) {
        (void)SetConsoleMode((HANDLE)_get_osfhandle(terminal->input_fd), terminal->saved_input_mode);
        (void)SetConsoleMode((HANDLE)_get_osfhandle(terminal->output_fd), terminal->saved_output_mode);
        CONSOLE_CURSOR_INFO cursor = { terminal->saved_cursor_size, terminal->saved_cursor_visible };
        (void)SetConsoleCursorInfo((HANDLE)_get_osfhandle(terminal->output_fd), &cursor);
        (void)SetConsoleCP(terminal->saved_input_cp);
        (void)SetConsoleOutputCP(terminal->saved_output_cp);
        if (terminal->saved_output_translation != -1) {
            (void)_setmode(terminal->output_fd, terminal->saved_output_translation);
        }
        terminal->has_saved_modes = false;
    }
    terminal->active = false;
    if (cleanup_event != NULL) {
        (void)SetEvent(cleanup_event);
        (void)SetConsoleCtrlHandler(tedit_windows_control, FALSE);
        /* A console-control callback may still be waiting on this event.
         * Keep the one process-lifetime handle valid until process teardown. */
    }
}
bool tedit_windows_input_ready(void) {
    DWORD count;
    return pending_offset < pending_length || record_index < record_count ||
           (GetNumberOfConsoleInputEvents(GetStdHandle(STD_INPUT_HANDLE), &count) && count > 0U);
}
static unsigned tedit_windows_modifiers(DWORD state) {
    unsigned modifiers = 1U;
    if ((state & SHIFT_PRESSED) != 0U) modifiers += 1U;
    if ((state & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0U) modifiers += 2U;
    if ((state & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0U) modifiers += 4U;
    return modifiers;
}
/* Combines UTF-16 units across records (and across reads). Returns 0 while a pair is open. */
static uint32_t tedit_windows_codepoint(uint32_t unit) {
    uint32_t high = (uint32_t)high_surrogate;
    if (unit == 0U) return 0U;
    if (unit >= 0xd800U && unit <= 0xdbffU) { high_surrogate = (wchar_t)unit; return 0U; }
    high_surrogate = 0;
    if (unit >= 0xdc00U && unit <= 0xdfffU) {
        return high != 0U ? 0x10000U + ((high - 0xd800U) << 10U) + unit - 0xdc00U : 0xfffdU;
    }
    return unit;
}
static int tedit_windows_text(uint32_t unit, uint8_t *output) {
    uint32_t glyph = tedit_windows_codepoint(unit);
    return glyph == 0U ? 0 : (int)tedit_utf8_encode(glyph, output);
}
static int tedit_windows_key(const KEY_EVENT_RECORD *key, uint8_t *output) {
    char *text = (char *)output;
    unsigned modifiers = tedit_windows_modifiers(key->dwControlKeyState);
    unsigned parameter = 1U;
    char final = '\0';
    uint32_t glyph = (uint32_t)key->uChar.UnicodeChar;
    if (!key->bKeyDown) {
        /* Alt+numpad composition delivers its character only on the Alt key-up record. */
        return key->wVirtualKeyCode == VK_MENU && glyph != 0U ? tedit_windows_text(glyph, output) : 0;
    }
    /* With VT input the console already encoded the key as text or an escape sequence. */
    if (key->wVirtualKeyCode == 0U && glyph != 0U) return tedit_windows_text(glyph, output);
    if (key->wVirtualKeyCode == VK_BACK) glyph = 127U;
    if (key->wVirtualKeyCode == VK_TAB && modifiers == 2U) {
        return snprintf(text, TEDIT_WINDOWS_RECORD_BYTES, "\033[Z");
    }
    if (glyph > 0U && glyph < 32U && modifiers == 5U &&
        key->wVirtualKeyCode != VK_RETURN && key->wVirtualKeyCode != VK_TAB) {
        output[0] = (uint8_t)glyph; return 1;
    }
    if (glyph > 0U && glyph < 32U && (key->dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0U &&
        key->wVirtualKeyCode != VK_RETURN && key->wVirtualKeyCode != VK_TAB &&
        key->wVirtualKeyCode != VK_ESCAPE) glyph += 64U;
    switch (key->wVirtualKeyCode) {
    case VK_UP: final = 'A'; break;
    case VK_DOWN: final = 'B'; break;
    case VK_RIGHT: final = 'C'; break;
    case VK_LEFT: final = 'D'; break;
    case VK_HOME: final = 'H'; break;
    case VK_END: final = 'F'; break;
    case VK_INSERT: parameter = 2U; final = '~'; break;
    case VK_DELETE: parameter = 3U; final = '~'; break;
    case VK_PRIOR: parameter = 5U; final = '~'; break;
    case VK_NEXT: parameter = 6U; final = '~'; break;
    case VK_F1: case VK_F2: case VK_F3: case VK_F4:
        final = (char)('P' + key->wVirtualKeyCode - VK_F1); break;
    case VK_F5: parameter = 15U; final = '~'; break;
    case VK_F6: parameter = 17U; final = '~'; break;
    case VK_F7: parameter = 18U; final = '~'; break;
    case VK_F8: parameter = 19U; final = '~'; break;
    case VK_F9: parameter = 20U; final = '~'; break;
    case VK_F10: parameter = 21U; final = '~'; break;
    case VK_F11: parameter = 23U; final = '~'; break;
    case VK_F12: parameter = 24U; final = '~'; break;
    default: break;
    }
    if (final != '\0') {
        return snprintf(text, TEDIT_WINDOWS_RECORD_BYTES, "\033[%u;%u%c", parameter, modifiers, final);
    }
    glyph = tedit_windows_codepoint(glyph);
    /* AltGr is text input, not a Ctrl+Alt shortcut. */
    if ((key->dwControlKeyState & RIGHT_ALT_PRESSED) != 0U && glyph >= 0x20U) modifiers = 1U;
    /* Ctrl+Space; a VT-input console reports it as Ctrl+Shift+2 without a character. */
    if (glyph == 0U && (modifiers == 5U || modifiers == 6U) &&
        (key->wVirtualKeyCode == VK_SPACE || key->wVirtualKeyCode == '2')) {
        glyph = '@'; modifiers = 5U;
    }
    if (glyph == 0U) return 0;
    if (modifiers == 1U) return (int)tedit_utf8_encode(glyph, output);
    return snprintf(text, TEDIT_WINDOWS_RECORD_BYTES, "\033[%u;%uu", (unsigned)glyph, modifiers);
}
static int tedit_windows_mouse(const MOUSE_EVENT_RECORD *mouse, uint8_t *output, unsigned *repeats) {
    unsigned button;
    char suffix = 'M';
    DWORD buttons = mouse->dwButtonState & 0xffffU;
    *repeats = 1U;
    if (mouse->dwEventFlags == MOUSE_WHEELED) {
        wheel_remainder += (int)(SHORT)HIWORD(mouse->dwButtonState);
        if (wheel_remainder > -WHEEL_DELTA && wheel_remainder < WHEEL_DELTA) return 0;
        button = wheel_remainder > 0 ? 64U : 65U;
        *repeats = (unsigned)(wheel_remainder > 0 ? wheel_remainder : -wheel_remainder) / WHEEL_DELTA;
        wheel_remainder %= WHEEL_DELTA;
    } else {
        DWORD pressed = buttons != 0U ? buttons : previous_buttons;
        button = (pressed & FROM_LEFT_1ST_BUTTON_PRESSED) != 0U ? 0U :
                 (pressed & RIGHTMOST_BUTTON_PRESSED) != 0U ? 2U : 1U;
        if (buttons == 0U) suffix = 'm';
        if (mouse->dwEventFlags == MOUSE_MOVED) {
            if (buttons == 0U) return 0;
            button |= 32U;
        }
        if (mouse->dwEventFlags == MOUSE_HWHEELED) return 0;
        previous_buttons = buttons;
    }
    return snprintf((char *)output, TEDIT_WINDOWS_RECORD_BYTES, "\033[<%u;%d;%d%c", button,
                    (int)mouse->dwMousePosition.X + 1, (int)mouse->dwMousePosition.Y + 1, suffix);
}
static void tedit_windows_convert(const INPUT_RECORD *record) {
    int length = 0;
    unsigned repeats = 1U;
    if (record->EventType == WINDOW_BUFFER_SIZE_EVENT) {
        InterlockedOr(&signal_flags, TEDIT_WINDOWS_RESIZE);
    } else if (record->EventType == KEY_EVENT) {
        length = tedit_windows_key(&record->Event.KeyEvent, pending);
        if (record->Event.KeyEvent.bKeyDown && record->Event.KeyEvent.wRepeatCount > 1U) {
            repeats = record->Event.KeyEvent.wRepeatCount;
        }
    } else if (record->EventType == MOUSE_EVENT) {
        length = tedit_windows_mouse(&record->Event.MouseEvent, pending, &repeats);
    }
    pending_offset = 0U;
    pending_length = length > 0 && (size_t)length < sizeof(pending) && repeats > 0U ? (size_t)length : 0U;
    pending_repeats = pending_length > 0U ? repeats - 1U : 0U;
}
/* Drains every record that is already queued, up to capacity bytes, without waiting.
 * Bytes that do not fit stay pending for the next call. */
ssize_t tedit_windows_read_input(uint8_t *data, size_t capacity) {
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    size_t used = 0U;
    if (data == NULL || capacity == 0U) { errno = EINVAL; return -1; }
    while (used < capacity) {
        if (pending_offset < pending_length) {
            size_t chunk = pending_length - pending_offset;
            if (chunk > capacity - used) chunk = capacity - used;
            memcpy(data + used, pending + pending_offset, chunk);
            used += chunk; pending_offset += chunk;
            if (pending_offset == pending_length && pending_repeats > 0U) { pending_repeats--; pending_offset = 0U; }
            continue;
        }
        if (record_index == record_count) {
            DWORD available = 0U, count = 0U;
            if (!GetNumberOfConsoleInputEvents(input, &available) ||
                (available > 0U && !ReadConsoleInputW(input, records, available < TEDIT_WINDOWS_RECORD_BATCH ?
                                                      available : TEDIT_WINDOWS_RECORD_BATCH, &count))) {
                if (used > 0U) break;
                tedit_win_errno(GetLastError()); return -1;
            }
            record_index = 0U; record_count = count;
            if (count == 0U) break;
        }
        tedit_windows_convert(&records[record_index++]);
    }
    return (ssize_t)used;
}
ssize_t tedit_terminal_read_input(TeditTerminal *terminal, uint8_t *data, size_t capacity) {
    (void)terminal;
    return tedit_windows_read_input(data, capacity);
}
bool tedit_terminal_copy_to_clipboard(const TeditTerminal *terminal, const uint8_t *data, size_t length) {
    TeditSystemClipboard clipboard;
    bool result;
    if (terminal == NULL || !terminal->active) return false;
    tedit_system_clipboard_init(&clipboard, 64U * 1024U * 1024U);
    result = tedit_system_clipboard_start_copy(&clipboard, data, length, false);
    tedit_system_clipboard_destroy(&clipboard);
    return result;
}
