#ifndef TUICON_FILE_BROWSER_H
#define TUICON_FILE_BROWSER_H

#include "tuicon/action.h"
#include "tuicon/file.h"
#include "tuicon/input.h"
#include "tuicon/renderer.h"
#include "tuicon/terminal.h"
#include "tuicon/ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include <time.h>

enum {
    TUICON_FILE_BROWSER_MAX_ENTRIES = 4096,
    TUICON_FILE_BROWSER_MAX_NAME_BYTES = 4 * 1024 * 1024,
    TUICON_FILE_BROWSER_STATUS_CAPACITY = 256
};

typedef enum TuiconFileBrowserMode {
    TUICON_FILE_BROWSER_OPEN,
    TUICON_FILE_BROWSER_SAVE_AS
} TuiconFileBrowserMode;

typedef enum TuiconFileBrowserPurpose {
    TUICON_FILE_BROWSER_OPEN_DOCUMENT,
    TUICON_FILE_BROWSER_SAVE_DOCUMENT,
    TUICON_FILE_BROWSER_SYNTAX_DEFINITION,
    TUICON_FILE_BROWSER_SYNTAX_PLUGIN
} TuiconFileBrowserPurpose;

typedef enum TuiconFileBrowserEntryKind {
    TUICON_FILE_BROWSER_DIRECTORY,
    TUICON_FILE_BROWSER_REGULAR_FILE,
    TUICON_FILE_BROWSER_OTHER
} TuiconFileBrowserEntryKind;

typedef enum TuiconFileBrowserFocus {
    TUICON_FILE_BROWSER_FOCUS_LIST,
    TUICON_FILE_BROWSER_FOCUS_NAME
} TuiconFileBrowserFocus;

typedef enum TuiconFileBrowserResult {
    TUICON_FILE_BROWSER_RESULT_NONE,
    TUICON_FILE_BROWSER_RESULT_NAVIGATED,
    TUICON_FILE_BROWSER_RESULT_SELECTED,
    TUICON_FILE_BROWSER_RESULT_ERROR
} TuiconFileBrowserResult;

typedef struct TuiconFileBrowserEntry {
    char *name;
    size_t name_length;
    int64_t size;
    TuiconFileBrowserEntryKind kind;
    bool is_symlink;
} TuiconFileBrowserEntry;

typedef struct TuiconFileBrowserLayout {
    TuiconRect modal;
    TuiconRect list;
    TuiconRect filename;
    TuiconRect parent_button;
    TuiconRect hidden_button;
    TuiconRect accept_button;
    TuiconRect cancel_button;
} TuiconFileBrowserLayout;

typedef struct TuiconFileBrowser {
    TuiconFileBrowserEntry *entries;
    size_t entry_count;
    size_t selected;
    size_t scroll;
    size_t visible_rows;
    char directory[TUICON_FILE_PATH_CAPACITY];
    char filename[TUICON_FILE_PATH_CAPACITY];
    size_t filename_length;
    size_t filename_cursor;
    char status[TUICON_FILE_BROWSER_STATUS_CAPACITY];
    TuiconFileBrowserLayout layout;
    TuiconFileBrowserMode mode;
    TuiconFileBrowserPurpose purpose;
    TuiconFileBrowserFocus focus;
    unsigned owner_tab_id;
    int pending_move;
    size_t pending_selection;
    uint8_t pending_input[4];
    size_t pending_input_length;
    uint8_t typeahead[256];
    size_t typeahead_length;
    struct timespec typeahead_time;
    bool typeahead_time_valid;
    bool show_hidden;
    bool active;
} TuiconFileBrowser;

void tuicon_file_browser_init(TuiconFileBrowser *browser);
void tuicon_file_browser_destroy(TuiconFileBrowser *browser);
bool tuicon_file_browser_open(TuiconFileBrowser *browser,
                              TuiconFileBrowserMode mode,
                              TuiconFileBrowserPurpose purpose,
                              unsigned owner_tab_id,
                              const char *initial_path,
                              char *error, size_t error_capacity);
void tuicon_file_browser_close(TuiconFileBrowser *browser);
bool tuicon_file_browser_refresh(TuiconFileBrowser *browser,
                                 char *error, size_t error_capacity);
bool tuicon_file_browser_parent(TuiconFileBrowser *browser,
                                char *error, size_t error_capacity);
void tuicon_file_browser_move(TuiconFileBrowser *browser, int delta);
void tuicon_file_browser_select(TuiconFileBrowser *browser, size_t index);
void tuicon_file_browser_select_home(TuiconFileBrowser *browser);
void tuicon_file_browser_select_end(TuiconFileBrowser *browser);
bool tuicon_file_browser_toggle_hidden(TuiconFileBrowser *browser,
                                       char *error, size_t error_capacity);
bool tuicon_file_browser_insert(TuiconFileBrowser *browser,
                                const uint8_t *text, size_t length);
void tuicon_file_browser_backspace(TuiconFileBrowser *browser);
void tuicon_file_browser_delete(TuiconFileBrowser *browser);
void tuicon_file_browser_cursor_left(TuiconFileBrowser *browser);
void tuicon_file_browser_cursor_right(TuiconFileBrowser *browser);
TuiconFileBrowserResult tuicon_file_browser_activate(
    TuiconFileBrowser *browser,
    char path[TUICON_FILE_PATH_CAPACITY],
    char *error, size_t error_capacity);
TuiconAction tuicon_file_browser_input_action(
    TuiconFileBrowser *browser, const TuiconInputEvent *event);
void tuicon_file_browser_render(TuiconFileBrowser *browser,
                                TuiconRenderer *renderer,
                                TuiconCursorStyle cursor_style);

#endif
