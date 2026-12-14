#include "tedit/terminal_emulator.h"

#include <stdbool.h>
#include <string.h>

bool test_terminal_emulator(void);

static bool cell_is(const TeditTerminalEmulator *emulator, int x, int y, uint32_t glyph) {
    const TeditVtCell *cell = tedit_terminal_emulator_cell(emulator, x, y);
    return cell != NULL && cell->glyph == glyph;
}

static bool test_scrollback(void) {
    TeditTerminalEmulator emulator;
    const TeditVtCell *cell;
    size_t index, saved;
    bool ok = false;
    if (!tedit_terminal_emulator_init(&emulator, 8, 3)) return false;
    tedit_terminal_emulator_feed(&emulator, (const uint8_t *)"\033[31mA\r\nB\r\nC\r\nD", 15U);
    if (emulator.history_length != 1U) goto cleanup;
    tedit_terminal_emulator_scroll(&emulator, 1U);
    cell = tedit_terminal_emulator_view_cell(&emulator, 0, 0);
    if (cell == NULL || cell->glyph != 'A' || cell->foreground != (TEDIT_VT_COLOR_INDEXED_FLAG | 1U)) goto cleanup;
    tedit_terminal_emulator_feed(&emulator, (const uint8_t *)"\r\nE", 3U);
    if (emulator.view_offset != 2U || tedit_terminal_emulator_view_cell(&emulator, 0, 0)->glyph != 'A') goto cleanup;
    if (!tedit_terminal_emulator_resize(&emulator, 12, 4) ||
        tedit_terminal_emulator_view_cell(&emulator, 0, 0)->glyph != 'A') goto cleanup;
    saved = emulator.history_length;
    {
        static const uint8_t alternate[] = "\033[?1049h1\r\n2\r\n3\r\n4\r\n5\033[?1049l";
        tedit_terminal_emulator_feed(&emulator, alternate, sizeof(alternate) - 1U);
    }
    if (emulator.history_length != saved) goto cleanup;
    for (index = 0U; index < TEDIT_VT_HISTORY_ROWS + 10U; index++) {
        tedit_terminal_emulator_feed(&emulator, (const uint8_t *)"\r\nx", 3U);
    }
    if (emulator.history_length != emulator.history_capacity ||
        emulator.view_offset != emulator.history_capacity) goto cleanup;
    tedit_terminal_emulator_scroll(&emulator, SIZE_MAX);
    if (emulator.view_offset != emulator.history_length) goto cleanup;
    tedit_terminal_emulator_scroll(&emulator, 0U);
    if (!emulator.follow || emulator.view_offset != 0U) goto cleanup;
    tedit_terminal_emulator_reset(&emulator);
    if (emulator.history_length != 0U || emulator.view_offset != 0U) goto cleanup;
    if (!tedit_terminal_emulator_resize(&emulator, 1, 1)) goto cleanup;
    tedit_terminal_emulator_feed(&emulator, (const uint8_t *)"AB", 2U);
    if (emulator.history_length != 1U || !cell_is(&emulator, 0, 0, 'B')) goto cleanup;
    ok = true;
cleanup:
    tedit_terminal_emulator_destroy(&emulator);
    return ok;
}

static void feed_text(TeditTerminalEmulator *emulator, const char *text) {
    tedit_terminal_emulator_feed(emulator, (const uint8_t *)text, strlen(text));
}

static bool cursor_at(const TeditTerminalEmulator *emulator, int x, int y) {
    return emulator->cursor_x == x && emulator->cursor_y == y;
}

