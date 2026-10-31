#ifndef TEDIT_FILE_BROWSER_H
#define TEDIT_FILE_BROWSER_H

#include "tedit/action.h"
#include "tedit/file.h"
#include "tedit/input.h"
#include "tedit/renderer.h"
#include "tedit/terminal.h"
#include "tedit/ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include <time.h>

enum {
    TEDIT_FILE_BROWSER_MAX_ENTRIES = 4096,
    TEDIT_FILE_BROWSER_MAX_NAME_BYTES = 4 * 1024 * 1024,
    TEDIT_FILE_BROWSER_STATUS_CAPACITY = 256
};

typedef enum TeditFileBrowserMode {
    TEDIT_FILE_BROWSER_OPEN,
    TEDIT_FILE_BROWSER_SAVE_AS
} TeditFileBrowserMode;

typedef enum TeditFileBrowserPurpose {
    TEDIT_FILE_BROWSER_OPEN_DOCUMENT,
    TEDIT_FILE_BROWSER_SAVE_DOCUMENT,
    TEDIT_FILE_BROWSER_SYNTAX_DEFINITION,
    TEDIT_FILE_BROWSER_SYNTAX_PLUGIN
} TeditFileBrowserPurpose;

typedef enum TeditFileBrowserEntryKind {
    TEDIT_FILE_BROWSER_DIRECTORY,
    TEDIT_FILE_BROWSER_REGULAR_FILE,
    TEDIT_FILE_BROWSER_OTHER
} TeditFileBrowserEntryKind;

typedef enum TeditFileBrowserFocus {
    TEDIT_FILE_BROWSER_FOCUS_LIST,
    TEDIT_FILE_BROWSER_FOCUS_NAME
} TeditFileBrowserFocus;

typedef enum TeditFileBrowserResult {
    TEDIT_FILE_BROWSER_RESULT_NONE,
    TEDIT_FILE_BROWSER_RESULT_NAVIGATED,
    TEDIT_FILE_BROWSER_RESULT_SELECTED,
    TEDIT_FILE_BROWSER_RESULT_ERROR
} TeditFileBrowserResult;

typedef struct TeditFileBrowserEntry {
    char *name;
    size_t name_length;
    int64_t size;
    TeditFileBrowserEntryKind kind;
    bool is_symlink;
} TeditFileBrowserEntry;

typedef struct TeditFileBrowserLayout {
    TeditRect modal;
    TeditRect list;
    TeditRect filename;
    TeditRect parent_button;
    TeditRect hidden_button;
    TeditRect accept_button;
    TeditRect cancel_button;
} TeditFileBrowserLayout;

typedef struct TeditFileBrowser {
    TeditFileBrowserEntry *entries;
    size_t entry_count;
    size_t selected;
    size_t scroll;
    size_t visible_rows;
    char directory[TEDIT_FILE_PATH_CAPACITY];
    char filename[TEDIT_FILE_PATH_CAPACITY];
    size_t filename_length;
    size_t filename_cursor;
    char status[TEDIT_FILE_BROWSER_STATUS_CAPACITY];
    TeditFileBrowserLayout layout;
    TeditFileBrowserMode mode;
    TeditFileBrowserPurpose purpose;
    TeditFileBrowserFocus focus;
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
} TeditFileBrowser;

void tedit_file_browser_init(TeditFileBrowser *browser);
void tedit_file_browser_destroy(TeditFileBrowser *browser);
bool tedit_file_browser_open(TeditFileBrowser *browser,
                              TeditFileBrowserMode mode,
                              TeditFileBrowserPurpose purpose,
                              unsigned owner_tab_id,
                              const char *initial_path,
                              char *error, size_t error_capacity);
void tedit_file_browser_close(TeditFileBrowser *browser);
bool tedit_file_browser_refresh(TeditFileBrowser *browser,
                                 char *error, size_t error_capacity);
bool tedit_file_browser_parent(TeditFileBrowser *browser,
                                char *error, size_t error_capacity);
void tedit_file_browser_move(TeditFileBrowser *browser, int delta);
void tedit_file_browser_select(TeditFileBrowser *browser, size_t index);
void tedit_file_browser_select_home(TeditFileBrowser *browser);
void tedit_file_browser_select_end(TeditFileBrowser *browser);
bool tedit_file_browser_toggle_hidden(TeditFileBrowser *browser,
                                       char *error, size_t error_capacity);
bool tedit_file_browser_insert(TeditFileBrowser *browser,
                                const uint8_t *text, size_t length);
void tedit_file_browser_backspace(TeditFileBrowser *browser);
void tedit_file_browser_delete(TeditFileBrowser *browser);
void tedit_file_browser_cursor_left(TeditFileBrowser *browser);
void tedit_file_browser_cursor_right(TeditFileBrowser *browser);
TeditFileBrowserResult tedit_file_browser_activate(
    TeditFileBrowser *browser,
    char path[TEDIT_FILE_PATH_CAPACITY],
    char *error, size_t error_capacity);
TeditAction tedit_file_browser_input_action(
    TeditFileBrowser *browser, const TeditInputEvent *event);
void tedit_file_browser_render(TeditFileBrowser *browser,
                                TeditRenderer *renderer,
                                TeditCursorStyle cursor_style);

#endif
