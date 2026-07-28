#include "tuicon/editor.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

bool test_editor(void);

static bool editor_equals(const TuiconEditor *editor, const uint8_t *data, size_t length) {
    uint8_t copy[256];
    return length <= sizeof(copy) && editor->document.length == length &&
           tuicon_document_copy(&editor->document, 0U, copy, length) == length &&
           memcmp(copy, data, length) == 0;
}

static bool test_text_editor(void) {
    TuiconEditor editor;
    uint8_t *copy = NULL;
    size_t length = 0U;
    static const uint8_t initial[] = "if (ready) {\r\n    run();\r\n}\r\n";
    tuicon_editor_init(&editor, TUICON_EDITOR_TEXT);
    if (!tuicon_editor_new_text(&editor, initial, sizeof(initial) - 1U, false)) goto fail;
    editor.cursor = 12U;
    if (!tuicon_editor_newline(&editor) ||
        tuicon_document_line_count(&editor.document) != 5U) goto fail;
    tuicon_editor_select_all(&editor);
    if (!tuicon_editor_copy_selection(&editor, &copy, &length) ||
        length != editor.document.length || !tuicon_editor_delete_selection(&editor) ||
        editor.document.length != 0U || !tuicon_editor_undo(&editor) ||
        editor.document.length != length) goto fail;
    free(copy); copy = NULL;
    memcpy(editor.search, "run", 3U); editor.search_length = 3U;
    if (!tuicon_editor_find_next(&editor, false) || !tuicon_editor_has_selection(&editor)) goto fail;
    memcpy(editor.replacement, "step", 4U); editor.replacement_length = 4U;
    if (!tuicon_editor_replace_current(&editor)) goto fail;
    if (!tuicon_editor_goto_line(&editor, 2U)) goto fail;
    tuicon_editor_move(&editor, TUICON_EDITOR_MOVE_END, false);
    if (!tuicon_editor_tab(&editor, false) || !tuicon_document_is_dirty(&editor.document)) goto fail;
    {
        size_t at, match;
        editor.cursor = 3U;
        if (!tuicon_editor_matching_bracket(&editor, &at, &match) ||
            at != 3U || match <= at) goto fail;
    }
    {
        size_t before = editor.document.length;
        uint8_t first;
        tuicon_editor_select_all(&editor);
        if (!tuicon_editor_tab(&editor, false) ||
            editor.document.length <= before ||
            !tuicon_document_byte_at(&editor.document, 0U, &first) ||
            first != (uint8_t)' ' || !tuicon_editor_undo(&editor) ||
            editor.document.length != before) goto fail;
    }
    {
        static const uint8_t graphemes[] = {
            0x65U, 0xccU, 0x81U,
            0xf0U, 0x9fU, 0x91U, 0xa9U, 0xe2U, 0x80U, 0x8dU,
            0xf0U, 0x9fU, 0x92U, 0xbbU
        };
        if (!tuicon_editor_new_text(&editor, graphemes, sizeof(graphemes),
                                    false)) goto fail;
        tuicon_editor_select_all(&editor);
        if (tuicon_editor_selection_graphemes(&editor) != 2U ||
            tuicon_editor_selection_graphemes(&editor) != 2U) goto fail;
    }
    {
        static const uint8_t before[] = "one one";
        static const uint8_t after[] = "two two";
        if (!tuicon_editor_new_text(&editor, before, sizeof(before) - 1U,
                                    false)) goto fail;
        memcpy(editor.search, "one", 3U); editor.search_length = 3U;
        memcpy(editor.replacement, "two", 3U);
        editor.replacement_length = 3U;
        if (tuicon_editor_replace_all(&editor) != 2U ||
            !editor_equals(&editor, after, sizeof(after) - 1U) ||
            !tuicon_editor_undo(&editor) ||
            !editor_equals(&editor, before, sizeof(before) - 1U)) goto fail;
    }
    {
        static const uint8_t vertical[] =
            "123456\n"
            "x\n"
            "123456";
        if (!tuicon_editor_new_text(&editor, vertical,
                                    sizeof(vertical) - 1U, false)) goto fail;
        editor.cursor = 5U;
        tuicon_editor_move(&editor, TUICON_EDITOR_MOVE_DOWN, false);
        if (editor.cursor != 8U) goto fail;
        tuicon_editor_move(&editor, TUICON_EDITOR_MOVE_DOWN, false);
        if (editor.cursor != 14U) goto fail;
        editor.cursor = 3U;
        editor.preferred_column = SIZE_MAX;
        tuicon_editor_move(&editor, TUICON_EDITOR_MOVE_PAGE_DOWN, false);
        if (editor.cursor != 12U) goto fail;
    }
    {
        static const uint8_t folded[] =
            "outer {\n"
            "  hidden();\n"
            "}\n"
            "after();\n";
        size_t after_line;
        if (!tuicon_editor_new_text(&editor, folded, sizeof(folded) - 1U,
                                    false) ||
            !tuicon_editor_fold_range(&editor, 0U, &after_line) ||
            after_line != 2U || !tuicon_editor_toggle_fold(&editor, 0U) ||
            !tuicon_editor_line_is_folded(&editor, 0U) ||
            !tuicon_editor_line_is_hidden(&editor, 1U) ||
            tuicon_editor_next_visible_line(&editor, 0U) != 3U ||
            tuicon_editor_previous_visible_line(&editor, 3U) != 0U) goto fail;
        editor.cursor = tuicon_document_line_start(&editor.document, 0U);
        editor.preferred_column = SIZE_MAX;
        tuicon_editor_move(&editor, TUICON_EDITOR_MOVE_DOWN, false);
        if (editor.cursor != tuicon_document_line_start(&editor.document, 3U) ||
            !tuicon_editor_toggle_fold(&editor, 0U) ||
            tuicon_editor_line_is_hidden(&editor, 1U)) goto fail;
    }
    {
        static const uint8_t combined[] = {
            0x65U, 0xccU, 0x81U, ' ', 'e'
        };
        if (!tuicon_editor_new_text(&editor, combined,
                                    sizeof(combined), false)) goto fail;
        memcpy(editor.search, "e", 1U);
        editor.search_length = 1U;
        editor.cursor = 0U;
        if (!tuicon_editor_find_next(&editor, false) ||
            editor.anchor != 4U || editor.cursor != 5U) goto fail;
    }
    tuicon_editor_destroy(&editor);
    return true;
fail:
    free(copy); tuicon_editor_destroy(&editor); return false;
}