/* Huge CSI parameters must clamp to the grid instead of overflowing the cursor arithmetic. */
static bool test_cursor_bounds(void) {
    static const char *const huge_moves[] = {
        "\033[2147483647A", "\033[2147483647B", "\033[2147483647C", "\033[2147483647D",
        "\033[2147483647E", "\033[2147483647F", "\033[2147483647G", "\033[2147483647d",
        "\033[2147483647;2147483647H", "\033[99999999999999999999;99999999999999999999f",
        "\033[2147483647X", "\033[2147483647@", "\033[2147483647P", "\033[2147483647L",
        "\033[2147483647M", "\033[2147483647S", "\033[2147483647T", "\033[2147483647b",
        "\033[2147483647;2147483647r", "\033[2147483647J", "\033[2147483647K"
    };
    TeditTerminalEmulator emulator;
    size_t index;
    bool ok = false;
    if (!tedit_terminal_emulator_init(&emulator, 80, 24)) return false;
    feed_text(&emulator, "\033[5;5H\033[2147483647B");
    if (!cursor_at(&emulator, 4, 23)) goto cleanup;
    feed_text(&emulator, "X");
    if (!cell_is(&emulator, 4, 23, 'X')) goto cleanup;
    feed_text(&emulator, "\033[5;5H\033[2147483647C");
    if (!cursor_at(&emulator, 79, 4)) goto cleanup;
    feed_text(&emulator, "\033[5;5H\033[2147483647A");
    if (!cursor_at(&emulator, 4, 0)) goto cleanup;
    feed_text(&emulator, "\033[5;5H\033[2147483647D\033[2147483647F");
    if (!cursor_at(&emulator, 0, 0)) goto cleanup;
    feed_text(&emulator, "\033[5;20r\033[?6h\033[2147483647;1H");
    if (!cursor_at(&emulator, 0, 19)) goto cleanup;
    feed_text(&emulator, "\033[2147483647A");
    if (!cursor_at(&emulator, 0, 4)) goto cleanup;
    feed_text(&emulator, "\033[?6l\033[r");
    for (index = 0U; index < sizeof(huge_moves) / sizeof(huge_moves[0]); index++) {
        feed_text(&emulator, "\033[12;40H");
        feed_text(&emulator, huge_moves[index]);
        if (emulator.cursor_x < 0 || emulator.cursor_x >= 80 || emulator.cursor_y < 0 ||
            emulator.cursor_y >= 24 || emulator.scroll_top < 0 || emulator.scroll_bottom >= 24 ||
            emulator.scroll_top > emulator.scroll_bottom) goto cleanup;
        feed_text(&emulator, "Z");
    }
    ok = true;
cleanup:
    tedit_terminal_emulator_destroy(&emulator);
    return ok;
}

/* Saved cursors from a larger grid must be clamped on resize and on every restore. */
static bool test_saved_cursor_resize(void) {
    TeditTerminalEmulator emulator;
    bool ok = false;
    if (!tedit_terminal_emulator_init(&emulator, 80, 24)) return false;
    feed_text(&emulator, "\033[24;80H\0337\033[s");
    if (!tedit_terminal_emulator_resize(&emulator, 40, 10)) goto cleanup;
    feed_text(&emulator, "\0338");
    if (!cursor_at(&emulator, 39, 9)) goto cleanup;
    feed_text(&emulator, "A\033[1;1H\033[u");
    if (!cursor_at(&emulator, 39, 9)) goto cleanup;
    feed_text(&emulator, "B");
    if (!tedit_terminal_emulator_resize(&emulator, 80, 24)) goto cleanup;
    feed_text(&emulator, "\033[24;80H\033[?1049h");
    if (!tedit_terminal_emulator_resize(&emulator, 40, 10)) goto cleanup;
    feed_text(&emulator, "\033[?1049l");
    if (emulator.alternate_screen || !cursor_at(&emulator, 39, 9)) goto cleanup;
    feed_text(&emulator, "Z");
    if (!cell_is(&emulator, 39, 9, 'Z')) goto cleanup;
    /* A grown-then-shrunk scroll region must not exceed the new grid either. */
    if (!tedit_terminal_emulator_resize(&emulator, 80, 24)) goto cleanup;
    feed_text(&emulator, "\033[2;24r");
    if (!tedit_terminal_emulator_resize(&emulator, 40, 10) || emulator.scroll_bottom != 9) goto cleanup;
    feed_text(&emulator, "\033[10;1H\n\n\033[1L\033[1M");
    ok = true;
cleanup:
    tedit_terminal_emulator_destroy(&emulator);
    return ok;
}

