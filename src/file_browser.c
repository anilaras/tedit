#include "tuicon/file_browser.h"
#include "tuicon/unicode.h"
#include "tuicon/util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    TUICON_FILE_BROWSER_COLOR_TEXT = 37,
    TUICON_FILE_BROWSER_COLOR_MUTED = 90,
    TUICON_FILE_BROWSER_COLOR_CYAN = 96,
    TUICON_FILE_BROWSER_COLOR_GREEN = 92,
    TUICON_FILE_BROWSER_COLOR_YELLOW = 93,
    TUICON_FILE_BROWSER_COLOR_PANEL_BG = 40,
    TUICON_FILE_BROWSER_COLOR_INPUT_BG = 44,
    TUICON_FILE_BROWSER_TYPEAHEAD_TIMEOUT_MS = 750
};

static void tuicon_file_browser_free_entries(TuiconFileBrowserEntry *entries,
                                             size_t count) {
    size_t index;
    if (entries == NULL) return;
    for (index = 0U; index < count; index++) free(entries[index].name);
    free(entries);
}

void tuicon_file_browser_init(TuiconFileBrowser *browser) {
    if (browser == NULL) return;
    memset(browser, 0, sizeof(*browser));
}

void tuicon_file_browser_destroy(TuiconFileBrowser *browser) {
    if (browser == NULL) return;
    tuicon_file_browser_free_entries(browser->entries, browser->entry_count);
    memset(browser, 0, sizeof(*browser));
}

void tuicon_file_browser_close(TuiconFileBrowser *browser) {
    if (browser == NULL) return;
    browser->active = false;
    browser->pending_input_length = 0U;
    browser->pending_move = 0;
    browser->typeahead_length = 0U;
    browser->typeahead_time_valid = false;
}

static void tuicon_file_browser_error(char *error, size_t capacity,
                                      const char *prefix) {
    tuicon_error_message(error, capacity, prefix, errno);
}

static bool tuicon_file_browser_join(
    const char *directory, const char *name,
    char path[TUICON_FILE_PATH_CAPACITY]) {
    int result;
    if (directory == NULL || name == NULL || name[0] == '\0') return false;
    result = snprintf(path, TUICON_FILE_PATH_CAPACITY,
                      strcmp(directory, "/") == 0 ? "/%s" : "%s/%s",
                      directory, name);
    return result >= 0 && (size_t)result < TUICON_FILE_PATH_CAPACITY;
}

static int tuicon_file_browser_entry_compare(const void *left_value,
                                             const void *right_value) {
    const TuiconFileBrowserEntry *left = left_value;
    const TuiconFileBrowserEntry *right = right_value;
    bool left_directory = left->kind == TUICON_FILE_BROWSER_DIRECTORY;
    bool right_directory = right->kind == TUICON_FILE_BROWSER_DIRECTORY;
    if (left_directory != right_directory) return left_directory ? -1 : 1;
    return strcmp(left->name, right->name);
}

static bool tuicon_file_browser_append_entry(
    TuiconFileBrowserEntry **entries, size_t *count, size_t *capacity,
    size_t *name_bytes, const char *name, const struct stat *status,
    bool is_symlink) {
    TuiconFileBrowserEntry *grown;
    char *copied;
    size_t length = strlen(name);
    size_t next;
    if (*count >= TUICON_FILE_BROWSER_MAX_ENTRIES ||
        length + 1U > TUICON_FILE_BROWSER_MAX_NAME_BYTES - *name_bytes) {
        return false;
    }
    if (*count == *capacity) {
        next = *capacity > 0U ? *capacity * 2U : 64U;
        if (next > TUICON_FILE_BROWSER_MAX_ENTRIES) {
            next = TUICON_FILE_BROWSER_MAX_ENTRIES;
        }
        if (next > SIZE_MAX / sizeof(**entries)) return false;
        grown = realloc(*entries, next * sizeof(**entries));
        if (grown == NULL) return false;
        *entries = grown;
        *capacity = next;
    }
    copied = malloc(length + 1U);
    if (copied == NULL) return false;
    memcpy(copied, name, length + 1U);
    (*entries)[*count] = (TuiconFileBrowserEntry){
        .name = copied,
        .name_length = length,
        .size = status != NULL ? status->st_size : 0,
        .kind = status != NULL && S_ISDIR(status->st_mode) ?
                TUICON_FILE_BROWSER_DIRECTORY :
                status != NULL && S_ISREG(status->st_mode) ?
                TUICON_FILE_BROWSER_REGULAR_FILE :
                TUICON_FILE_BROWSER_OTHER,
        .is_symlink = is_symlink
    };
    (*count)++;
    *name_bytes += length + 1U;
    return true;
}

