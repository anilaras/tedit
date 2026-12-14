#ifndef TEDIT_EDITOR_H
#define TEDIT_EDITOR_H

#include "tedit/document.h"
#include "tedit/file.h"
#include "tedit/lint.h"
#include "tedit/syntax.h"
#include "tedit/syntax_plugin.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

enum {
    TEDIT_EDITOR_STATUS_CAPACITY = 256,
    TEDIT_EDITOR_SEARCH_CAPACITY = 256,
    TEDIT_EDITOR_INPUT_CAPACITY = 4096,
    TEDIT_EDITOR_GRAPHEME_CAPACITY = 64,
    TEDIT_EDITOR_PLACEHOLDER_CAPACITY = 8,
    TEDIT_EDITOR_SYNTAX_CHECKPOINT_LINES = 64,
    /* Brace folds are offered when the closing brace lies within this many
     * bytes of the opening line, which bounds the per-line scan. */
    TEDIT_EDITOR_FOLD_SCAN_BYTES = 1024 * 1024
};

typedef enum TeditEditorKind {
    TEDIT_EDITOR_TEXT,
    TEDIT_EDITOR_HEX
} TeditEditorKind;

typedef enum TeditEditorMove {
    TEDIT_EDITOR_MOVE_LEFT,
    TEDIT_EDITOR_MOVE_RIGHT,
    TEDIT_EDITOR_MOVE_UP,
    TEDIT_EDITOR_MOVE_DOWN,
    TEDIT_EDITOR_MOVE_HOME,
    TEDIT_EDITOR_MOVE_END,
    TEDIT_EDITOR_MOVE_PAGE_UP,
    TEDIT_EDITOR_MOVE_PAGE_DOWN,
    TEDIT_EDITOR_MOVE_WORD_LEFT,
    TEDIT_EDITOR_MOVE_WORD_RIGHT,
    TEDIT_EDITOR_MOVE_DOCUMENT_HOME,
    TEDIT_EDITOR_MOVE_DOCUMENT_END
} TeditEditorMove;

typedef enum TeditEditorModal {
    TEDIT_EDITOR_MODAL_NONE,
    TEDIT_EDITOR_MODAL_OPEN,
    TEDIT_EDITOR_MODAL_SAVE_AS,
    TEDIT_EDITOR_MODAL_FIND,
    TEDIT_EDITOR_MODAL_REPLACE,
    TEDIT_EDITOR_MODAL_GOTO,
    TEDIT_EDITOR_MODAL_ENCODING,
    TEDIT_EDITOR_MODAL_CLOSE_DIRTY,
    TEDIT_EDITOR_MODAL_FILE_CONFLICT,
    TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR,
    TEDIT_EDITOR_MODAL_COMMAND_PALETTE,
    TEDIT_EDITOR_MODAL_RENAME,
    TEDIT_EDITOR_MODAL_SETTINGS,
    TEDIT_EDITOR_MODAL_SYNTAX,
    TEDIT_EDITOR_MODAL_PLUGIN_TRUST
} TeditEditorModal;

