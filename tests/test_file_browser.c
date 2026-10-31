#include "tedit/file_browser.h"

#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool test_file_browser(void);

static bool test_file_browser_write(const char *path, const char *text) {
    size_t length = strlen(text);
    size_t offset = 0U;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    while (offset < length) {
        ssize_t count = write(fd, text + offset, length - offset);
        if (count > 0) offset += (size_t)count;
        else {
            (void)close(fd);
            return false;
        }
    }
    return close(fd) == 0;
}

static bool test_file_browser_find(const TeditFileBrowser *browser,
                                   const char *name, size_t *index) {
    size_t position;
    for (position = 0U; position < browser->entry_count; position++) {
        if (strcmp(browser->entries[position].name, name) == 0) {
            if (index != NULL) *index = position;
            return true;
        }
    }
    return false;
}

bool test_file_browser(void) {
    char directory[] = "/tmp/tedit-file-browser-XXXXXX";
    char subdirectory[TEDIT_FILE_PATH_CAPACITY] = "";
    char alpha[TEDIT_FILE_PATH_CAPACITY] = "";
    char hidden[TEDIT_FILE_PATH_CAPACITY] = "";
    char save_path[TEDIT_FILE_PATH_CAPACITY] = "";
    char output[TEDIT_FILE_PATH_CAPACITY];
    char error[TEDIT_FILE_ERROR_CAPACITY];
    TeditFileBrowser browser;
    TeditRenderer renderer = { 0 };
    TeditInputEvent event;
    TeditFileBrowserResult result;
    size_t index;
    bool ok = false;

#define TEDIT_TEST_BROWSER_CHECK(condition) \
    do { if (!(condition)) goto done; } while (false)

    tedit_file_browser_init(&browser);
    TEDIT_TEST_BROWSER_CHECK(mkdtemp(directory) != NULL);
    TEDIT_TEST_BROWSER_CHECK(
        snprintf(subdirectory, sizeof(subdirectory), "%s/sub", directory) > 0 &&
        snprintf(alpha, sizeof(alpha), "%s/alpha.txt", directory) > 0 &&
        snprintf(hidden, sizeof(hidden), "%s/.hidden", directory) > 0 &&
        snprintf(save_path, sizeof(save_path), "%s/new.txt", directory) > 0);
    TEDIT_TEST_BROWSER_CHECK(mkdir(subdirectory, 0700) == 0);
    TEDIT_TEST_BROWSER_CHECK(test_file_browser_write(alpha, "alpha"));
    TEDIT_TEST_BROWSER_CHECK(test_file_browser_write(hidden, "hidden"));

    error[0] = '\0';
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_open(
            &browser, TEDIT_FILE_BROWSER_OPEN,
            TEDIT_FILE_BROWSER_OPEN_DOCUMENT, 7U,
            directory, error, sizeof(error)));
    TEDIT_TEST_BROWSER_CHECK(
        browser.active && browser.owner_tab_id == 7U &&
        browser.purpose == TEDIT_FILE_BROWSER_OPEN_DOCUMENT &&
        test_file_browser_find(&browser, "sub", &index) &&
        !test_file_browser_find(&browser, ".hidden", NULL));

    tedit_file_browser_select(&browser, index);
    result = tedit_file_browser_activate(
        &browser, output, error, sizeof(error));
    TEDIT_TEST_BROWSER_CHECK(
        result == TEDIT_FILE_BROWSER_RESULT_NAVIGATED &&
        strcmp(browser.directory, subdirectory) == 0);
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_parent(&browser, error, sizeof(error)) &&
        strcmp(browser.directory, directory) == 0);
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_toggle_hidden(
            &browser, error, sizeof(error)) &&
        test_file_browser_find(&browser, ".hidden", NULL));
    TEDIT_TEST_BROWSER_CHECK(
        test_file_browser_find(&browser, "alpha.txt", &index));
    tedit_file_browser_select(&browser, index);
    result = tedit_file_browser_activate(
        &browser, output, error, sizeof(error));
    TEDIT_TEST_BROWSER_CHECK(
        result == TEDIT_FILE_BROWSER_RESULT_SELECTED &&
        strcmp(output, alpha) == 0);

    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_open(
            &browser, TEDIT_FILE_BROWSER_SAVE_AS,
            TEDIT_FILE_BROWSER_SAVE_DOCUMENT, 9U,
            save_path, error, sizeof(error)));
    TEDIT_TEST_BROWSER_CHECK(
        browser.focus == TEDIT_FILE_BROWSER_FOCUS_NAME &&
        strcmp(browser.filename, "new.txt") == 0);
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_insert(
            &browser, (const uint8_t *)"\xc3\xa7", 2U));
    TEDIT_TEST_BROWSER_CHECK(
        strcmp(browser.filename, "new.txt\xc3\xa7") == 0);
    tedit_file_browser_backspace(&browser);
    TEDIT_TEST_BROWSER_CHECK(strcmp(browser.filename, "new.txt") == 0);
    TEDIT_TEST_BROWSER_CHECK(
        !tedit_file_browser_insert(
            &browser, (const uint8_t *)"/", 1U));
    result = tedit_file_browser_activate(
        &browser, output, error, sizeof(error));
    TEDIT_TEST_BROWSER_CHECK(
        result == TEDIT_FILE_BROWSER_RESULT_SELECTED &&
        strcmp(output, save_path) == 0);

    TEDIT_TEST_BROWSER_CHECK(
        tedit_renderer_resize(&renderer, 80, 24));
    tedit_file_browser_render(
        &browser, &renderer, TEDIT_CURSOR_BLOCK);
    TEDIT_TEST_BROWSER_CHECK(
        renderer.cursor_visible && browser.visible_rows > 0U);
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_TAB
    };
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_input_action(&browser, &event) ==
        ACTION_FILE_BROWSER_FOCUS_LIST);
    browser.focus = TEDIT_FILE_BROWSER_FOCUS_LIST;
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_UP,
        .modifiers = TEDIT_MODIFIER_ALT
    };
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_input_action(&browser, &event) ==
        ACTION_FILE_BROWSER_PARENT);
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_CONTROL,
        .control = 21
    };
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_input_action(&browser, &event) ==
        ACTION_FILE_BROWSER_PARENT);
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_PRINTABLE,
        .byte = (uint8_t)'a'
    };
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_input_action(&browser, &event) ==
        ACTION_FILE_BROWSER_SELECT &&
        browser.pending_selection < browser.entry_count &&
        strcmp(browser.entries[browser.pending_selection].name,
               "alpha.txt") == 0);
    event.byte = (uint8_t)'s';
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_input_action(&browser, &event) ==
        ACTION_FILE_BROWSER_SELECT &&
        strcmp(browser.entries[browser.pending_selection].name,
               "sub") == 0);
    tedit_file_browser_select(&browser, browser.pending_selection);
    event.byte = (uint8_t)'u';
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_input_action(&browser, &event) ==
        ACTION_FILE_BROWSER_SELECT &&
        strcmp(browser.entries[browser.pending_selection].name,
               "sub") == 0);
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_KEY, .key = TEDIT_KEY_LEFT
    };
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_input_action(&browser, &event) ==
        ACTION_FILE_BROWSER_PARENT);
    TEDIT_TEST_BROWSER_CHECK(
        test_file_browser_find(&browser, "sub", &index));
    tedit_file_browser_select(&browser, index);
    event.key = TEDIT_KEY_RIGHT;
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_input_action(&browser, &event) ==
        ACTION_FILE_BROWSER_ACTIVATE);
    event = (TeditInputEvent){
        .type = TEDIT_INPUT_MOUSE, .mouse_pressed = true,
        .mouse_x = browser.layout.accept_button.x,
        .mouse_y = browser.layout.accept_button.y
    };
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_input_action(&browser, &event) ==
        ACTION_FILE_BROWSER_ACTIVATE);
    event.mouse_x = browser.layout.parent_button.x;
    event.mouse_y = browser.layout.parent_button.y;
    TEDIT_TEST_BROWSER_CHECK(
        tedit_file_browser_input_action(&browser, &event) ==
        ACTION_FILE_BROWSER_PARENT);

    ok = true;
done:
    tedit_renderer_destroy(&renderer);
    tedit_file_browser_destroy(&browser);
    if (hidden[0] != '\0') (void)unlink(hidden);
    if (alpha[0] != '\0') (void)unlink(alpha);
    if (subdirectory[0] != '\0') (void)rmdir(subdirectory);
    (void)rmdir(directory);
#undef TEDIT_TEST_BROWSER_CHECK
    return ok;
}
