#include "tedit/editor.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

bool test_editor(void);

static bool editor_equals(const TeditEditor *editor, const uint8_t *data, size_t length) {
    uint8_t copy[256];
    return length <= sizeof(copy) && editor->document.length == length &&
           tedit_document_copy(&editor->document, 0U, copy, length) == length &&
           memcmp(copy, data, length) == 0;
}

static bool test_text_editor(void) {
    TeditEditor editor;
    uint8_t *copy = NULL;
    size_t length = 0U;
    static const uint8_t initial[] = "if (ready) {\r\n    run();\r\n}\r\n";
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    if (!tedit_editor_new_text(&editor, initial, sizeof(initial) - 1U, false)) goto fail;
    editor.cursor = 12U;
    if (!tedit_editor_newline(&editor) ||
        tedit_document_line_count(&editor.document) != 5U) goto fail;
    tedit_editor_select_all(&editor);
    if (!tedit_editor_copy_selection(&editor, &copy, &length) ||
        length != editor.document.length || !tedit_editor_delete_selection(&editor) ||
        editor.document.length != 0U || !tedit_editor_undo(&editor) ||
        editor.document.length != length) goto fail;
    free(copy); copy = NULL;
    memcpy(editor.search, "run", 3U); editor.search_length = 3U;
    if (!tedit_editor_find_next(&editor, false) || !tedit_editor_has_selection(&editor)) goto fail;
    memcpy(editor.replacement, "step", 4U); editor.replacement_length = 4U;
    if (!tedit_editor_replace_current(&editor)) goto fail;
    if (!tedit_editor_goto_line(&editor, 2U)) goto fail;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_END, false);
    if (!tedit_editor_tab(&editor, false) || !tedit_document_is_dirty(&editor.document)) goto fail;
    {
        size_t at, match;
        editor.cursor = 3U;
        if (!tedit_editor_matching_bracket(&editor, &at, &match) ||
            at != 3U || match <= at) goto fail;
    }
    {
        size_t before = editor.document.length;
        uint8_t first;
        tedit_editor_select_all(&editor);
        if (!tedit_editor_tab(&editor, false) ||
            editor.document.length <= before ||
            !tedit_document_byte_at(&editor.document, 0U, &first) ||
            first != (uint8_t)' ' || !tedit_editor_undo(&editor) ||
            editor.document.length != before) goto fail;
    }
    {
        static const uint8_t graphemes[] = {
            0x65U, 0xccU, 0x81U,
            0xf0U, 0x9fU, 0x91U, 0xa9U, 0xe2U, 0x80U, 0x8dU,
            0xf0U, 0x9fU, 0x92U, 0xbbU
        };
        if (!tedit_editor_new_text(&editor, graphemes, sizeof(graphemes),
                                    false)) goto fail;
        tedit_editor_select_all(&editor);
        if (tedit_editor_selection_graphemes(&editor) != 2U ||
            tedit_editor_selection_graphemes(&editor) != 2U) goto fail;
    }
    {
        static const uint8_t before[] = "one one";
        static const uint8_t after[] = "two two";
        if (!tedit_editor_new_text(&editor, before, sizeof(before) - 1U,
                                    false)) goto fail;
        memcpy(editor.search, "one", 3U); editor.search_length = 3U;
        memcpy(editor.replacement, "two", 3U);
        editor.replacement_length = 3U;
        if (tedit_editor_replace_all(&editor) != 2U ||
            !editor_equals(&editor, after, sizeof(after) - 1U) ||
            !tedit_editor_undo(&editor) ||
            !editor_equals(&editor, before, sizeof(before) - 1U)) goto fail;
    }
    {
        static const uint8_t vertical[] =
            "123456\n"
            "x\n"
            "123456";
        if (!tedit_editor_new_text(&editor, vertical,
                                    sizeof(vertical) - 1U, false)) goto fail;
        editor.cursor = 5U;
        tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_DOWN, false);
        if (editor.cursor != 8U) goto fail;
        tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_DOWN, false);
        if (editor.cursor != 14U) goto fail;
        editor.cursor = 3U;
        editor.preferred_column = SIZE_MAX;
        tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_PAGE_DOWN, false);
        if (editor.cursor != 12U) goto fail;
    }
    {
        static const uint8_t folded[] =
            "outer {\n"
            "  hidden();\n"
            "}\n"
            "after();\n";
        size_t after_line;
        if (!tedit_editor_new_text(&editor, folded, sizeof(folded) - 1U,
                                    false) ||
            !tedit_editor_fold_range(&editor, 0U, &after_line) ||
            after_line != 2U || !tedit_editor_toggle_fold(&editor, 0U) ||
            !tedit_editor_line_is_folded(&editor, 0U) ||
            !tedit_editor_line_is_hidden(&editor, 1U) ||
            tedit_editor_next_visible_line(&editor, 0U) != 3U ||
            tedit_editor_previous_visible_line(&editor, 3U) != 0U) goto fail;
        editor.cursor = tedit_document_line_start(&editor.document, 0U);
        editor.preferred_column = SIZE_MAX;
        tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_DOWN, false);
        if (editor.cursor != tedit_document_line_start(&editor.document, 3U) ||
            !tedit_editor_toggle_fold(&editor, 0U) ||
            tedit_editor_line_is_hidden(&editor, 1U)) goto fail;
    }
    {
        static const uint8_t combined[] = {
            0x65U, 0xccU, 0x81U, ' ', 'e'
        };
        if (!tedit_editor_new_text(&editor, combined,
                                    sizeof(combined), false)) goto fail;
        memcpy(editor.search, "e", 1U);
        editor.search_length = 1U;
        editor.cursor = 0U;
        if (!tedit_editor_find_next(&editor, false) ||
            editor.anchor != 4U || editor.cursor != 5U) goto fail;
    }
    tedit_editor_destroy(&editor);
    return true;