static bool test_hex_editor(void) {
    TuiconEditor editor;
    static const uint8_t initial[] = { 0x10U, 0x20U };
    static const uint8_t expected[] = { 0xabU, 0x10U, 0x20U };
    uint8_t rows[40];
    size_t index;
    tuicon_editor_init(&editor, TUICON_EDITOR_HEX);
    if (!tuicon_document_set(&editor.document, initial, sizeof(initial))) goto fail;
    editor.insert_mode = true;
    if (!tuicon_editor_hex_input(&editor, (uint8_t)'A') ||
        !tuicon_editor_hex_input(&editor, (uint8_t)'b') ||
        !editor_equals(&editor, expected, sizeof(expected))) goto fail;
    editor.cursor = 1U; editor.insert_mode = false; editor.hex_ascii_focus = true;
    if (!tuicon_editor_hex_input(&editor, (uint8_t)'Z')) goto fail;
    if (!tuicon_document_byte_at(&editor.document, 1U, &editor.pending_utf8[0]) ||
        editor.pending_utf8[0] != (uint8_t)'Z') goto fail;
    if (!tuicon_editor_undo(&editor) || !tuicon_editor_redo(&editor)) goto fail;
    for (index = 0U; index < sizeof(rows); index++) rows[index] = (uint8_t)index;
    if (!tuicon_document_set(&editor.document, rows, sizeof(rows))) goto fail;
    editor.cursor = 37U;
    editor.preferred_column = SIZE_MAX;
    tuicon_editor_move(&editor, TUICON_EDITOR_MOVE_UP, false);
    if (editor.cursor != 21U) goto fail;
    tuicon_editor_move(&editor, TUICON_EDITOR_MOVE_DOWN, false);
    if (editor.cursor != 37U) goto fail;
    editor.cursor = 31U;
    editor.preferred_column = SIZE_MAX;
    tuicon_editor_move(&editor, TUICON_EDITOR_MOVE_DOWN, false);
    if (editor.cursor != 40U) goto fail;
    tuicon_editor_destroy(&editor); return true;
fail:
    tuicon_editor_destroy(&editor); return false;
}

bool test_editor(void) {
    return test_text_editor() && test_hex_editor();
}