static bool tuicon_file_browser_read_directory(
    const char *directory, bool show_hidden,
    TuiconFileBrowserEntry **entries_out, size_t *count_out,
    bool *truncated, char *error, size_t error_capacity) {
    TuiconFileBrowserEntry *entries = NULL;
    size_t count = 0U, capacity = 0U, name_bytes = 0U;
    DIR *stream;
    struct dirent *entry;
#ifndef _WIN32
    int directory_fd;
#endif
    bool failed = false;
    *entries_out = NULL;
    *count_out = 0U;
    *truncated = false;
    stream = opendir(directory);
    if (stream == NULL) {
        tuicon_file_browser_error(error, error_capacity,
                                  "Cannot open directory");
        return false;
    }
#ifndef _WIN32
    directory_fd = dirfd(stream);
    if (directory_fd < 0) {
        tuicon_file_browser_error(error, error_capacity,
                                  "Cannot inspect directory");
        (void)closedir(stream);
        return false;
    }
#endif
    errno = 0;
    while ((entry = readdir(stream)) != NULL) {
        struct stat target_status;
        struct stat link_status;
        const struct stat *status = NULL;
        bool is_symlink = false;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            errno = 0;
            continue;
        }
        if (!show_hidden && entry->d_name[0] == '.') {
            errno = 0;
            continue;
        }
        if (strlen(directory) + strlen(entry->d_name) + 2U >=
            TUICON_FILE_PATH_CAPACITY) {
            *truncated = true;
            errno = 0;
            continue;
        }
#ifdef _WIN32
        char child_path[TUICON_FILE_PATH_CAPACITY];
        if (!tuicon_file_browser_join(directory, entry->d_name, child_path)) {
            *truncated = true; errno = 0; continue;
        }
        if (lstat(child_path, &link_status) == 0) {
#else
        if (fstatat(directory_fd, entry->d_name, &link_status,
                    AT_SYMLINK_NOFOLLOW) == 0) {
#endif
            is_symlink = S_ISLNK(link_status.st_mode);
            if (is_symlink) {
#ifdef _WIN32
                if (stat(child_path, &target_status) == 0) {
#else
                if (fstatat(directory_fd, entry->d_name,
                            &target_status, 0) == 0) {
#endif
                    status = &target_status;
                } else {
                    status = &link_status;
                }
            } else {
                status = &link_status;
            }
        }
        if (!tuicon_file_browser_append_entry(
                &entries, &count, &capacity, &name_bytes,
                entry->d_name, status, is_symlink)) {
            if (count >= TUICON_FILE_BROWSER_MAX_ENTRIES ||
                strlen(entry->d_name) + 1U >
                TUICON_FILE_BROWSER_MAX_NAME_BYTES - name_bytes) {
                *truncated = true;
                errno = 0;
                break;
            }
            failed = true;
            if (error != NULL && error_capacity > 0U) {
                (void)snprintf(error, error_capacity,
                               "Cannot allocate directory listing.");
            }
            break;
        }
        errno = 0;
    }
    if (!failed && errno != 0) {
        tuicon_file_browser_error(error, error_capacity,
                                  "Cannot read directory");
        failed = true;
    }
    if (closedir(stream) != 0 && !failed) {
        tuicon_file_browser_error(error, error_capacity,
                                  "Cannot close directory");
        failed = true;
    }
    if (failed) {
        tuicon_file_browser_free_entries(entries, count);
        return false;
    }
    if (count > 1U) {
        qsort(entries, count, sizeof(*entries),
              tuicon_file_browser_entry_compare);
    }
    *entries_out = entries;
    *count_out = count;
    return true;
}

static bool tuicon_file_browser_load_directory(
    TuiconFileBrowser *browser, const char *directory,
    const char *preferred, char *error, size_t error_capacity) {
    TuiconFileBrowserEntry *entries = NULL;
    char resolved[TUICON_FILE_PATH_CAPACITY];
    size_t count = 0U, selected = 0U, index;
    bool truncated = false;
    struct stat status;
    if (realpath(directory, resolved) == NULL) {
        tuicon_file_browser_error(error, error_capacity,
                                  "Cannot resolve directory");
        return false;
    }
    if (stat(resolved, &status) != 0 || !S_ISDIR(status.st_mode)) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Selected path is not a directory.");
        }
        return false;
    }
    if (!tuicon_file_browser_read_directory(
            resolved, browser->show_hidden, &entries, &count,
            &truncated, error, error_capacity)) {
        return false;
    }
    if (preferred != NULL && preferred[0] != '\0') {
        for (index = 0U; index < count; index++) {
            if (strcmp(entries[index].name, preferred) == 0) {
                selected = index;
                break;
            }
        }
    }
    tuicon_file_browser_free_entries(browser->entries,
                                     browser->entry_count);
    browser->entries = entries;
    browser->entry_count = count;
    browser->selected = selected;
    browser->scroll = 0U;
    (void)snprintf(browser->directory, sizeof(browser->directory),
                   "%s", resolved);
    (void)snprintf(browser->status, sizeof(browser->status),
                   truncated ?
                   "Directory listing reached TUICON's safety limit." :
                   "%zu item%s.", count, count == 1U ? "" : "s");
    return true;
}

static bool tuicon_file_browser_initial_location(
    const char *initial_path,
    char directory[TUICON_FILE_PATH_CAPACITY],
    char filename[TUICON_FILE_PATH_CAPACITY],
    char *error, size_t error_capacity) {
    char absolute[TUICON_FILE_PATH_CAPACITY];
#ifndef _WIN32
    char current[TUICON_FILE_PATH_CAPACITY];
#endif
    char *separator;
    struct stat status;
    int result;
    filename[0] = '\0';
    if (initial_path == NULL || initial_path[0] == '\0') {
        if (getcwd(directory, TUICON_FILE_PATH_CAPACITY) == NULL) {
            tuicon_file_browser_error(error, error_capacity,
                                      "Cannot determine current directory");
            return false;
        }
        return true;
    }
#ifdef _WIN32
    result = tuicon_win_fullpath(initial_path, absolute, sizeof(absolute)) != NULL ? 0 : -1;
#else
    if (initial_path[0] == '/') {
        result = snprintf(absolute, sizeof(absolute), "%s", initial_path);
    } else {
        if (getcwd(current, sizeof(current)) == NULL) {
            tuicon_file_browser_error(error, error_capacity,
                                      "Cannot determine current directory");
            return false;
        }
        result = snprintf(absolute, sizeof(absolute),
                          strcmp(current, "/") == 0 ? "/%s" : "%s/%s",
                          current, initial_path);
    }
#endif
    if (result < 0 || (size_t)result >= sizeof(absolute)) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Initial browser path is too long.");
        }
        return false;
    }
    if (stat(absolute, &status) == 0 && S_ISDIR(status.st_mode)) {
        if (realpath(absolute, directory) == NULL) {
            tuicon_file_browser_error(error, error_capacity,
                                      "Cannot resolve initial directory");
            return false;
        }
        return true;
    }
    separator = strrchr(absolute, '/');
    if (separator == NULL || separator[1] == '\0') {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Initial browser filename is invalid.");
        }
        return false;
    }
    if (strlen(separator + 1) >= TUICON_FILE_PATH_CAPACITY) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Initial browser filename is too long.");
        }
        return false;
    }
    memcpy(filename, separator + 1, strlen(separator + 1) + 1U);
    if (separator == absolute
#ifdef _WIN32
        || (separator == absolute + 2 && absolute[1] == ':')
#endif
    ) {
        separator[1] = '\0';
    } else {
        *separator = '\0';
    }
    if (realpath(absolute, directory) == NULL) {
        tuicon_file_browser_error(error, error_capacity,
                                  "Cannot resolve initial directory");
        return false;
    }
    return true;
}