fail:
    free(copy); tedit_editor_destroy(&editor); return false;
}

static bool test_hex_editor(void) {
    TeditEditor editor;
    static const uint8_t initial[] = { 0x10U, 0x20U };
    static const uint8_t expected[] = { 0xabU, 0x10U, 0x20U };
    uint8_t rows[40];
    size_t index;
    tedit_editor_init(&editor, TEDIT_EDITOR_HEX);
    if (!tedit_document_set(&editor.document, initial, sizeof(initial))) goto fail;
    editor.insert_mode = true;
    if (!tedit_editor_hex_input(&editor, (uint8_t)'A') ||
        !tedit_editor_hex_input(&editor, (uint8_t)'b') ||
        !editor_equals(&editor, expected, sizeof(expected))) goto fail;
    editor.cursor = 1U; editor.insert_mode = false; editor.hex_ascii_focus = true;
    if (!tedit_editor_hex_input(&editor, (uint8_t)'Z')) goto fail;
    if (!tedit_document_byte_at(&editor.document, 1U, &editor.pending_utf8[0]) ||
        editor.pending_utf8[0] != (uint8_t)'Z') goto fail;
    if (!tedit_editor_undo(&editor) || !tedit_editor_redo(&editor)) goto fail;
    for (index = 0U; index < sizeof(rows); index++) rows[index] = (uint8_t)index;
    if (!tedit_document_set(&editor.document, rows, sizeof(rows))) goto fail;
    editor.cursor = 37U;
    editor.preferred_column = SIZE_MAX;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_UP, false);
    if (editor.cursor != 21U) goto fail;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_DOWN, false);
    if (editor.cursor != 37U) goto fail;
    editor.cursor = 31U;
    editor.preferred_column = SIZE_MAX;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_DOWN, false);
    if (editor.cursor != 40U) goto fail;
    tedit_editor_destroy(&editor); return true;
fail:
    tedit_editor_destroy(&editor); return false;
}

#define EDITOR_TEXT(literal) (const uint8_t *)(literal), sizeof(literal) - 1U