/* Escape-sequence parser recovery: CAN/SUB, ESC restarts, string termination, private markers. */
static bool test_parser_recovery(void) {
    TeditTerminalEmulator emulator;
    bool ok = false;
    if (!tedit_terminal_emulator_init(&emulator, 20, 5)) return false;
    /* An unterminated OSC ended by a new escape must not swallow later output. */
    feed_text(&emulator, "abc\033]0;title\033[2J\033[1;1Hok");
    if (!cell_is(&emulator, 0, 0, 'o') || !cell_is(&emulator, 1, 0, 'k') ||
        !cell_is(&emulator, 2, 0, ' ')) goto cleanup;
    feed_text(&emulator, "\033P1$r\033\\DC");
    if (!cell_is(&emulator, 2, 0, 'D') || !cell_is(&emulator, 3, 0, 'C')) goto cleanup;
    feed_text(&emulator, "\033]0;x\x18" "E");
    if (!cell_is(&emulator, 4, 0, 'E')) goto cleanup;
    /* CAN and SUB abort a CSI sequence; ESC inside CSI starts a new sequence. */
    feed_text(&emulator, "\033[2;3\x18" "H");
    if (!cell_is(&emulator, 5, 0, 'H')) goto cleanup;
    feed_text(&emulator, "\033[5\x1a" "J");
    if (!cell_is(&emulator, 6, 0, 'J')) goto cleanup;
    feed_text(&emulator, "\033[12\033[3;1HW");
    if (!cell_is(&emulator, 0, 2, 'W')) goto cleanup;
    /* Private markers other than '?' and intermediate bytes must not run the plain sequence. */
    feed_text(&emulator, "\033[>4h\033[=1h\033[<4h\033[4$h");
    if (emulator.insert_mode) goto cleanup;
    feed_text(&emulator, "\033[>0m\033[>1;2m");
    if (emulator.attributes != TEDIT_VT_ATTR_NONE) goto cleanup;
    feed_text(&emulator, "\033[?5;5r\033[?1;1H\033[0 @");
    if (emulator.scroll_top != 0 || emulator.scroll_bottom != 4 || !cell_is(&emulator, 0, 2, 'W')) goto cleanup;
    feed_text(&emulator, "\033[4h");
    if (!emulator.insert_mode) goto cleanup;
    feed_text(&emulator, "\033[4l\033[1;3?H\033[1:2H");
    if (!cursor_at(&emulator, 1, 2)) goto cleanup;
    /* Character-set designations are consumed completely. */
    feed_text(&emulator, "\033(B\033)0\033#8Y");
    if (!cell_is(&emulator, 1, 2, 'Y') || !cell_is(&emulator, 2, 2, ' ')) goto cleanup;
    ok = true;
cleanup:
    tedit_terminal_emulator_destroy(&emulator);
    return ok;
}

bool test_terminal_emulator(void) {
    TeditTerminalEmulator emulator;
    static const uint8_t cursor_and_style[] = "abc\033[2D\033[31;48;5;42mZ";
    static const uint8_t utf8[] = { 0xc5U, 0x9fU };
    static const uint8_t alternate_enter[] = "\033[?1049hA";
    static const uint8_t alternate_leave[] = "\033[?1049l";
    static const uint8_t modes[] = "\033[?1h\033[?2004h";
    static const uint8_t osc[] = "\033]0;untrusted title\aQ";
    const TeditVtCell *cell;
    if (!tedit_terminal_emulator_init(&emulator, 12, 4)) return false;
    tedit_terminal_emulator_feed(&emulator, cursor_and_style, sizeof(cursor_and_style) - 1U);
    cell = tedit_terminal_emulator_cell(&emulator, 1, 0);
    if (!cell_is(&emulator, 0, 0, 'a') || !cell_is(&emulator, 1, 0, 'Z') || cell == NULL ||
        cell->foreground != (TEDIT_VT_COLOR_INDEXED_FLAG | 1U) ||
        cell->background != (TEDIT_VT_COLOR_INDEXED_FLAG | 42U)) {
        tedit_terminal_emulator_destroy(&emulator); return false;
    }
    tedit_terminal_emulator_feed(&emulator, utf8, sizeof(utf8));
    if (!cell_is(&emulator, 2, 0, 0x015fU)) { tedit_terminal_emulator_destroy(&emulator); return false; }
    tedit_terminal_emulator_feed(&emulator, alternate_enter, sizeof(alternate_enter) - 1U);
    if (!emulator.alternate_screen || !cell_is(&emulator, 0, 0, 'A')) {
        tedit_terminal_emulator_destroy(&emulator); return false;
    }
    tedit_terminal_emulator_feed(&emulator, alternate_leave, sizeof(alternate_leave) - 1U);
    if (emulator.alternate_screen || !cell_is(&emulator, 0, 0, 'a')) {
        tedit_terminal_emulator_destroy(&emulator); return false;
    }
    tedit_terminal_emulator_feed(&emulator, modes, sizeof(modes) - 1U);
    if (!emulator.application_cursor_keys || !emulator.bracketed_paste) {
        tedit_terminal_emulator_destroy(&emulator); return false;
    }
    tedit_terminal_emulator_feed(&emulator, osc, sizeof(osc) - 1U);
    if (!cell_is(&emulator, 3, 0, 'Q')) { tedit_terminal_emulator_destroy(&emulator); return false; }
    if (!tedit_terminal_emulator_resize(&emulator, 16, 5) || !cell_is(&emulator, 0, 0, 'a') ||
        !tedit_terminal_emulator_take_dirty(&emulator) || tedit_terminal_emulator_take_dirty(&emulator)) {
        tedit_terminal_emulator_destroy(&emulator); return false;
    }
    tedit_terminal_emulator_destroy(&emulator);
    return test_scrollback() && test_cursor_bounds() && test_saved_cursor_resize() &&
           test_parser_recovery();
}