bool tuicon_file_browser_open(TuiconFileBrowser *browser,
                              TuiconFileBrowserMode mode,
                              TuiconFileBrowserPurpose purpose,
                              unsigned owner_tab_id,
                              const char *initial_path,
                              char *error, size_t error_capacity) {
    char directory[TUICON_FILE_PATH_CAPACITY];
    char filename[TUICON_FILE_PATH_CAPACITY];
    if (browser == NULL) return false;
    if (!tuicon_file_browser_initial_location(
            initial_path, directory, filename,
            error, error_capacity)) {
        return false;
    }
    browser->mode = mode;
    browser->purpose = purpose;
    browser->owner_tab_id = owner_tab_id;
    browser->focus = mode == TUICON_FILE_BROWSER_SAVE_AS ?
                     TUICON_FILE_BROWSER_FOCUS_NAME :
                     TUICON_FILE_BROWSER_FOCUS_LIST;
    browser->filename_length = strlen(filename);
    memcpy(browser->filename, filename,
           browser->filename_length + 1U);
    browser->filename_cursor = browser->filename_length;
    if (!tuicon_file_browser_load_directory(
            browser, directory, filename, error, error_capacity)) {
        return false;
    }
    browser->active = true;
    browser->pending_input_length = 0U;
    browser->pending_move = 0;
    browser->typeahead_length = 0U;
    browser->typeahead_time_valid = false;
    return true;
}

bool tuicon_file_browser_refresh(TuiconFileBrowser *browser,
                                 char *error, size_t error_capacity) {
    char preferred[TUICON_FILE_PATH_CAPACITY];
    if (browser == NULL || browser->directory[0] == '\0') return false;
    preferred[0] = '\0';
    if (browser->selected < browser->entry_count) {
        (void)snprintf(preferred, sizeof(preferred), "%s",
                       browser->entries[browser->selected].name);
    }
    return tuicon_file_browser_load_directory(
        browser, browser->directory, preferred, error, error_capacity);
}

bool tuicon_file_browser_parent(TuiconFileBrowser *browser,
                                char *error, size_t error_capacity) {
    char parent_path[TUICON_FILE_PATH_CAPACITY];
    char previous_name[TUICON_FILE_PATH_CAPACITY];
    const char *base;
    if (browser == NULL || browser->directory[0] == '\0') return false;
    if (strcmp(browser->directory, "/") == 0
#ifdef _WIN32
        || (strlen(browser->directory) == 3U && browser->directory[1] == ':')
#endif
    ) {
        (void)snprintf(browser->status, sizeof(browser->status),
                       "Already at the filesystem root.");
        return true;
    }
    base = strrchr(browser->directory, '/');
    base = base != NULL ? base + 1 : browser->directory;
    (void)snprintf(previous_name, sizeof(previous_name), "%s", base);
    if (!tuicon_file_browser_join(
            browser->directory, "..", parent_path)) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Parent directory path is too long.");
        }
        return false;
    }
    return tuicon_file_browser_load_directory(
        browser, parent_path, previous_name, error, error_capacity);
}

void tuicon_file_browser_move(TuiconFileBrowser *browser, int delta) {
    size_t amount;
    if (browser == NULL || browser->entry_count == 0U) return;
    browser->focus = TUICON_FILE_BROWSER_FOCUS_LIST;
    if (delta < 0) {
        amount = (size_t)(-(delta + 1)) + 1U;
        browser->selected = browser->selected > amount ?
                            browser->selected - amount : 0U;
    } else {
        amount = (size_t)delta;
        if (amount >= browser->entry_count - browser->selected) {
            browser->selected = browser->entry_count - 1U;
        } else {
            browser->selected += amount;
        }
    }
}

void tuicon_file_browser_select(TuiconFileBrowser *browser, size_t index) {
    if (browser == NULL || index >= browser->entry_count) return;
    browser->selected = index;
    browser->focus = TUICON_FILE_BROWSER_FOCUS_LIST;
}

void tuicon_file_browser_select_home(TuiconFileBrowser *browser) {
    if (browser == NULL || browser->entry_count == 0U) return;
    browser->selected = 0U;
    browser->focus = TUICON_FILE_BROWSER_FOCUS_LIST;
}

void tuicon_file_browser_select_end(TuiconFileBrowser *browser) {
    if (browser == NULL || browser->entry_count == 0U) return;
    browser->selected = browser->entry_count - 1U;
    browser->focus = TUICON_FILE_BROWSER_FOCUS_LIST;
}

bool tuicon_file_browser_toggle_hidden(TuiconFileBrowser *browser,
                                       char *error, size_t error_capacity) {
    bool previous;
    if (browser == NULL) return false;
    previous = browser->show_hidden;
    browser->show_hidden = !browser->show_hidden;
    if (!tuicon_file_browser_refresh(browser, error, error_capacity)) {
        browser->show_hidden = previous;
        return false;
    }
    return true;
}

static bool tuicon_file_browser_valid_name_text(
    const uint8_t *text, size_t length) {
    size_t offset = 0U;
    if (!tuicon_utf8_validate(text, length)) return false;
    while (offset < length) {
        TuiconUtf8Codepoint codepoint =
            tuicon_utf8_decode(text + offset, length - offset);
        if (!codepoint.valid || codepoint.value == (uint32_t)'/' ||
            codepoint.value < 0x20U ||
            (codepoint.value >= 0x7fU && codepoint.value <= 0x9fU)) {
            return false;
        }
        offset += codepoint.length;
    }
    return true;
}