typedef struct TeditEditor {
    TeditDocument document;
    TeditFileInfo file;
    TeditFileInfo pending_file;
    TeditEditorKind kind;
    size_t cursor;
    size_t anchor;
    size_t preferred_column;
    size_t scroll_line;
    size_t scroll_column;
    size_t scroll_wrap_row;
    size_t page_rows;
    /* Text columns of the wrapped view, set when it is drawn; 0 = unknown. */
    size_t wrap_columns;
    unsigned tab_width;
    bool selection_active;
    bool selection_metric_valid;
    uint64_t selection_metric_state;
    size_t selection_metric_start;
    size_t selection_metric_end;
    size_t selection_metric_graphemes;
    bool line_numbers;
    bool insert_mode;
    bool auto_indent;
    bool wrap_text;
    bool folding_enabled;
    bool hex_ascii_focus;
    bool hex_high_nibble;
    bool viewport_detached;
    bool mouse_selecting;
    bool close_after_save;
    bool has_pending_file;
    TeditEditorModal modal;
    char input[TEDIT_EDITOR_INPUT_CAPACITY];
    size_t input_length;
    size_t input_cursor;
    unsigned modal_field;
    char search[TEDIT_EDITOR_SEARCH_CAPACITY];
    size_t search_length;
    char replacement[TEDIT_EDITOR_SEARCH_CAPACITY];
    size_t replacement_length;
    bool search_case_sensitive;
    bool search_whole_word;
    bool search_is_binary;
    uint8_t pending_utf8[4];
    uint8_t pending_input[4];
    size_t pending_input_length;
    bool pending_input_paste;
    bool paste_pending_cr;
    size_t pending_utf8_length;
    size_t pending_utf8_expected;
    size_t pending_target;
    size_t pending_target_end;
    size_t pending_fold_line;
    bool pending_extend_selection;
    unsigned pending_mouse_selection;
    struct timespec last_click_time;
    int last_click_x;
    int last_click_y;
    unsigned click_count;
    char pending_path[TEDIT_FILE_PATH_CAPACITY];
    char pending_encoding[TEDIT_FILE_ENCODING_CAPACITY];
    TeditSyntaxDefinition syntax;
    const TeditSyntaxPlugin *syntax_plugin;
    /* Lexer state at the start of every TEDIT_EDITOR_SYNTAX_CHECKPOINT_LINES-th
     * line; syntax_valid_lines counts the valid checkpoints.  The cursor keeps
     * the state at the start of the last highlighted line, so consecutive
     * lines are lexed once. */
    TeditSyntaxState *syntax_states;
    size_t syntax_state_count;
    size_t syntax_state_capacity;
    size_t syntax_valid_lines;
    uint64_t syntax_document_state;
    size_t syntax_cursor_line;
    TeditSyntaxState syntax_cursor_state;
    uint8_t *syntax_line_buffer;
    size_t syntax_line_capacity;
    TeditSyntaxSpan syntax_spans[TEDIT_SYNTAX_MAX_SPANS];
    size_t syntax_span_count;
    size_t *folded_lines;
    size_t folded_line_count;
    size_t folded_line_capacity;
    bool syntax_enabled;
    TeditLintJob lint;
    uint64_t bracket_document_state;
    size_t bracket_cursor;
    size_t bracket_at;
    size_t bracket_match;
    bool bracket_cache_valid;
    bool bracket_found;
    char status[TEDIT_EDITOR_STATUS_CAPACITY];
} TeditEditor;

void tedit_editor_init(TeditEditor *editor, TeditEditorKind kind);
void tedit_editor_destroy(TeditEditor *editor);
bool tedit_editor_new_text(TeditEditor *editor, const uint8_t *text, size_t length,
                            bool dirty);
TeditFileResult tedit_editor_open(TeditEditor *editor, const char *path,
                                    const char *encoding, char *error, size_t error_capacity);
TeditFileResult tedit_editor_save(TeditEditor *editor, bool overwrite_conflict,
                                    char *error, size_t error_capacity);
void tedit_editor_set_status(TeditEditor *editor, const char *status);

bool tedit_editor_has_selection(const TeditEditor *editor);
void tedit_editor_selection_range(const TeditEditor *editor, size_t *start, size_t *end);
void tedit_editor_clear_selection(TeditEditor *editor);
void tedit_editor_select_all(TeditEditor *editor);
bool tedit_editor_copy_selection(const TeditEditor *editor, uint8_t **data, size_t *length);
bool tedit_editor_delete_selection(TeditEditor *editor);
size_t tedit_editor_selection_graphemes(TeditEditor *editor);