static bool test_editor_undo_cursor(void) {
    TeditEditor editor;
    static const uint8_t hex_initial[] = { 0x11U, 0x22U };
    static const uint8_t hex_expected[] = { 0x50U, 0x11U, 0x22U };
    bool ok;
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    /* Undo used to leave the cursor inside the euro sign, so typing split it. */
    ok = tedit_editor_new_text(&editor, EDITOR_TEXT("\xe2\x82\xac"), false);
    editor.cursor = editor.anchor = 0U;
    ok = ok && tedit_editor_input_byte(&editor, 'a') &&
         tedit_editor_input_byte(&editor, 'b') && tedit_editor_undo(&editor) &&
         editor.cursor == 1U && tedit_editor_input_byte(&editor, 'x') &&
         editor_equals(&editor, EDITOR_TEXT("ax\xe2\x82\xac"));
    /* Undo restores deleted text and leaves the cursor after it; redo returns
     * to the deletion point. */
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("hello"), false);
    editor.anchor = 1U; editor.cursor = 4U; editor.selection_active = true;
    ok = ok && tedit_editor_delete_selection(&editor) && editor.cursor == 1U;
    editor.cursor = editor.anchor = 2U;
    ok = ok && tedit_editor_undo(&editor) && editor.cursor == 4U &&
         !tedit_editor_has_selection(&editor) &&
         editor_equals(&editor, EDITOR_TEXT("hello")) &&
         tedit_editor_redo(&editor) && editor.cursor == 1U &&
         editor_equals(&editor, EDITOR_TEXT("ho"));
    tedit_editor_destroy(&editor);
    if (!ok) return false;
    /* A half-typed HEX byte must not survive undo and edit the wrong byte. */
    tedit_editor_init(&editor, TEDIT_EDITOR_HEX);
    ok = tedit_document_set(&editor.document, hex_initial, sizeof(hex_initial)) &&
         tedit_editor_hex_input(&editor, 'A') && !editor.hex_high_nibble &&
         tedit_editor_undo(&editor) && editor.hex_high_nibble && editor.cursor == 0U &&
         tedit_editor_hex_input(&editor, '5') &&
         editor_equals(&editor, hex_expected, sizeof(hex_expected));
    tedit_editor_destroy(&editor);
    return ok;
}

static bool test_editor_find_regressions(void) {
    TeditEditor editor;
    static const size_t expected[] = { 16U, 8U, 0U, 16U };
    size_t index;
    bool ok;
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    /* A cursor inside a code point used to make the wrap-around loop endless. */
    ok = tedit_editor_new_text(&editor, EDITOR_TEXT("a\xe2\x82\xac"), false);
    editor.cursor = editor.anchor = 2U;
    memcpy(editor.search, "zz", 2U); editor.search_length = 2U;
    ok = ok && !tedit_editor_find_next(&editor, false) &&
         !tedit_editor_find_next(&editor, true);
    editor.cursor = editor.anchor = 2U; editor.selection_active = false;
    memcpy(editor.search, "a", 1U); editor.search_length = 1U;
    ok = ok && tedit_editor_find_next(&editor, false) && editor.anchor == 0U;
    /* Backward search walks through earlier matches and then wraps. */
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("foo bar foo bar foo"), false);
    memcpy(editor.search, "foo", 3U); editor.search_length = 3U;
    for (index = 0U; ok && index < sizeof(expected) / sizeof(expected[0]); index++) {
        ok = tedit_editor_find_next(&editor, true) && editor.anchor == expected[index] &&
             editor.cursor == expected[index] + 3U;
    }
    ok = ok && tedit_editor_find_next(&editor, false) && editor.anchor == 0U;
    tedit_editor_destroy(&editor);
    return ok;
}