bool tuicon_file_browser_insert(TuiconFileBrowser *browser,
                                const uint8_t *text, size_t length) {
    if (browser == NULL || text == NULL || length == 0U ||
        browser->mode != TUICON_FILE_BROWSER_SAVE_AS ||
        length >= sizeof(browser->filename) - browser->filename_length ||
        !tuicon_file_browser_valid_name_text(text, length)) {
        return false;
    }
    memmove(browser->filename + browser->filename_cursor + length,
            browser->filename + browser->filename_cursor,
            browser->filename_length - browser->filename_cursor + 1U);
    memcpy(browser->filename + browser->filename_cursor, text, length);
    browser->filename_cursor += length;
    browser->filename_length += length;
    browser->focus = TUICON_FILE_BROWSER_FOCUS_NAME;
    return true;
}

void tuicon_file_browser_backspace(TuiconFileBrowser *browser) {
    size_t previous;
    if (browser == NULL || browser->filename_cursor == 0U) return;
    previous = tuicon_utf8_previous_grapheme(
        (const uint8_t *)browser->filename,
        browser->filename_length, browser->filename_cursor);
    memmove(browser->filename + previous,
            browser->filename + browser->filename_cursor,
            browser->filename_length - browser->filename_cursor + 1U);
    browser->filename_length -= browser->filename_cursor - previous;
    browser->filename_cursor = previous;
}

void tuicon_file_browser_delete(TuiconFileBrowser *browser) {
    size_t next;
    if (browser == NULL ||
        browser->filename_cursor >= browser->filename_length) return;
    next = tuicon_utf8_next_grapheme(
        (const uint8_t *)browser->filename,
        browser->filename_length, browser->filename_cursor);
    memmove(browser->filename + browser->filename_cursor,
            browser->filename + next,
            browser->filename_length - next + 1U);
    browser->filename_length -= next - browser->filename_cursor;
}

void tuicon_file_browser_cursor_left(TuiconFileBrowser *browser) {
    if (browser == NULL || browser->filename_cursor == 0U) return;
    browser->filename_cursor = tuicon_utf8_previous_grapheme(
        (const uint8_t *)browser->filename,
        browser->filename_length, browser->filename_cursor);
}

void tuicon_file_browser_cursor_right(TuiconFileBrowser *browser) {
    if (browser == NULL ||
        browser->filename_cursor >= browser->filename_length) return;
    browser->filename_cursor = tuicon_utf8_next_grapheme(
        (const uint8_t *)browser->filename,
        browser->filename_length, browser->filename_cursor);
}

static bool tuicon_file_browser_selected_path(
    const TuiconFileBrowser *browser, const char *name,
    char path[TUICON_FILE_PATH_CAPACITY],
    char *error, size_t error_capacity) {
    if (name == NULL || name[0] == '\0' ||
        strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
        strchr(name, '/') != NULL) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Choose a valid filename.");
        }
        return false;
    }
    if (!tuicon_file_browser_join(browser->directory, name, path)) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Selected path is too long.");
        }
        return false;
    }
    return true;
}

TuiconFileBrowserResult tuicon_file_browser_activate(
    TuiconFileBrowser *browser,
    char path[TUICON_FILE_PATH_CAPACITY],
    char *error, size_t error_capacity) {
    const TuiconFileBrowserEntry *entry;
    if (browser == NULL || path == NULL || !browser->active) {
        return TUICON_FILE_BROWSER_RESULT_ERROR;
    }
    if (browser->mode == TUICON_FILE_BROWSER_SAVE_AS &&
        browser->focus == TUICON_FILE_BROWSER_FOCUS_NAME) {
        return tuicon_file_browser_selected_path(
            browser, browser->filename, path, error, error_capacity) ?
            TUICON_FILE_BROWSER_RESULT_SELECTED :
            TUICON_FILE_BROWSER_RESULT_ERROR;
    }
    if (browser->entry_count == 0U ||
        browser->selected >= browser->entry_count) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "This directory contains no selectable items.");
        }
        return TUICON_FILE_BROWSER_RESULT_ERROR;
    }
    entry = &browser->entries[browser->selected];
    if (entry->kind == TUICON_FILE_BROWSER_DIRECTORY) {
        if (!tuicon_file_browser_selected_path(
                browser, entry->name, path, error, error_capacity) ||
            !tuicon_file_browser_load_directory(
                browser, path, NULL, error, error_capacity)) {
            return TUICON_FILE_BROWSER_RESULT_ERROR;
        }
        return TUICON_FILE_BROWSER_RESULT_NAVIGATED;
    }
    if (entry->kind != TUICON_FILE_BROWSER_REGULAR_FILE) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "The selected item is not a regular file.");
        }
        return TUICON_FILE_BROWSER_RESULT_ERROR;
    }
    if (browser->mode == TUICON_FILE_BROWSER_SAVE_AS) {
        if (entry->name_length >= sizeof(browser->filename)) {
            if (error != NULL && error_capacity > 0U) {
                (void)snprintf(error, error_capacity,
                               "Selected filename is too long.");
            }
            return TUICON_FILE_BROWSER_RESULT_ERROR;
        }
        memcpy(browser->filename, entry->name,
               entry->name_length + 1U);
        browser->filename_length = entry->name_length;
        browser->filename_cursor = entry->name_length;
    }
    return tuicon_file_browser_selected_path(
        browser, entry->name, path, error, error_capacity) ?
        TUICON_FILE_BROWSER_RESULT_SELECTED :
            TUICON_FILE_BROWSER_RESULT_ERROR;
}

