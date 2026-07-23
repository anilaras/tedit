#include "tuicon/terminal_emulator.h"

#include <stdbool.h>
#include <string.h>

bool test_terminal_emulator(void);

static bool cell_is(const TuiconTerminalEmulator *emulator, int x, int y, uint32_t glyph) {
    const TuiconVtCell *cell = tuicon_terminal_emulator_cell(emulator, x, y);
    return cell != NULL && cell->glyph == glyph;
}

bool test_terminal_emulator(void) {
    TuiconTerminalEmulator emulator;
    static const uint8_t cursor_and_style[] = "abc\033[2D\033[31;48;5;42mZ";
    static const uint8_t utf8[] = { 0xc5U, 0x9fU };
    static const uint8_t alternate_enter[] = "\033[?1049hA";
    static const uint8_t alternate_leave[] = "\033[?1049l";
    static const uint8_t modes[] = "\033[?1h\033[?2004h";
    static const uint8_t osc[] = "\033]0;untrusted title\aQ";
    const TuiconVtCell *cell;
    if (!tuicon_terminal_emulator_init(&emulator, 12, 4)) return false;
    tuicon_terminal_emulator_feed(&emulator, cursor_and_style, sizeof(cursor_and_style) - 1U);
    cell = tuicon_terminal_emulator_cell(&emulator, 1, 0);
    if (!cell_is(&emulator, 0, 0, 'a') || !cell_is(&emulator, 1, 0, 'Z') || cell == NULL ||
        cell->foreground != (TUICON_VT_COLOR_INDEXED_FLAG | 1U) ||
        cell->background != (TUICON_VT_COLOR_INDEXED_FLAG | 42U)) {
        tuicon_terminal_emulator_destroy(&emulator); return false;
    }
    tuicon_terminal_emulator_feed(&emulator, utf8, sizeof(utf8));
    if (!cell_is(&emulator, 2, 0, 0x015fU)) { tuicon_terminal_emulator_destroy(&emulator); return false; }
    tuicon_terminal_emulator_feed(&emulator, alternate_enter, sizeof(alternate_enter) - 1U);
    if (!emulator.alternate_screen || !cell_is(&emulator, 0, 0, 'A')) {
        tuicon_terminal_emulator_destroy(&emulator); return false;
    }
    tuicon_terminal_emulator_feed(&emulator, alternate_leave, sizeof(alternate_leave) - 1U);
    if (emulator.alternate_screen || !cell_is(&emulator, 0, 0, 'a')) {
        tuicon_terminal_emulator_destroy(&emulator); return false;
    }
    tuicon_terminal_emulator_feed(&emulator, modes, sizeof(modes) - 1U);
    if (!emulator.application_cursor_keys || !emulator.bracketed_paste) {
        tuicon_terminal_emulator_destroy(&emulator); return false;
    }
    tuicon_terminal_emulator_feed(&emulator, osc, sizeof(osc) - 1U);
    if (!cell_is(&emulator, 3, 0, 'Q')) { tuicon_terminal_emulator_destroy(&emulator); return false; }
    if (!tuicon_terminal_emulator_resize(&emulator, 16, 5) || !cell_is(&emulator, 0, 0, 'a') ||
        !tuicon_terminal_emulator_take_dirty(&emulator) || tuicon_terminal_emulator_take_dirty(&emulator)) {
        tuicon_terminal_emulator_destroy(&emulator); return false;
    }
    tuicon_terminal_emulator_destroy(&emulator);
    return true;
}
