#include "tuicon/terminal.h"
#include "tuicon/system_clipboard.h"
#include "tuicon/unicode.h"
#include "windows_internal.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

static volatile LONG signal_flags;
static HANDLE cleanup_event;
static char repeated[64];
static size_t repeated_length;
static unsigned repeats;
static wchar_t high_surrogate;
static DWORD previous_buttons;
static int wheel_remainder;

static BOOL WINAPI tuicon_windows_control(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT || event == CTRL_CLOSE_EVENT ||
        event == CTRL_LOGOFF_EVENT || event == CTRL_SHUTDOWN_EVENT) {
        InterlockedOr(&signal_flags, 2L);
        if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT && cleanup_event != NULL) {
            (void)WaitForSingleObject(cleanup_event, 3000U);
        }
        return TRUE;
    }
    return FALSE;
}
static void tuicon_windows_signal(int number) {
    (void)number;
    InterlockedOr(&signal_flags, 2L);
}
void tuicon_terminal_install_signal_handlers(void) {
    (void)signal(SIGINT, tuicon_windows_signal);
    (void)signal(SIGTERM, tuicon_windows_signal);
}
int tuicon_terminal_take_signals(void) {
    return (int)InterlockedExchange(&signal_flags, 0L);
}
bool tuicon_terminal_write_all(int fd, const char *data, unsigned length) {
    unsigned offset = 0U;
    while (offset < length) {
        ssize_t count = write(fd, data + offset, length - offset);
        if (count <= 0) return false;
        offset += (unsigned)count;
    }
    return true;
}
bool tuicon_terminal_refresh_size(TuiconTerminal *terminal) {
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (terminal == NULL ||
        !GetConsoleScreenBufferInfo((HANDLE)_get_osfhandle(terminal->output_fd), &info)) return false;
    terminal->columns = info.srWindow.Right - info.srWindow.Left + 1;
    terminal->rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    return true;
}
bool tuicon_terminal_start(TuiconTerminal *terminal, int input_fd, int output_fd, char *error, unsigned capacity) {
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
    mode &= ~(DWORD)(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT |
                      ENABLE_QUICK_EDIT_MODE | ENABLE_VIRTUAL_TERMINAL_INPUT);
    mode |= ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT;
    if (!SetConsoleMode(input, mode) ||
        !SetConsoleMode(output, terminal->saved_output_mode | ENABLE_PROCESSED_OUTPUT |
                                ENABLE_VIRTUAL_TERMINAL_PROCESSING) ||
        !SetConsoleCP(CP_UTF8) || !SetConsoleOutputCP(CP_UTF8)) goto failure;
    stage = "binary output";
    terminal->saved_output_translation = _setmode(output_fd, _O_BINARY);
    if (terminal->saved_output_translation == -1) goto failure;
    stage = "control handler";
    if (cleanup_event == NULL) cleanup_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    else ResetEvent(cleanup_event);
    if (cleanup_event == NULL || !SetConsoleCtrlHandler(tuicon_windows_control, TRUE)) goto failure;
    repeats = 0U; repeated_length = 0U; high_surrogate = 0; previous_buttons = 0U; wheel_remainder = 0;
    stage = "initial screen";
    terminal->active = true;
    if (!tuicon_terminal_write_all(output_fd, enable, (unsigned)strlen(enable)) ||
        !tuicon_terminal_refresh_size(terminal)) goto failure;
    return true;
failure:
    if (error != NULL && capacity > 0U) {
        (void)snprintf(error, capacity,
                       "TUICON requires an interactive Windows 10/11 console with VT output (%s, error %lu).",
                       stage, GetLastError());
    }
    tuicon_terminal_restore(terminal);
    return false;
}
void tuicon_terminal_restore(TuiconTerminal *terminal) {
    const char *disable = "\033[?2004l\033[0m\033[?25h\033[?1049l";
    if (terminal == NULL) return;
    if (terminal->active) (void)tuicon_terminal_write_all(terminal->output_fd, disable, (unsigned)strlen(disable));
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
        (void)SetConsoleCtrlHandler(tuicon_windows_control, FALSE);
        /* A console-control callback may still be waiting on this event.
         * Keep the one process-lifetime handle valid until process teardown. */
    }
}
bool tuicon_windows_input_ready(void) {
    DWORD count;
    return repeats > 0U || (GetNumberOfConsoleInputEvents(GetStdHandle(STD_INPUT_HANDLE), &count) && count > 0U);
}
static unsigned tuicon_windows_modifiers(DWORD state) {
    unsigned modifiers = 1U;
    if ((state & SHIFT_PRESSED) != 0U) modifiers += 1U;
    if ((state & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0U) modifiers += 2U;
    if ((state & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0U) modifiers += 4U;
    return modifiers;
}
static int tuicon_windows_key(const KEY_EVENT_RECORD *key) {
    unsigned modifiers = tuicon_windows_modifiers(key->dwControlKeyState);
    unsigned parameter = 1U;
    char final = '\0';
    uint32_t glyph = (uint32_t)key->uChar.UnicodeChar;
    if (!key->bKeyDown) return 0;
    if (key->wVirtualKeyCode == VK_BACK) glyph = 127U;
    if (key->wVirtualKeyCode == VK_TAB && modifiers == 2U) {
        return snprintf(repeated, sizeof(repeated), "\033[Z");
    }
    if (glyph > 0U && glyph < 32U && modifiers == 5U &&
        key->wVirtualKeyCode != VK_RETURN && key->wVirtualKeyCode != VK_TAB) {
        repeated[0] = (char)glyph; return 1;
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
    if (final != '\0') return snprintf(repeated, sizeof(repeated), "\033[%u;%u%c", parameter, modifiers, final);
    if (glyph >= 0xd800U && glyph <= 0xdbffU) { high_surrogate = (wchar_t)glyph; return 0; }
    if (glyph >= 0xdc00U && glyph <= 0xdfffU) {
        glyph = high_surrogate != 0 ? 0x10000U + (((uint32_t)high_surrogate - 0xd800U) << 10U) +
                                    glyph - 0xdc00U : 0xfffdU;
    }
    high_surrogate = 0;
    /* AltGr is text input, not a Ctrl+Alt shortcut. */
    if ((key->dwControlKeyState & RIGHT_ALT_PRESSED) != 0U && glyph >= 0x20U) modifiers = 1U;
    if (glyph == 0U && (modifiers == 5U || modifiers == 6U) &&
        (key->wVirtualKeyCode == VK_SPACE || key->wVirtualKeyCode == '2')) glyph = '@';
    if (glyph == 0U) return 0;
    if (modifiers == 1U) {
        uint8_t utf8[4];
        size_t length = tuicon_utf8_encode(glyph, utf8);
        memcpy(repeated, utf8, length);
        return (int)length;
    }
    return snprintf(repeated, sizeof(repeated), "\033[%u;%uu", (unsigned)glyph, modifiers);
}
ssize_t tuicon_windows_read_input(uint8_t *data, size_t capacity) {
    INPUT_RECORD record;
    DWORD count;
    int length = 0;
    if (data == NULL || capacity < sizeof(repeated)) { errno = EINVAL; return -1; }
    if (repeats == 0U) {
        if (!ReadConsoleInputW(GetStdHandle(STD_INPUT_HANDLE), &record, 1U, &count)) {
            tuicon_win_errno(GetLastError()); return -1;
        }
        if (count == 0U) return 0;
        if (record.EventType == WINDOW_BUFFER_SIZE_EVENT) InterlockedOr(&signal_flags, 1L);
        else if (record.EventType == KEY_EVENT) {
            length = tuicon_windows_key(&record.Event.KeyEvent);
            repeats = record.Event.KeyEvent.wRepeatCount;
        } else if (record.EventType == MOUSE_EVENT) {
            MOUSE_EVENT_RECORD *mouse = &record.Event.MouseEvent;
            unsigned button;
            char suffix = 'M';
            DWORD buttons = mouse->dwButtonState & 0xffffU;
            repeats = 1U;
            if (mouse->dwEventFlags == MOUSE_WHEELED) {
                wheel_remainder += (int)(SHORT)HIWORD(mouse->dwButtonState);
                if (wheel_remainder > -WHEEL_DELTA && wheel_remainder < WHEEL_DELTA) { repeats = 0U; return 0; }
                button = wheel_remainder > 0 ? 64U : 65U;
                repeats = (unsigned)(wheel_remainder > 0 ? wheel_remainder : -wheel_remainder) / WHEEL_DELTA;
                wheel_remainder %= WHEEL_DELTA;
            } else {
                DWORD pressed = buttons != 0U ? buttons : previous_buttons;
                button = (pressed & FROM_LEFT_1ST_BUTTON_PRESSED) != 0U ? 0U :
                         (pressed & RIGHTMOST_BUTTON_PRESSED) != 0U ? 2U : 1U;
                if (buttons == 0U) suffix = 'm';
                if (mouse->dwEventFlags == MOUSE_MOVED) {
                    if (buttons == 0U) { repeats = 0U; return 0; }
                    button |= 32U;
                }
                if (mouse->dwEventFlags == MOUSE_HWHEELED) { repeats = 0U; return 0; }
                previous_buttons = buttons;
            }
            length = snprintf(repeated, sizeof(repeated), "\033[<%u;%d;%d%c", button,
                               (int)mouse->dwMousePosition.X + 1, (int)mouse->dwMousePosition.Y + 1, suffix);
        }
        if (length <= 0 || (size_t)length >= sizeof(repeated)) { repeats = 0U; return 0; }
        repeated_length = (size_t)length;
        if (repeats == 0U) repeats = 1U;
    }
    memcpy(data, repeated, repeated_length); repeats--;
    return (ssize_t)repeated_length;
}
ssize_t tuicon_terminal_read_input(TuiconTerminal *terminal, uint8_t *data, size_t capacity) {
    (void)terminal;
    return tuicon_windows_read_input(data, capacity);
}
bool tuicon_terminal_copy_to_clipboard(const TuiconTerminal *terminal, const uint8_t *data, size_t length) {
    TuiconSystemClipboard clipboard;
    bool result;
    if (terminal == NULL || !terminal->active) return false;
    tuicon_system_clipboard_init(&clipboard, 64U * 1024U * 1024U);
    result = tuicon_system_clipboard_start_copy(&clipboard, data, length, false);
    tuicon_system_clipboard_destroy(&clipboard);
    return result;
}