static bool tuicon_file_browser_prefix_equal(
    const char *name, const uint8_t *prefix, size_t prefix_length) {
    size_t index;
    if (name == NULL || prefix == NULL ||
        strlen(name) < prefix_length) return false;
    for (index = 0U; index < prefix_length; index++) {
        uint8_t left = (uint8_t)name[index];
        uint8_t right = prefix[index];
        if (left >= (uint8_t)'A' && left <= (uint8_t)'Z') {
            left = (uint8_t)(left - (uint8_t)'A' + (uint8_t)'a');
        }
        if (right >= (uint8_t)'A' && right <= (uint8_t)'Z') {
            right = (uint8_t)(right - (uint8_t)'A' + (uint8_t)'a');
        }
        if (left != right) return false;
    }
    return true;
}

static bool tuicon_file_browser_type_select(
    TuiconFileBrowser *browser, const uint8_t *prefix,
    size_t prefix_length, bool include_current) {
    size_t step = include_current ? 0U : 1U;
    if (browser->entry_count == 0U || prefix_length == 0U) return false;
    for (; step < browser->entry_count + (include_current ? 0U : 1U);
         step++) {
        size_t index = (browser->selected + step) %
                       browser->entry_count;
        if (tuicon_file_browser_prefix_equal(
                browser->entries[index].name, prefix, prefix_length)) {
            browser->pending_selection = index;
            return true;
        }
    }
    return false;
}

static bool tuicon_file_browser_typeahead_recent(
    const TuiconFileBrowser *browser, const struct timespec *now) {
    time_t seconds;
    long nanoseconds;
    if (!browser->typeahead_time_valid) return false;
    seconds = now->tv_sec - browser->typeahead_time.tv_sec;
    nanoseconds = now->tv_nsec - browser->typeahead_time.tv_nsec;
    if (nanoseconds < 0L) {
        seconds--;
        nanoseconds += 1000000000L;
    }
    return seconds == (time_t)0 &&
           nanoseconds <=
           (long)TUICON_FILE_BROWSER_TYPEAHEAD_TIMEOUT_MS * 1000000L;
}

static bool tuicon_file_browser_typeahead_select(
    TuiconFileBrowser *browser, const uint8_t *text, size_t length) {
    struct timespec now;
    bool append = false;
    bool found;
    if (text == NULL || length == 0U) return false;
    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        append = tuicon_file_browser_typeahead_recent(browser, &now);
        browser->typeahead_time = now;
        browser->typeahead_time_valid = true;
    } else {
        browser->typeahead_time_valid = false;
    }
    if (!append ||
        length > sizeof(browser->typeahead) -
                 browser->typeahead_length) {
        browser->typeahead_length = 0U;
        append = false;
    }
    if (length > sizeof(browser->typeahead)) return false;
    memcpy(browser->typeahead + browser->typeahead_length,
           text, length);
    browser->typeahead_length += length;
    found = tuicon_file_browser_type_select(
        browser, browser->typeahead, browser->typeahead_length,
        append);
    if (!found && append) {
        memcpy(browser->typeahead, text, length);
        browser->typeahead_length = length;
        found = tuicon_file_browser_type_select(
            browser, browser->typeahead,
            browser->typeahead_length, false);
    }
    return found;
}

static void tuicon_file_browser_typeahead_reset(
    TuiconFileBrowser *browser) {
    browser->typeahead_length = 0U;
    browser->typeahead_time_valid = false;
}