bool tedit_editor_insert(TeditEditor *editor, const uint8_t *data, size_t length);
/* Inserts pasted text; in text mode its line endings follow the document. */
bool tedit_editor_paste(TeditEditor *editor, const uint8_t *data, size_t length);
/* One byte of a bracketed paste, with the same line-ending rule. */
bool tedit_editor_paste_byte(TeditEditor *editor, uint8_t byte);
bool tedit_editor_input_byte(TeditEditor *editor, uint8_t byte);
bool tedit_editor_newline(TeditEditor *editor);
bool tedit_editor_backspace(TeditEditor *editor);
bool tedit_editor_delete_forward(TeditEditor *editor);
bool tedit_editor_tab(TeditEditor *editor, bool reverse);
void tedit_editor_move(TeditEditor *editor, TeditEditorMove movement, bool extend_selection);
bool tedit_editor_undo(TeditEditor *editor);
bool tedit_editor_redo(TeditEditor *editor);

bool tedit_editor_find_next(TeditEditor *editor, bool backwards);
/* Writes the Find prompt text that reproduces the current query: the literal
 * text, or "hex:" followed by the bytes of a binary search. */
void tedit_editor_search_prompt(const TeditEditor *editor, char *output, size_t capacity);
bool tedit_editor_replace_current(TeditEditor *editor);
size_t tedit_editor_replace_all(TeditEditor *editor);
bool tedit_editor_goto_line(TeditEditor *editor, size_t one_based_line);
size_t tedit_editor_line_visual_column(const TeditEditor *editor, size_t line, size_t offset);
size_t tedit_editor_offset_for_column(const TeditEditor *editor, size_t line, size_t wanted);

/*
 * File text never reaches the terminal raw.  C0 controls and DEL are shown in
 * caret notation (^[ for ESC, ^? for DEL); C1 controls (U+0080-U+009F) and
 * invalid bytes as <9b>-style hex.  Returns the placeholder width, or 0 when
 * the grapheme is displayable text.  Tab is handled separately.
 */
size_t tedit_editor_control_placeholder(const uint8_t *grapheme, size_t length,
                                         char placeholder[TEDIT_EDITOR_PLACEHOLDER_CAPACITY]);
/* Display columns of one grapheme that starts at display column visual. */
size_t tedit_editor_grapheme_columns(const TeditEditor *editor, const uint8_t *grapheme,
                                      size_t length, size_t visual);
/* Reads the grapheme at position (not past end) and its display columns. */
bool tedit_editor_grapheme_at(const TeditEditor *editor, size_t position, size_t end,
                               size_t visual, uint8_t buffer[TEDIT_EDITOR_GRAPHEME_CAPACITY],
                               size_t *length, size_t *columns);
/* Wrapped layout of one logical line on rows that are columns wide. */
size_t tedit_editor_wrap_rows(const TeditEditor *editor, size_t line, size_t columns);
void tedit_editor_wrap_row_start(const TeditEditor *editor, size_t line, size_t columns,
                                  size_t row, size_t *position, size_t *visual);
size_t tedit_editor_wrap_row_of(const TeditEditor *editor, size_t line, size_t offset,
                                 size_t columns);
void tedit_editor_select_word_at(TeditEditor *editor, size_t offset);
void tedit_editor_select_line_at(TeditEditor *editor, size_t line);
bool tedit_editor_matching_bracket(TeditEditor *editor, size_t *at,
                                    size_t *match);

bool tedit_editor_hex_input(TeditEditor *editor, uint8_t character);
bool tedit_editor_hex_toggle_column(TeditEditor *editor);

/* A fold begins on a line containing an opening brace and ends at its matching
 * closing brace. Fold state is intentionally local to the current document. */
bool tedit_editor_fold_range(const TeditEditor *editor, size_t line,
                              size_t *end_line);
bool tedit_editor_line_is_folded(const TeditEditor *editor, size_t line);
bool tedit_editor_line_is_hidden(const TeditEditor *editor, size_t line);
size_t tedit_editor_next_visible_line(const TeditEditor *editor, size_t line);
size_t tedit_editor_previous_visible_line(const TeditEditor *editor,
                                           size_t line);
bool tedit_editor_toggle_fold(TeditEditor *editor, size_t line);
void tedit_editor_clear_folds(TeditEditor *editor);

#endif
