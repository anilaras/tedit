#ifndef TUICON_EDITOR_H
#define TUICON_EDITOR_H

#include "tuicon/document.h"
#include "tuicon/file.h"
#include "tuicon/lint.h"
#include "tuicon/syntax.h"
#include "tuicon/syntax_plugin.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

enum {
    TUICON_EDITOR_STATUS_CAPACITY = 256,
    TUICON_EDITOR_SEARCH_CAPACITY = 256,
    TUICON_EDITOR_INPUT_CAPACITY = 4096,
    TUICON_EDITOR_GRAPHEME_CAPACITY = 64
};

typedef enum TuiconEditorKind {
    TUICON_EDITOR_TEXT,
    TUICON_EDITOR_HEX
} TuiconEditorKind;

typedef enum TuiconEditorMove {
    TUICON_EDITOR_MOVE_LEFT,
    TUICON_EDITOR_MOVE_RIGHT,
    TUICON_EDITOR_MOVE_UP,
    TUICON_EDITOR_MOVE_DOWN,
    TUICON_EDITOR_MOVE_HOME,
    TUICON_EDITOR_MOVE_END,
    TUICON_EDITOR_MOVE_PAGE_UP,
    TUICON_EDITOR_MOVE_PAGE_DOWN,
    TUICON_EDITOR_MOVE_WORD_LEFT,
    TUICON_EDITOR_MOVE_WORD_RIGHT,
    TUICON_EDITOR_MOVE_DOCUMENT_HOME,
    TUICON_EDITOR_MOVE_DOCUMENT_END
} TuiconEditorMove;

typedef enum TuiconEditorModal {
    TUICON_EDITOR_MODAL_NONE,
    TUICON_EDITOR_MODAL_OPEN,
    TUICON_EDITOR_MODAL_SAVE_AS,
    TUICON_EDITOR_MODAL_FIND,
    TUICON_EDITOR_MODAL_REPLACE,
    TUICON_EDITOR_MODAL_GOTO,
    TUICON_EDITOR_MODAL_ENCODING,
    TUICON_EDITOR_MODAL_CLOSE_DIRTY,
    TUICON_EDITOR_MODAL_FILE_CONFLICT,
    TUICON_EDITOR_MODAL_ENCODING_SAVE_ERROR,
    TUICON_EDITOR_MODAL_COMMAND_PALETTE,
    TUICON_EDITOR_MODAL_RENAME,
    TUICON_EDITOR_MODAL_SETTINGS,
    TUICON_EDITOR_MODAL_SYNTAX,
    TUICON_EDITOR_MODAL_PLUGIN_TRUST
} TuiconEditorModal;

typedef struct TuiconEditor {
    TuiconDocument document;
    TuiconFileInfo file;
    TuiconFileInfo pending_file;
    TuiconEditorKind kind;
    size_t cursor;
    size_t anchor;
    size_t preferred_column;
    size_t scroll_line;
    size_t scroll_column;
    size_t scroll_wrap_row;
    size_t page_rows;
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
    TuiconEditorModal modal;
    char input[TUICON_EDITOR_INPUT_CAPACITY];
    size_t input_length;
    size_t input_cursor;
    unsigned modal_field;
    char search[TUICON_EDITOR_SEARCH_CAPACITY];
    size_t search_length;
    char replacement[TUICON_EDITOR_SEARCH_CAPACITY];
    size_t replacement_length;
    bool search_case_sensitive;
    bool search_whole_word;
    bool search_is_binary;
    uint8_t pending_utf8[4];
    uint8_t pending_input[4];
    size_t pending_input_length;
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
    char pending_path[TUICON_FILE_PATH_CAPACITY];
    char pending_encoding[TUICON_FILE_ENCODING_CAPACITY];
    TuiconSyntaxDefinition syntax;
    const TuiconSyntaxPlugin *syntax_plugin;
    TuiconSyntaxState *syntax_states;
    size_t syntax_state_count;
    size_t syntax_state_capacity;
    size_t syntax_valid_lines;
    uint64_t syntax_document_state;
    uint8_t *syntax_line_buffer;
    size_t syntax_line_capacity;
    TuiconSyntaxSpan syntax_spans[TUICON_SYNTAX_MAX_SPANS];
    size_t syntax_span_count;
    size_t *folded_lines;
    size_t folded_line_count;
    size_t folded_line_capacity;
    bool syntax_enabled;
    TuiconLintJob lint;
    uint64_t bracket_document_state;
    size_t bracket_cursor;
    size_t bracket_at;
    size_t bracket_match;
    bool bracket_cache_valid;
    bool bracket_found;
    char status[TUICON_EDITOR_STATUS_CAPACITY];
} TuiconEditor;