TuiconAction tuicon_file_browser_input_action(
    TuiconFileBrowser *browser, const TuiconInputEvent *event) {
    if (browser == NULL || event == NULL || !browser->active) {
        return ACTION_NONE;
    }
    if (event->type == TUICON_INPUT_MOUSE) {
        size_t row;
        tuicon_file_browser_typeahead_reset(browser);
        if (event->mouse_wheel &&
            tuicon_ui_hit(&browser->layout.list,
                          event->mouse_x, event->mouse_y)) {
            browser->pending_move =
                event->mouse_button == 0 ? -3 : 3;
            return ACTION_FILE_BROWSER_MOVE;
        }
        if (!event->mouse_pressed) return ACTION_NONE;
        if (tuicon_ui_hit(&browser->layout.parent_button,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_FILE_BROWSER_PARENT;
        }
        if (tuicon_ui_hit(&browser->layout.hidden_button,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_FILE_BROWSER_TOGGLE_HIDDEN;
        }
        if (tuicon_ui_hit(&browser->layout.accept_button,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_FILE_BROWSER_ACTIVATE;
        }
        if (tuicon_ui_hit(&browser->layout.cancel_button,
                          event->mouse_x, event->mouse_y)) {
            return ACTION_FILE_BROWSER_CANCEL;
        }
        if (browser->mode == TUICON_FILE_BROWSER_SAVE_AS &&
            tuicon_ui_hit(&browser->layout.filename,
                          event->mouse_x, event->mouse_y)) {
            browser->filename_cursor = browser->filename_length;
            return ACTION_FILE_BROWSER_FOCUS_NAME;
        }
        if (tuicon_ui_hit(&browser->layout.list,
                          event->mouse_x, event->mouse_y) &&
            event->mouse_y > browser->layout.list.y &&
            event->mouse_y <
            browser->layout.list.y + browser->layout.list.height - 1) {
            row = browser->scroll +
                  (size_t)(event->mouse_y -
                           browser->layout.list.y - 1);
            if (row < browser->entry_count) {
                browser->pending_selection = row;
                return ACTION_FILE_BROWSER_SELECT;
            }
        }
        return ACTION_NONE;
    }
    if (event->key == TUICON_KEY_ESCAPE) {
        tuicon_file_browser_typeahead_reset(browser);
        return ACTION_FILE_BROWSER_CANCEL;
    }
    if (event->key == TUICON_KEY_F5) {
        tuicon_file_browser_typeahead_reset(browser);
        return ACTION_FILE_BROWSER_TOGGLE_HIDDEN;
    }
    if ((event->key == TUICON_KEY_UP &&
         (event->modifiers & TUICON_MODIFIER_ALT) != 0U) ||
        (event->key == TUICON_KEY_CONTROL && event->control == 21)) {
        tuicon_file_browser_typeahead_reset(browser);
        return ACTION_FILE_BROWSER_PARENT;
    }
    if (event->key == TUICON_KEY_TAB ||
        event->key == TUICON_KEY_SHIFT_TAB) {
        tuicon_file_browser_typeahead_reset(browser);
        return browser->mode == TUICON_FILE_BROWSER_SAVE_AS &&
               browser->focus == TUICON_FILE_BROWSER_FOCUS_LIST ?
               ACTION_FILE_BROWSER_FOCUS_NAME :
               ACTION_FILE_BROWSER_FOCUS_LIST;
    }
    if (event->key == TUICON_KEY_UP) {
        tuicon_file_browser_typeahead_reset(browser);
        browser->pending_move = -1;
        return ACTION_FILE_BROWSER_MOVE;
    }
    if (event->key == TUICON_KEY_DOWN) {
        tuicon_file_browser_typeahead_reset(browser);
        browser->pending_move = 1;
        return ACTION_FILE_BROWSER_MOVE;
    }
    if (event->key == TUICON_KEY_PAGE_UP) {
        tuicon_file_browser_typeahead_reset(browser);
        browser->pending_move =
            -(int)(browser->visible_rows > 0U ?
                   browser->visible_rows : 1U);
        return ACTION_FILE_BROWSER_MOVE;
    }
    if (event->key == TUICON_KEY_PAGE_DOWN) {
        tuicon_file_browser_typeahead_reset(browser);
        browser->pending_move =
            (int)(browser->visible_rows > 0U ?
                  browser->visible_rows : 1U);
        return ACTION_FILE_BROWSER_MOVE;
    }
    if (event->key == TUICON_KEY_HOME &&
        browser->focus == TUICON_FILE_BROWSER_FOCUS_LIST) {
        tuicon_file_browser_typeahead_reset(browser);
        return ACTION_FILE_BROWSER_HOME;
    }
    if (event->key == TUICON_KEY_END &&
        browser->focus == TUICON_FILE_BROWSER_FOCUS_LIST) {
        tuicon_file_browser_typeahead_reset(browser);
        return ACTION_FILE_BROWSER_END;
    }
    if (event->key == TUICON_KEY_ENTER) {
        tuicon_file_browser_typeahead_reset(browser);
        return ACTION_FILE_BROWSER_ACTIVATE;
    }
    if (browser->focus == TUICON_FILE_BROWSER_FOCUS_LIST &&
        event->key == TUICON_KEY_LEFT) {
        tuicon_file_browser_typeahead_reset(browser);
        return ACTION_FILE_BROWSER_PARENT;
    }
    if (browser->focus == TUICON_FILE_BROWSER_FOCUS_LIST &&
        event->key == TUICON_KEY_RIGHT) {
        tuicon_file_browser_typeahead_reset(browser);
        return browser->entry_count > 0U &&
               browser->selected < browser->entry_count &&
               browser->entries[browser->selected].kind ==
               TUICON_FILE_BROWSER_DIRECTORY ?
               ACTION_FILE_BROWSER_ACTIVATE : ACTION_NONE;
    }
    if ((event->key == TUICON_KEY_PRINTABLE ||
         event->key == TUICON_KEY_PASTE) &&
        (browser->mode != TUICON_FILE_BROWSER_SAVE_AS ||
         browser->focus == TUICON_FILE_BROWSER_FOCUS_LIST)) {
        const uint8_t *prefix = event->text_length > 0U ?
                                event->text : &event->byte;
        size_t prefix_length = event->text_length > 0U ?
                               event->text_length : 1U;
        return tuicon_file_browser_typeahead_select(
                   browser, prefix, prefix_length) ?
               ACTION_FILE_BROWSER_SELECT : ACTION_NONE;
    }
    if (browser->mode != TUICON_FILE_BROWSER_SAVE_AS) {
        return event->key == TUICON_KEY_BACKSPACE ?
               ACTION_FILE_BROWSER_PARENT : ACTION_NONE;
    }
    if (event->key == TUICON_KEY_PRINTABLE ||
        event->key == TUICON_KEY_PASTE) {
        browser->pending_input_length =
            event->text_length > 0U ? event->text_length : 1U;
        if (browser->pending_input_length >
            sizeof(browser->pending_input)) {
            browser->pending_input_length =
                sizeof(browser->pending_input);
        }
        if (event->text_length > 0U) {
            memcpy(browser->pending_input, event->text,
                   browser->pending_input_length);
        } else {
            browser->pending_input[0] = event->byte;
        }
        return ACTION_FILE_BROWSER_INPUT;
    }
    if (event->key == TUICON_KEY_BACKSPACE) {
        return browser->focus == TUICON_FILE_BROWSER_FOCUS_NAME &&
               browser->filename_cursor > 0U ?
               ACTION_FILE_BROWSER_BACKSPACE :
               ACTION_FILE_BROWSER_PARENT;
    }
    if (event->key == TUICON_KEY_DELETE &&
        browser->focus == TUICON_FILE_BROWSER_FOCUS_NAME) {
        return ACTION_FILE_BROWSER_DELETE;
    }
    if (event->key == TUICON_KEY_LEFT &&
        browser->focus == TUICON_FILE_BROWSER_FOCUS_NAME) {
        return ACTION_FILE_BROWSER_CURSOR_LEFT;
    }
    if (event->key == TUICON_KEY_RIGHT &&
        browser->focus == TUICON_FILE_BROWSER_FOCUS_NAME) {
        return ACTION_FILE_BROWSER_CURSOR_RIGHT;
    }
    if (event->key == TUICON_KEY_HOME) {
        return ACTION_FILE_BROWSER_CURSOR_HOME;
    }
    if (event->key == TUICON_KEY_END) {
        return ACTION_FILE_BROWSER_CURSOR_END;
    }
    return ACTION_NONE;
}

static int tuicon_file_browser_columns_between(
    const char *text, size_t length, size_t start, size_t end) {
    size_t offset = start;
    int columns = 0;
    while (offset < end && offset < length) {
        size_t next = tuicon_utf8_next_grapheme(
            (const uint8_t *)text, length, offset);
        int width;
        if (next <= offset) {
            offset++;
            columns++;
            continue;
        }
        width = tuicon_utf8_grapheme_width(
            (const uint8_t *)text + offset, next - offset);
        columns += width > 0 ? width : 1;
        offset = next;
    }
    return columns;
}

static size_t tuicon_file_browser_visible_filename_start(
    const TuiconFileBrowser *browser, int columns) {
    size_t start = browser->filename_cursor;
    int used = 0;
    while (start > 0U) {
        size_t previous = tuicon_utf8_previous_grapheme(
            (const uint8_t *)browser->filename,
            browser->filename_length, start);
        int width = tuicon_file_browser_columns_between(
            browser->filename, browser->filename_length,
            previous, start);
        if (width < 1) width = 1;
        if (used > columns - width) break;
        used += width;
        start = previous;
    }
    return start;
}

static void tuicon_file_browser_calculate_layout(
    TuiconFileBrowser *browser, const TuiconRenderer *renderer) {
    int width = renderer->columns - 4;
    int height = renderer->rows - 4;
    int list_height;
    if (width > 100) width = 100;
    if (height > 30) height = 30;
    if (width < 28) width = renderer->columns;
    if (height < 7) height = renderer->rows;
    browser->layout.modal = (TuiconRect){
        (renderer->columns - width) / 2,
        (renderer->rows - height) / 2,
        width, height
    };
    list_height = height -
                  (browser->mode == TUICON_FILE_BROWSER_SAVE_AS ?
                   7 : 6);
    if (list_height < 3) list_height = 3;
    browser->layout.parent_button = (TuiconRect){
        browser->layout.modal.x + 2,
        browser->layout.modal.y + 2, 11, 1
    };
    browser->layout.hidden_button = (TuiconRect){
        browser->layout.modal.x + 14,
        browser->layout.modal.y + 2, 14, 1
    };
    browser->layout.list = (TuiconRect){
        browser->layout.modal.x + 2,
        browser->layout.modal.y + 4,
        browser->layout.modal.width - 4,
        list_height
    };
    browser->layout.filename = (TuiconRect){
        browser->layout.modal.x + 12,
        browser->layout.modal.y + browser->layout.modal.height - 3,
        browser->layout.modal.width - 14, 1
    };
    browser->layout.accept_button = (TuiconRect){
        browser->layout.modal.x + 2,
        browser->layout.modal.y + browser->layout.modal.height - 2,
        10, 1
    };
    browser->layout.cancel_button = (TuiconRect){
        browser->layout.modal.x + 13,
        browser->layout.modal.y + browser->layout.modal.height - 2,
        10, 1
    };
}

void tuicon_file_browser_render(TuiconFileBrowser *browser,
                                TuiconRenderer *renderer,
                                TuiconCursorStyle cursor_style) {
    const char *title;
    size_t row;
    int cursor_x = 0, cursor_y = 0;
    bool show_cursor = false;
    if (browser == NULL || renderer == NULL || !browser->active) return;
    tuicon_file_browser_calculate_layout(browser, renderer);
    title = browser->purpose == TUICON_FILE_BROWSER_SYNTAX_DEFINITION ?
            " Load Syntax Definition " :
            browser->purpose == TUICON_FILE_BROWSER_SYNTAX_PLUGIN ?
            " Load Native Syntax Plugin " :
            browser->mode == TUICON_FILE_BROWSER_SAVE_AS ?
            " Save As - File Browser " : " Open - File Browser ";
    tuicon_ui_fill(renderer, browser->layout.modal,
                   TUICON_FILE_BROWSER_COLOR_TEXT,
                   TUICON_FILE_BROWSER_COLOR_PANEL_BG);
    tuicon_ui_box(renderer, browser->layout.modal, title, true);
    tuicon_ui_text(renderer, browser->layout.modal.x + 2,
                   browser->layout.modal.y + 1,
                   browser->layout.modal.width - 4,
                   browser->status,
                   TUICON_FILE_BROWSER_COLOR_MUTED,
                   TUICON_FILE_BROWSER_COLOR_PANEL_BG,
                   TUICON_ATTR_NONE);
    tuicon_ui_text(renderer, browser->layout.parent_button.x,
                   browser->layout.parent_button.y,
                   browser->layout.parent_button.width,
                   "[.. Parent]", TUICON_FILE_BROWSER_COLOR_CYAN,
                   TUICON_FILE_BROWSER_COLOR_PANEL_BG,
                   TUICON_ATTR_REVERSE);
    tuicon_ui_text(renderer, browser->layout.hidden_button.x,
                   browser->layout.hidden_button.y,
                   browser->layout.hidden_button.width,
                   browser->show_hidden ? "[Hidden: ON ]" :
                                          "[Hidden: OFF]",
                   TUICON_FILE_BROWSER_COLOR_YELLOW,
                   TUICON_FILE_BROWSER_COLOR_PANEL_BG,
                   TUICON_ATTR_REVERSE);
    tuicon_ui_text(renderer, browser->layout.modal.x + 2,
                   browser->layout.modal.y + 3,
                   browser->layout.modal.width - 4,
                   browser->directory,
                   TUICON_FILE_BROWSER_COLOR_GREEN,
                   TUICON_FILE_BROWSER_COLOR_PANEL_BG,
                   TUICON_ATTR_NONE);
    tuicon_ui_box(renderer, browser->layout.list, " Files ",
                  browser->focus == TUICON_FILE_BROWSER_FOCUS_LIST);
    browser->visible_rows =
        browser->layout.list.height > 2 ?
        (size_t)(browser->layout.list.height - 2) : 0U;
    if (browser->visible_rows > 0U &&
        browser->selected < browser->scroll) {
        browser->scroll = browser->selected;
    }
    if (browser->visible_rows > 0U &&
        browser->selected >= browser->scroll + browser->visible_rows) {
        browser->scroll =
            browser->selected - browser->visible_rows + 1U;
    }
    if (browser->entry_count == 0U && browser->visible_rows > 0U) {
        tuicon_ui_text(renderer, browser->layout.list.x + 2,
                       browser->layout.list.y + 1,
                       browser->layout.list.width - 4,
                       "(empty directory)",
                       TUICON_FILE_BROWSER_COLOR_MUTED,
                       TUICON_FILE_BROWSER_COLOR_PANEL_BG,
                       TUICON_ATTR_NONE);
    }
    for (row = 0U;
         row < browser->visible_rows &&
         browser->scroll + row < browser->entry_count;
         row++) {
        const TuiconFileBrowserEntry *entry =
            &browser->entries[browser->scroll + row];
        char line[TUICON_FILE_PATH_CAPACITY + 64];
        const char *kind =
            entry->kind == TUICON_FILE_BROWSER_DIRECTORY ? "[D]" :
            entry->kind == TUICON_FILE_BROWSER_REGULAR_FILE ? "[F]" :
            "[?]";
        int result;
        if (entry->kind == TUICON_FILE_BROWSER_REGULAR_FILE) {
            result = snprintf(line, sizeof(line), "%s%s %s  (%" PRIdMAX " B)",
                              kind, entry->is_symlink ? "@" : " ",
                              entry->name, (intmax_t)entry->size);
        } else {
            result = snprintf(line, sizeof(line), "%s%s %s%s",
                              kind, entry->is_symlink ? "@" : " ",
                              entry->name,
                              entry->kind == TUICON_FILE_BROWSER_DIRECTORY ?
                              "/" : "");
        }
        if (result < 0) continue;
        tuicon_ui_text(
            renderer, browser->layout.list.x + 1,
            browser->layout.list.y + 1 + (int)row,
            browser->layout.list.width - 2, line,
            entry->kind == TUICON_FILE_BROWSER_DIRECTORY ?
            TUICON_FILE_BROWSER_COLOR_CYAN :
            TUICON_FILE_BROWSER_COLOR_TEXT,
            TUICON_FILE_BROWSER_COLOR_PANEL_BG,
            browser->scroll + row == browser->selected ?
            (uint8_t)(TUICON_ATTR_REVERSE | TUICON_ATTR_UNDERLINE) :
            TUICON_ATTR_NONE);
    }
    if (browser->mode == TUICON_FILE_BROWSER_SAVE_AS) {
        size_t visible_start;
        int active_columns = browser->layout.filename.width - 1;
        tuicon_ui_text(renderer, browser->layout.modal.x + 2,
                       browser->layout.filename.y, 9, "Filename:",
                       TUICON_FILE_BROWSER_COLOR_YELLOW,
                       TUICON_FILE_BROWSER_COLOR_PANEL_BG,
                       browser->focus == TUICON_FILE_BROWSER_FOCUS_NAME ?
                       TUICON_ATTR_BOLD : TUICON_ATTR_NONE);
        tuicon_ui_fill(renderer, browser->layout.filename,
                       TUICON_FILE_BROWSER_COLOR_TEXT,
                       TUICON_FILE_BROWSER_COLOR_INPUT_BG);
        visible_start = tuicon_file_browser_visible_filename_start(
            browser, active_columns);
        tuicon_ui_text(renderer, browser->layout.filename.x,
                       browser->layout.filename.y,
                       browser->layout.filename.width,
                       browser->filename + visible_start,
                       TUICON_FILE_BROWSER_COLOR_TEXT,
                       TUICON_FILE_BROWSER_COLOR_INPUT_BG,
                       TUICON_ATTR_NONE);
        if (browser->focus == TUICON_FILE_BROWSER_FOCUS_NAME) {
            cursor_x = browser->layout.filename.x +
                       tuicon_file_browser_columns_between(
                           browser->filename,
                           browser->filename_length,
                           visible_start,
                           browser->filename_cursor);
            if (cursor_x >= browser->layout.filename.x +
                            browser->layout.filename.width) {
                cursor_x = browser->layout.filename.x +
                           browser->layout.filename.width - 1;
            }
            cursor_y = browser->layout.filename.y;
            show_cursor = true;
        }
    }
    tuicon_ui_text(renderer, browser->layout.accept_button.x,
                   browser->layout.accept_button.y,
                   browser->layout.accept_button.width,
                   browser->purpose == TUICON_FILE_BROWSER_SYNTAX_DEFINITION ||
                   browser->purpose == TUICON_FILE_BROWSER_SYNTAX_PLUGIN ?
                   "[ Load ]" :
                   browser->mode == TUICON_FILE_BROWSER_SAVE_AS ?
                   "[ Save ]" : "[ Open ]",
                   TUICON_FILE_BROWSER_COLOR_GREEN,
                   TUICON_FILE_BROWSER_COLOR_PANEL_BG,
                   TUICON_ATTR_REVERSE);
    tuicon_ui_text(renderer, browser->layout.cancel_button.x,
                   browser->layout.cancel_button.y,
                   browser->layout.cancel_button.width,
                   "[ Cancel ]",
                   TUICON_FILE_BROWSER_COLOR_YELLOW,
                   TUICON_FILE_BROWSER_COLOR_PANEL_BG,
                   TUICON_ATTR_REVERSE);
    if (browser->layout.modal.width > 55) {
        tuicon_ui_text(renderer,
                       browser->layout.modal.x + 25,
                       browser->layout.accept_button.y,
                       browser->layout.modal.width - 27,
                       "Enter/Right: open  Alt+Up/Backspace: parent  F5: hidden",
                       TUICON_FILE_BROWSER_COLOR_MUTED,
                       TUICON_FILE_BROWSER_COLOR_PANEL_BG,
                       TUICON_ATTR_NONE);
    }
    tuicon_renderer_set_cursor(renderer, show_cursor,
                               cursor_x, cursor_y, cursor_style);
}