static bool test_editor_typing_regressions(void) {
    TeditEditor editor;
    bool ok;
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    /* Overwrite mode inserts at the end of a line instead of joining lines. */
    ok = tedit_editor_new_text(&editor, EDITOR_TEXT("ab\ncd"), false);
    editor.insert_mode = false; editor.cursor = editor.anchor = 2U;
    ok = ok && tedit_editor_input_byte(&editor, 'X') &&
         editor_equals(&editor, EDITOR_TEXT("abX\ncd"));
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("ab\r\ncd"), false);
    editor.cursor = editor.anchor = 2U;
    ok = ok && tedit_editor_input_byte(&editor, 'X') &&
         editor_equals(&editor, EDITOR_TEXT("abX\r\ncd"));
    editor.cursor = editor.anchor = 0U;
    ok = ok && tedit_editor_input_byte(&editor, 'Z') &&
         editor_equals(&editor, EDITOR_TEXT("ZbX\r\ncd"));
    /* Enter in overwrite mode splits the line without replacing text. */
    editor.auto_indent = false;
    ok = ok && tedit_editor_newline(&editor) &&
         editor_equals(&editor, EDITOR_TEXT("Z\r\nbX\r\ncd"));
    editor.insert_mode = true; editor.auto_indent = true;
    /* Shift+Tab without a selection removes a leading tab like it does for a
     * selection, or at most one indentation width of spaces. */
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("\t\tfoo"), false) &&
         tedit_editor_tab(&editor, true) && editor_equals(&editor, EDITOR_TEXT("\tfoo")) &&
         editor.cursor == 4U;
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("      bar"), false) &&
         tedit_editor_tab(&editor, true) && editor_equals(&editor, EDITOR_TEXT("  bar"));
    /* A trailing ':' only indents in languages where it opens a block. */
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("Note:"), false) &&
         tedit_editor_newline(&editor) && editor_equals(&editor, EDITOR_TEXT("Note:\n"));
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("Note:"), false);
    tedit_syntax_builtin_markdown(&editor.syntax); editor.syntax_enabled = true;
    ok = ok && tedit_editor_newline(&editor) && editor_equals(&editor, EDITOR_TEXT("Note:\n"));
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("if ready:"), false);
    tedit_syntax_builtin_python(&editor.syntax); editor.syntax_enabled = true;
    ok = ok && tedit_editor_newline(&editor) &&
         editor_equals(&editor, EDITOR_TEXT("if ready:\n    "));
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("int main(void) {"), false) &&
         tedit_editor_newline(&editor) &&
         editor_equals(&editor, EDITOR_TEXT("int main(void) {\n    "));
    tedit_editor_destroy(&editor);
    return ok;
}

static bool test_editor_paste_line_endings(void) {
    TeditEditor editor;
    static const char pasted[] = "one\r\ntwo\nthree\r";
    size_t index;
    bool ok;
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    ok = tedit_editor_new_text(&editor, EDITOR_TEXT("a\nb"), false);
    editor.cursor = editor.anchor = 1U;
    ok = ok && tedit_editor_paste(&editor, EDITOR_TEXT("-x\r\ny\r-")) &&
         editor_equals(&editor, EDITOR_TEXT("a-x\ny\n-\nb"));
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("a\r\nb"), false);
    editor.cursor = editor.anchor = 1U;
    ok = ok && tedit_editor_paste(&editor, EDITOR_TEXT("|x\ny|")) &&
         editor_equals(&editor, EDITOR_TEXT("a|x\r\ny|\r\nb"));
    /* Bracketed paste delivers bytes one at a time; CRLF must still become a
     * single document line ending. */
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("z\n"), false);
    editor.cursor = editor.anchor = 0U;
    for (index = 0U; ok && index < sizeof(pasted) - 1U; index++) {
        ok = tedit_editor_paste_byte(&editor, (uint8_t)pasted[index]);
    }
    ok = ok && editor_equals(&editor, EDITOR_TEXT("one\ntwo\nthree\nz\n"));
    tedit_editor_destroy(&editor);
    if (!ok) return false;
    /* HEX documents keep pasted bytes exactly. */
    tedit_editor_init(&editor, TEDIT_EDITOR_HEX);
    ok = tedit_document_set(&editor.document, (const uint8_t *)"\n", 1U);
    editor.cursor = editor.anchor = 0U;
    ok = ok && tedit_editor_paste(&editor, EDITOR_TEXT("\r\n")) &&
         editor_equals(&editor, EDITOR_TEXT("\r\n\n"));
    tedit_editor_destroy(&editor);
    return ok;
}