void tuicon_editor_init(TuiconEditor *editor, TuiconEditorKind kind);
void tuicon_editor_destroy(TuiconEditor *editor);
bool tuicon_editor_new_text(TuiconEditor *editor, const uint8_t *text, size_t length,
                            bool dirty);
TuiconFileResult tuicon_editor_open(TuiconEditor *editor, const char *path,
                                    const char *encoding, char *error, size_t error_capacity);
TuiconFileResult tuicon_editor_save(TuiconEditor *editor, bool overwrite_conflict,
                                    char *error, size_t error_capacity);
void tuicon_editor_set_status(TuiconEditor *editor, const char *status);

bool tuicon_editor_has_selection(const TuiconEditor *editor);
void tuicon_editor_selection_range(const TuiconEditor *editor, size_t *start, size_t *end);
void tuicon_editor_clear_selection(TuiconEditor *editor);
void tuicon_editor_select_all(TuiconEditor *editor);
bool tuicon_editor_copy_selection(const TuiconEditor *editor, uint8_t **data, size_t *length);
bool tuicon_editor_delete_selection(TuiconEditor *editor);
size_t tuicon_editor_selection_graphemes(TuiconEditor *editor);

bool tuicon_editor_insert(TuiconEditor *editor, const uint8_t *data, size_t length);
bool tuicon_editor_input_byte(TuiconEditor *editor, uint8_t byte);
bool tuicon_editor_newline(TuiconEditor *editor);
bool tuicon_editor_backspace(TuiconEditor *editor);
bool tuicon_editor_delete_forward(TuiconEditor *editor);
bool tuicon_editor_tab(TuiconEditor *editor, bool reverse);
void tuicon_editor_move(TuiconEditor *editor, TuiconEditorMove movement, bool extend_selection);
bool tuicon_editor_undo(TuiconEditor *editor);
bool tuicon_editor_redo(TuiconEditor *editor);

bool tuicon_editor_find_next(TuiconEditor *editor, bool backwards);
bool tuicon_editor_replace_current(TuiconEditor *editor);
size_t tuicon_editor_replace_all(TuiconEditor *editor);
bool tuicon_editor_goto_line(TuiconEditor *editor, size_t one_based_line);
size_t tuicon_editor_line_visual_column(const TuiconEditor *editor, size_t line, size_t offset);
size_t tuicon_editor_offset_for_column(const TuiconEditor *editor, size_t line, size_t wanted);
void tuicon_editor_select_word_at(TuiconEditor *editor, size_t offset);
void tuicon_editor_select_line_at(TuiconEditor *editor, size_t line);
bool tuicon_editor_matching_bracket(TuiconEditor *editor, size_t *at,
                                    size_t *match);

bool tuicon_editor_hex_input(TuiconEditor *editor, uint8_t character);
bool tuicon_editor_hex_toggle_column(TuiconEditor *editor);

/* A fold begins on a line containing an opening brace and ends at its matching
 * closing brace. Fold state is intentionally local to the current document. */
bool tuicon_editor_fold_range(const TuiconEditor *editor, size_t line,
                              size_t *end_line);
bool tuicon_editor_line_is_folded(const TuiconEditor *editor, size_t line);
bool tuicon_editor_line_is_hidden(const TuiconEditor *editor, size_t line);
size_t tuicon_editor_next_visible_line(const TuiconEditor *editor, size_t line);
size_t tuicon_editor_previous_visible_line(const TuiconEditor *editor,
                                           size_t line);
bool tuicon_editor_toggle_fold(TuiconEditor *editor, size_t line);
void tuicon_editor_clear_folds(TuiconEditor *editor);

#endif