static bool test_editor_search_prompt(void) {
    TeditEditor editor;
    char prompt[64];
    bool ok;
    tedit_editor_init(&editor, TEDIT_EDITOR_HEX);
    memcpy(editor.search, "\x00\xff\x41", 3U); editor.search_length = 3U;
    editor.search_is_binary = true;
    tedit_editor_search_prompt(&editor, prompt, sizeof(prompt));
    ok = strcmp(prompt, "hex:00 FF 41") == 0;
    tedit_editor_search_prompt(&editor, prompt, 9U);
    ok = ok && strcmp(prompt, "hex:00") == 0;
    editor.search_is_binary = false;
    memcpy(editor.search, "abc", 4U); editor.search_length = 3U;
    tedit_editor_search_prompt(&editor, prompt, sizeof(prompt));
    ok = ok && strcmp(prompt, "abc") == 0;
    tedit_editor_destroy(&editor);
    return ok;
}

/* With wrapping on, vertical movement follows displayed rows. */
static bool test_editor_wrapped_movement(void) {
    TeditEditor editor;
    bool ok;
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    ok = tedit_editor_new_text(&editor, EDITOR_TEXT("0123456789abcdefghij\nxy"), false);
    editor.wrap_text = true; editor.wrap_columns = 10U; editor.page_rows = 2U;
    editor.cursor = editor.anchor = 3U;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_DOWN, false);
    ok = ok && editor.cursor == 13U;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_DOWN, false);
    ok = ok && editor.cursor == 23U;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_UP, false);
    ok = ok && editor.cursor == 13U;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_UP, false);
    ok = ok && editor.cursor == 3U;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_PAGE_DOWN, false);
    ok = ok && editor.cursor == 23U;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_PAGE_UP, false);
    ok = ok && editor.cursor == 3U;
    /* The target stays on its row: the wide character starts row 1, so a
     * column past the end of row 0 lands on its last character. */
    ok = ok && tedit_editor_new_text(&editor, EDITOR_TEXT("abcd\xe4\xbd\xa0" "ef\nwxyz"), false);
    editor.wrap_columns = 5U;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_UP, false);
    ok = ok && editor.cursor == 9U;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_UP, false);
    ok = ok && editor.cursor == 3U;
    /* Without a known view width movement stays logical. */
    editor.wrap_columns = 0U; editor.preferred_column = SIZE_MAX;
    tedit_editor_move(&editor, TEDIT_EDITOR_MOVE_DOWN, false);
    ok = ok && editor.cursor == 13U;
    tedit_editor_destroy(&editor);
    return ok;
}

/*
 * Brace folds: the opening brace must be on the line and its match within
 * TEDIT_EDITOR_FOLD_SCAN_BYTES, so a line never makes a frame scan the file.
 */
static bool test_editor_fold_bounds(void) {
    enum { FILLER = TEDIT_EDITOR_FOLD_SCAN_BYTES + 4096 };
    static const uint8_t head[] = "near {\n x\n}\nfar {\n";
    TeditEditor editor;
    uint8_t *text = malloc(sizeof(head) - 1U + FILLER + 2U);
    size_t length = 0U, index, end_line = 0U;
    bool ok = text != NULL;
    tedit_editor_init(&editor, TEDIT_EDITOR_TEXT);
    if (ok) {
        memcpy(text, head, sizeof(head) - 1U); length = sizeof(head) - 1U;
        for (index = 0U; index < FILLER; index += 2U) { text[length++] = 'y'; text[length++] = '\n'; }
        text[length++] = '}'; text[length++] = '\n';
    }
    ok = ok && tedit_editor_new_text(&editor, text, length, false) &&
         tedit_editor_fold_range(&editor, 0U, &end_line) && end_line == 2U &&
         !tedit_editor_fold_range(&editor, 1U, &end_line) && end_line == 1U &&
         !tedit_editor_fold_range(&editor, 3U, &end_line) &&
         !tedit_editor_fold_range(&editor, 4U, &end_line);
    tedit_editor_destroy(&editor);
    free(text);
    return ok;
}

bool test_editor(void) {
    return test_text_editor() && test_hex_editor() && test_editor_undo_cursor() &&
           test_editor_find_regressions() && test_editor_typing_regressions() &&
           test_editor_paste_line_endings() && test_editor_search_prompt() &&
           test_editor_wrapped_movement() && test_editor_fold_bounds();
}
