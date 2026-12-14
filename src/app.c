#include "tedit/app.h"
#include "tedit/editor_ui.h"
#include "tedit/plugin_trust.h"
#include "tedit/unicode.h"
#include "tedit/poll.h"

#include <errno.h>
#include <fcntl.h>
#ifndef _WIN32
#include <signal.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    TEDIT_POLL_TIMEOUT_MS = 50, TEDIT_INPUT_READ_CAPACITY = 4096,
    TEDIT_SCROLL_STEP_BYTES = 32, TEDIT_CLIPBOARD_MAX_BYTES = 64U * 1024U * 1024U
};

static TeditTab *tedit_app_active_tab(TeditApp *app) {
    return app != NULL && app->active_tab < app->tab_count ? &app->tabs[app->active_tab] : NULL;
}

/* Terminal history is measured in rendered rows; HEX history uses RX bytes. */
static size_t tedit_app_scroll_limit(const TeditTab *tab) {
    int rows;
    size_t visible, take;
    if (tab == NULL) return 0U;
    if (!tab->ui.hex_open) return tab->emulator.history_length;
    rows = tab->ui.layout.terminal.height - 4;
    if (rows <= 0) return 0U;
    visible = (size_t)rows * 16U;
    if (visible > 256U) visible = 256U;
    take = tab->serial.rx.length < visible ? tab->serial.rx.length : visible;
    return tab->serial.rx.length - take;
}

static void tedit_app_unload_plugins(TeditApp *app) {
    size_t index;
    if (app == NULL) return;
    for (index = 0U; index < app->syntax_plugin_count; index++) {
        tedit_syntax_plugin_unload(&app->syntax_plugins[index]);
    }
    app->syntax_plugin_count = 0U;
}

static bool tedit_app_plugin_identity_same(
    const TeditSyntaxPluginIdentity *left,
    const TeditSyntaxPluginIdentity *right) {
    return left->device == right->device && left->inode == right->inode &&
           left->size == right->size &&
           left->mtime_seconds == right->mtime_seconds &&
           left->mtime_nanoseconds == right->mtime_nanoseconds &&
           strcmp(left->real_path, right->real_path) == 0;
}

static void tedit_app_load_persistent_plugins(TeditApp *app) {
    char paths[TEDIT_PLUGIN_PATH_CAPACITY]
              [TEDIT_SYNTAX_PLUGIN_PATH_CAPACITY];
    char error[TEDIT_APP_ERROR_CAPACITY];
    size_t path_count = 0U;
    size_t path_index;
    if (!tedit_plugin_registry_list(
            paths, TEDIT_PLUGIN_PATH_CAPACITY, &path_count,
            error, sizeof(error))) {
        (void)fprintf(
            stderr, "TEDIT persistent plugins: %s\n",
            error[0] != '\0' ? error : "cannot read plugin registry");
        return;
    }
    for (path_index = 0U; path_index < path_count; path_index++) {
        TeditSyntaxPluginIdentity identity;
        TeditSyntaxPlugin plugin;
        bool trusted = false;
        bool duplicate = false;
        size_t loaded_index;
        error[0] = '\0';
        if (!tedit_syntax_plugin_inspect(
                paths[path_index], &identity, error, sizeof(error))) {
            (void)fprintf(
                stderr, "%s: persistent plugin unavailable: %s\n",
                paths[path_index],
                error[0] != '\0' ? error : "inspection failed");
            continue;
        }
        if (!tedit_plugin_trust_contains(
                &identity, &trusted, error, sizeof(error))) {
            (void)fprintf(
                stderr, "%s: cannot verify persistent plugin trust: %s\n",
                paths[path_index],
                error[0] != '\0' ? error : "trust lookup failed");
            continue;
        }
        if (!trusted) {
            (void)fprintf(
                stderr,
                "%s: persistent plugin changed or is no longer trusted; "
                "load it manually to approve the current file.\n",
                paths[path_index]);
            continue;
        }
        for (loaded_index = 0U;
             loaded_index < app->syntax_plugin_count;
             loaded_index++) {
            if (tedit_app_plugin_identity_same(
                    &identity,
                    &app->syntax_plugins[loaded_index].identity) ||
                strcmp(
                    identity.real_path,
                    app->syntax_plugins[
                        loaded_index].identity.real_path) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;
        if (app->syntax_plugin_count >=
            TEDIT_PLUGIN_PATH_CAPACITY) {
            (void)fprintf(
                stderr,
                "TEDIT persistent plugin limit reached (%u); "
                "remaining plugins were not loaded.\n",
                (unsigned)TEDIT_PLUGIN_PATH_CAPACITY);
            return;
        }
        memset(&plugin, 0, sizeof(plugin));
        if (!tedit_syntax_plugin_load_identity(
                &identity, &plugin, error, sizeof(error)) ||
            !tedit_app_plugin_identity_same(
                &identity, &plugin.identity)) {
            if (plugin.loaded) tedit_syntax_plugin_unload(&plugin);
            (void)fprintf(
                stderr, "%s: persistent plugin load failed: %s\n",
                paths[path_index],
                error[0] != '\0' ? error :
                "file changed during loading");
            continue;
        }
        for (loaded_index = 0U;
             loaded_index < app->syntax_plugin_count;
             loaded_index++) {
            if (strcmp(
                    plugin.id,
                    app->syntax_plugins[loaded_index].id) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            (void)fprintf(
                stderr,
                "%s: persistent plugin ID %.31s is already loaded; "
                "skipping duplicate.\n",
                paths[path_index], plugin.id);
            tedit_syntax_plugin_unload(&plugin);
            continue;
        }
        app->syntax_plugins[app->syntax_plugin_count] = plugin;
        app->syntax_plugin_count++;
    }
}

static bool tedit_app_plugin_confirmation(
    const TeditSyntaxPluginIdentity *identity, bool *approved,
    char *error, size_t error_capacity) {
    uint8_t answer[64];
    ssize_t count;
    bool trusted = false;
    *approved = false;
    error[0] = '\0';
    if (tedit_plugin_trust_contains(identity, &trusted, error, error_capacity) &&
        trusted) {
        if (!tedit_plugin_registry_add(
                identity, error, error_capacity)) {
            return false;
        }
        *approved = true;
        return true;
    }
    if (!isatty(STDIN_FILENO)) {
        (void)snprintf(error, error_capacity,
                       "Native plugin approval requires an interactive terminal.");
        return false;
    }
    (void)fprintf(
        stderr,
        "\nTEDIT native syntax plugin warning:\n"
        "  %s\n"
        "This shared object can execute arbitrary code inside TEDIT.\n"
        "[O] Trust Once  [A] Always trust and auto-load this exact file  [C] Cancel: ",
        identity->real_path);
    (void)fflush(stderr);
    do {
        count = read(STDIN_FILENO, answer, sizeof(answer));
    } while (count < 0 && errno == EINTR);
    if (count <= 0) {
        (void)snprintf(error, error_capacity, "Native plugin approval was not received.");
        return false;
    }
    {
        size_t index;
        uint8_t choice = 0U;
        for (index = 0U; index < (size_t)count; index++) {
            if (answer[index] != (uint8_t)' ' && answer[index] != (uint8_t)'\t' &&
                answer[index] != (uint8_t)'\r' && answer[index] != (uint8_t)'\n') {
                choice = answer[index]; break;
            }
        }
        if (choice == (uint8_t)'o' || choice == (uint8_t)'O') {
            *approved = true; return true;
        }
        if (choice == (uint8_t)'a' || choice == (uint8_t)'A') {
            if (!tedit_plugin_trust_add(
                    identity, error, error_capacity) ||
                !tedit_plugin_registry_add(
                    identity, error, error_capacity)) {
                return false;
            }
            *approved = true; return true;
        }
        if (choice == (uint8_t)'c' || choice == (uint8_t)'C') return true;
    }
    (void)snprintf(error, error_capacity,
                   "Plugin approval must be Trust Once, Always, or Cancel.");
    return false;
}

static bool tedit_app_resize_emulators(TeditApp *app) {
    int columns, rows;
    size_t index;
    if (app == NULL) return false;
    columns = app->terminal.columns - 6;
    rows = app->terminal.rows - 7;
    if (columns <= 0 || rows <= 0) return false;
    for (index = 0U; index < app->tab_count; index++) {
        if (app->tabs[index].kind == TEDIT_TAB_SERIAL) {
            if (!tedit_terminal_emulator_resize(&app->tabs[index].emulator, columns, rows)) return false;
            if (!app->tabs[index].ui.hex_open) {
                app->tabs[index].ui.scroll_offset = app->tabs[index].emulator.view_offset;
            }
        }
    }
    return true;
}

static void tedit_app_copy_ports_to_tab(const TeditApp *app, TeditTab *tab) {
    char selected[TEDIT_SERIAL_PATH_CAPACITY];
    size_t index;
    if (app == NULL || tab == NULL || tab->kind != TEDIT_TAB_SERIAL) return;
    selected[0] = '\0';
    if (tab->ui.selected_port < tab->ui.port_count) {
        (void)snprintf(selected, sizeof(selected), "%s", tab->ui.ports[tab->ui.selected_port]);
    }
    memcpy(tab->ui.ports, app->ports, sizeof(app->ports));
    tab->ui.port_count = app->port_count;
    tab->ui.selected_port = 0U;
    for (index = 0U; index < tab->ui.port_count; index++) {
        if (strcmp(selected, tab->ui.ports[index]) == 0) { tab->ui.selected_port = index; break; }
    }
}

static bool tedit_app_tab_init(TeditApp *app, TeditTab *tab, unsigned id) {
    int result;
    if (app == NULL || tab == NULL) return false;
    memset(tab, 0, sizeof(*tab));
    tab->id = id; tab->kind = TEDIT_TAB_SERIAL; tab->log_fd = -1;
    result = snprintf(tab->title, sizeof(tab->title), "Terminal %u", id);
    if (result < 0 || (size_t)result >= sizeof(tab->title)) return false;
    tedit_ui_init(&tab->ui); tedit_serial_init(&tab->serial);
    if (!tedit_terminal_emulator_init(&tab->emulator, app->terminal.columns > 6 ? app->terminal.columns - 6 : 80,
                                       app->terminal.rows > 7 ? app->terminal.rows - 7 : 24)) {
        tedit_serial_destroy(&tab->serial);
        return false;
    }
    tedit_app_copy_ports_to_tab(app, tab);
    return true;
}

static const char *tedit_app_basename(const char *path) {
    const char *slash;
    if (path == NULL || path[0] == '\0') return "Untitled";
    slash = strrchr(path, '/');
    return slash != NULL && slash[1] != '\0' ? slash + 1 : path;
}

static void tedit_app_apply_syntax(TeditApp *app, TeditTab *tab) {
    uint8_t first_line[256];
    size_t first_length, index;
    const char *path;
    if (app == NULL || tab == NULL || tab->kind != TEDIT_TAB_TEXT_EDITOR) return;
    first_length = tedit_document_line_end(&tab->editor.document, 0U);
    if (first_length > sizeof(first_line)) first_length = sizeof(first_line);
    if (first_length > 0U) {
        (void)tedit_document_copy(&tab->editor.document, 0U, first_line, first_length);
    }
    path = tab->editor.file.has_path ? tab->editor.file.display_path : NULL;
    tab->editor.syntax_plugin = NULL;
    for (index = 0U; index < app->syntax_plugin_count; index++) {
        if (tedit_syntax_plugin_matches(&app->syntax_plugins[index], path,
                                         first_line, first_length)) {
            tab->editor.syntax_plugin = &app->syntax_plugins[index];
            tab->editor.syntax_enabled = true;
            tab->editor.syntax_valid_lines = 0U;
            tab->editor.syntax_document_state = UINT64_MAX;
            return;
        }
    }
    for (index = 0U; index < app->syntax_definition_count; index++) {
        if (tedit_syntax_definition_matches(&app->syntax_definitions[index], path,
                                             first_line, first_length)) {
            tab->editor.syntax = app->syntax_definitions[index];
            tab->editor.syntax_enabled = true;
            tab->editor.syntax_valid_lines = 0U;
            tab->editor.syntax_document_state = UINT64_MAX;
            return;
        }
    }
    tab->editor.syntax_enabled = tedit_syntax_detect(path, first_line, first_length,
                                                       &tab->editor.syntax);
    tab->editor.syntax_valid_lines = 0U;
    tab->editor.syntax_document_state = UINT64_MAX;
}

static bool tedit_app_set_syntax(TeditApp *app, TeditTab *tab,
                                  const char *name) {
    size_t index;
    if (tab->kind != TEDIT_TAB_TEXT_EDITOR || name == NULL) return false;
    tab->editor.syntax_plugin = NULL;
    if (strcmp(name, "auto") == 0) {
        tedit_app_apply_syntax(app, tab); return true;
    }
    if (strcmp(name, "none") == 0 || strcmp(name, "off") == 0) {
        tab->editor.syntax_enabled = false;
    } else if (strcmp(name, "c") == 0) {
        tedit_syntax_builtin_c(&tab->editor.syntax);
        tab->editor.syntax_enabled = true;
    } else if (strcmp(name, "cpp") == 0 || strcmp(name, "c++") == 0) {
        tedit_syntax_builtin_cpp(&tab->editor.syntax);
        tab->editor.syntax_enabled = true;
    } else if (strcmp(name, "python") == 0 || strcmp(name, "py") == 0) {
        tedit_syntax_builtin_python(&tab->editor.syntax);
        tab->editor.syntax_enabled = true;
    } else if (strcmp(name, "markdown") == 0 || strcmp(name, "md") == 0) {
        tedit_syntax_builtin_markdown(&tab->editor.syntax);
        tab->editor.syntax_enabled = true;
    } else {
        for (index = 0U; index < app->syntax_plugin_count; index++) {
            if (strcmp(name, app->syntax_plugins[index].id) == 0) {
                tab->editor.syntax_plugin = &app->syntax_plugins[index];
                tab->editor.syntax_enabled = true;
                break;
            }
        }
        if (index == app->syntax_plugin_count) {
            for (index = 0U; index < app->syntax_definition_count; index++) {
                if (strcmp(name, app->syntax_definitions[index].id) == 0) {
                    tab->editor.syntax = app->syntax_definitions[index];
                    tab->editor.syntax_enabled = true;
                    break;
                }
            }
            if (index == app->syntax_definition_count) return false;
        }
    }
    tab->editor.syntax_valid_lines = 0U;
    tab->editor.syntax_document_state = UINT64_MAX;
    return true;
}

static bool tedit_app_editor_tab_init(TeditTab *tab, unsigned id, TeditEditorKind kind,
                                       const uint8_t *text, size_t length, bool dirty) {
    int result;
    if (tab == NULL) return false;
    memset(tab, 0, sizeof(*tab));
    tab->id = id;
    tab->kind = kind == TEDIT_EDITOR_HEX ? TEDIT_TAB_HEX_EDITOR : TEDIT_TAB_TEXT_EDITOR;
    tedit_ui_init(&tab->ui);
    tedit_editor_init(&tab->editor, kind);
    if (kind == TEDIT_EDITOR_TEXT && !tedit_editor_new_text(&tab->editor, text, length, dirty)) {
        tedit_editor_destroy(&tab->editor); return false;
    }
    if (kind == TEDIT_EDITOR_HEX && !tedit_document_set(&tab->editor.document, text, length)) {
        tedit_editor_destroy(&tab->editor); return false;
    }
    result = snprintf(tab->title, sizeof(tab->title), "%s %u",
                      kind == TEDIT_EDITOR_HEX ? "HEX" : "Text", id);
    if (result < 0 || (size_t)result >= sizeof(tab->title)) {
        tedit_editor_destroy(&tab->editor); return false;
    }
    (void)snprintf(tab->ui.status, sizeof(tab->ui.status), "Editor ready.");
    return true;
}

static bool tedit_app_file_tab_init(TeditTab *tab, unsigned id, const char *path,
                                     const char *encoding, char *error, size_t error_capacity,
                                     TeditFileResult *load_result) {
    TeditFileResult result;
    if (!tedit_app_editor_tab_init(tab, id, TEDIT_EDITOR_TEXT, NULL, 0U, false)) return false;
    result = tedit_editor_open(&tab->editor, path, encoding, error, error_capacity);
    if (result == TEDIT_FILE_OK) {
        const char *base = tedit_app_basename(path);
        tab->kind = tab->editor.kind == TEDIT_EDITOR_HEX ?
                    TEDIT_TAB_HEX_EDITOR : TEDIT_TAB_TEXT_EDITOR;
        (void)snprintf(tab->title, sizeof(tab->title), "%.48s", base);
    } else if (result == TEDIT_FILE_IO_ERROR) {
        struct stat status;
        if (stat(path, &status) != 0 && errno == ENOENT &&
            tedit_file_prepare_new(path, &tab->editor.file, error, error_capacity) == TEDIT_FILE_OK) {
            const char *base = tedit_app_basename(path);
            (void)snprintf(tab->title, sizeof(tab->title), "%.48s", base);
            result = TEDIT_FILE_OK;
            tedit_editor_set_status(&tab->editor, "New file; it will be created on save.");
        }
    } else if (result == TEDIT_FILE_NEEDS_ENCODING) {
        (void)snprintf(tab->editor.pending_path, sizeof(tab->editor.pending_path), "%s", path);
        tab->editor.modal = TEDIT_EDITOR_MODAL_ENCODING;
        tab->editor.input[0] = '\0'; tab->editor.input_length = 0U; tab->editor.input_cursor = 0U;
        (void)snprintf(tab->title, sizeof(tab->title), "%.48s", tedit_app_basename(path));
    }
    if (load_result != NULL) *load_result = result;
    if (result != TEDIT_FILE_OK && result != TEDIT_FILE_NEEDS_ENCODING) {
        tedit_editor_destroy(&tab->editor); memset(tab, 0, sizeof(*tab)); return false;
    }
    return true;
}

static void tedit_app_tab_destroy(TeditTab *tab) {
    if (tab == NULL) return;
    if (tab->kind == TEDIT_TAB_SERIAL) {
        if (tab->log_fd >= 0) (void)close(tab->log_fd);
        tab->log_fd = -1; tab->ui.logging_enabled = false;
        tedit_serial_destroy(&tab->serial);
        tedit_terminal_emulator_destroy(&tab->emulator);
    } else {
        tedit_editor_destroy(&tab->editor);
    }
    memset(tab, 0, sizeof(*tab));
}

static TeditFocus tedit_app_focus_step(const TeditTab *tab, int direction) {
    TeditFocus focus = tab->ui.focus;
    unsigned attempts;
    for (attempts = 0U; attempts < TEDIT_FOCUS_COUNT; attempts++) {
        focus = direction > 0 ? (TeditFocus)((focus + 1) % TEDIT_FOCUS_COUNT)
                              : (focus == TEDIT_FOCUS_PORTS ? TEDIT_FOCUS_COUNT - 1 : (TeditFocus)(focus - 1));
        if (focus != TEDIT_FOCUS_SEND || tab->ui.ports_open) return focus;
    }
    return tab->ui.focus;
}

static bool tedit_app_log_write_all(int fd, const uint8_t *data, size_t length) {
    while (length > 0U) {
        ssize_t written = write(fd, data, length);
        if (written > 0) { data += (size_t)written; length -= (size_t)written; }
        else if (written < 0 && errno == EINTR) continue;
        else return false;
    }
    return true;
}

/*
 * Text HEX records: one "RX "/"TX " line per 512 bytes, so a full 4096-byte
 * read is logged completely instead of being cut at the line buffer.
 */
bool tedit_app_capture_log_hex(int fd, const char *direction, const uint8_t *data, size_t length) {
    enum { TEDIT_LOG_HEX_BYTES_PER_LINE = 512 };
    static const char digits[] = "0123456789ABCDEF";
    char line[4U + 3U * TEDIT_LOG_HEX_BYTES_PER_LINE + 1U];
    size_t offset = 0U;
    if (fd < 0 || direction == NULL || (data == NULL && length > 0U)) return false;
    while (offset < length) {
        size_t take = length - offset < TEDIT_LOG_HEX_BYTES_PER_LINE ?
                      length - offset : TEDIT_LOG_HEX_BYTES_PER_LINE;
        size_t index, used = 0U;
        line[used++] = direction[0] == 'R' ? 'R' : 'T';
        line[used++] = 'X';
        line[used++] = ' ';
        for (index = 0U; index < take; index++) {
            uint8_t byte = data[offset + index];
            line[used++] = digits[byte >> 4U];
            line[used++] = digits[byte & 0x0fU];
            line[used++] = ' ';
        }
        line[used++] = '\n';
        if (!tedit_app_log_write_all(fd, (const uint8_t *)line, used)) return false;
        offset += take;
    }
    return true;
}

static void tedit_app_log_bytes(TeditTab *tab, const char *direction, const uint8_t *data, size_t length) {
    if (tab == NULL || tab->log_fd < 0 || data == NULL || length == 0U) return;
    if (tab->ui.log_raw) {
        uint8_t header[5];
        uint32_t record_length = length > UINT32_MAX ? UINT32_MAX : (uint32_t)length;
        header[0] = direction[0] == 'R' ? (uint8_t)'R' : (uint8_t)'T';
        header[1] = (uint8_t)(record_length >> 24U); header[2] = (uint8_t)(record_length >> 16U);
        header[3] = (uint8_t)(record_length >> 8U); header[4] = (uint8_t)record_length;
        (void)tedit_app_log_write_all(tab->log_fd, header, sizeof(header));
        (void)tedit_app_log_write_all(tab->log_fd, data, length);
        return;
    }
    (void)tedit_app_capture_log_hex(tab->log_fd, direction, data, length);
}

static void tedit_app_receive_serial(void *context, const uint8_t *data, size_t length) {
    TeditTab *tab = context;
    if (tab == NULL || data == NULL || length == 0U) return;
    /* scroll_offset is measured from the live end of the RX ring.  Preserve
     * the inspected position while new bytes arrive instead of letting the
     * detached view drift back toward live output. */
    if (tab->ui.hex_open && !tab->ui.follow && tab->ui.scroll_offset > 0U) {
        size_t limit = tedit_app_scroll_limit(tab);
        size_t remaining = limit > tab->ui.scroll_offset ?
                           limit - tab->ui.scroll_offset : 0U;
        tab->ui.scroll_offset += length < remaining ? length : remaining;
    }
    tedit_terminal_emulator_feed(&tab->emulator, data, length);
    if (!tab->ui.hex_open) tab->ui.scroll_offset = tab->emulator.view_offset;
    tedit_app_log_bytes(tab, "RX", data, length);
}

/*
 * Opens (appends to) a capture log without following symlinks or blocking on
 * a FIFO, and accepts only a regular file owned by this user.  New files are
 * created 0600.
 */
int tedit_app_capture_log_open(const char *path) {
    struct stat status;
    int fd, saved;
    if (path == NULL) return -1;
    fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK, 0600);
    if (fd < 0) return -1;
    if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode)) goto reject;
#ifndef _WIN32
    if (status.st_uid != geteuid()) { errno = EPERM; goto reject; }
    {
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) != 0) goto reject;
    }
#endif
    return fd;
reject:
    saved = errno == 0 ? EINVAL : errno;
    (void)close(fd);
    errno = saved;
    return -1;
}

static bool tedit_app_log_open(TeditTab *tab) {
    char filename[64];
    int result, fd;
    if (tab == NULL) return false;
    result = snprintf(filename, sizeof(filename), "tedit-capture-tab-%u.log", tab->id);
    if (result < 0 || (size_t)result >= sizeof(filename)) return false;
    fd = tedit_app_capture_log_open(filename);
    if (fd < 0) return false;
    tab->log_fd = fd;
    return true;
}

static void tedit_app_apply_config(TeditTab *tab, const TeditSerialConfig *candidate) {
    char error[160];
    if (tab->serial.fd >= 0 && !tedit_serial_reconfigure(&tab->serial, candidate, error, sizeof(error))) {
        tedit_ui_set_status(&tab->ui, error);
    } else {
        tab->serial.config = *candidate;
        tedit_ui_set_status(&tab->ui, tab->serial.fd >= 0 ? "Serial settings applied." : "Settings will apply on connect.");
    }
}

static void tedit_app_apply_settings(TeditTab *tab, int direction) {
    static const unsigned baud_rates[] = { 50U, 75U, 110U, 134U, 150U, 200U, 300U, 600U, 1200U, 1800U,
                                           2400U, 4800U, 9600U, 19200U, 38400U, 57600U, 115200U, 230400U,
                                           460800U, 921600U };
    TeditSerialConfig candidate = tab->serial.config;
    size_t index;
    if (tab->ui.setting_index == 6U) {
        (void)direction; tab->ui.wrap_text = !tab->ui.wrap_text;
        tedit_ui_set_status(&tab->ui, tab->ui.wrap_text ? "Text wrap enabled." : "Text wrap disabled.");
        return;
    }
    if (tab->ui.setting_index == 7U) {
        (void)direction;
        tab->ui.cursor_style = tab->ui.cursor_style == TEDIT_CURSOR_BLOCK ? TEDIT_CURSOR_UNDERLINE : TEDIT_CURSOR_BLOCK;
        tedit_ui_set_status(&tab->ui, tab->ui.cursor_style == TEDIT_CURSOR_UNDERLINE ? "Input cursor: underline." : "Input cursor: block.");
        return;
    }
    switch (tab->ui.setting_index) {
    case 0U:
        for (index = 0U; index < sizeof(baud_rates) / sizeof(baud_rates[0]); index++) if (baud_rates[index] == candidate.baud_rate) break;
        if (index == sizeof(baud_rates) / sizeof(baud_rates[0])) index = 0U;
        else if (direction > 0) index = (index + 1U) % (sizeof(baud_rates) / sizeof(baud_rates[0]));
        else index = index == 0U ? sizeof(baud_rates) / sizeof(baud_rates[0]) - 1U : index - 1U;
        candidate.baud_rate = baud_rates[index]; break;
    case 1U: candidate.data_bits = direction > 0 ? (candidate.data_bits == 8U ? 5U : candidate.data_bits + 1U) : (candidate.data_bits == 5U ? 8U : candidate.data_bits - 1U); break;
    case 2U: candidate.parity = direction > 0 ? (candidate.parity == TEDIT_PARITY_ODD ? TEDIT_PARITY_NONE : (TeditParity)(candidate.parity + 1)) : (candidate.parity == TEDIT_PARITY_NONE ? TEDIT_PARITY_ODD : (TeditParity)(candidate.parity - 1)); break;
    case 3U: candidate.stop_bits = candidate.stop_bits == 1U ? 2U : 1U; break;
    case 4U: candidate.flow_control = direction > 0 ? (candidate.flow_control == TEDIT_FLOW_HARDWARE ? TEDIT_FLOW_NONE : (TeditFlowControl)(candidate.flow_control + 1)) : (candidate.flow_control == TEDIT_FLOW_NONE ? TEDIT_FLOW_HARDWARE : (TeditFlowControl)(candidate.flow_control - 1)); break;
    case 5U: candidate.dtr = !candidate.dtr; candidate.rts = !candidate.rts; break;
    default: return;
    }
    tedit_app_apply_config(tab, &candidate);
}

static unsigned tedit_app_current_setting_choice(const TeditTab *tab) {
    static const unsigned baud_rates[] = { 50U, 75U, 110U, 134U, 150U, 200U, 300U, 600U, 1200U, 1800U,
                                           2400U, 4800U, 9600U, 19200U, 38400U, 57600U, 115200U, 230400U,
                                           460800U, 921600U };
    size_t index;
    switch (tab->ui.setting_index) {
    case 0U:
        for (index = 0U; index < sizeof(baud_rates) / sizeof(baud_rates[0]); index++) if (baud_rates[index] == tab->serial.config.baud_rate) return (unsigned)index;
        return (unsigned)(sizeof(baud_rates) / sizeof(baud_rates[0]));
    case 1U: return tab->serial.config.data_bits >= 5U && tab->serial.config.data_bits <= 8U ? tab->serial.config.data_bits - 5U : 3U;
    case 2U: return (unsigned)tab->serial.config.parity;
    case 3U: return tab->serial.config.stop_bits == 2U ? 1U : 0U;
    case 4U: return (unsigned)tab->serial.config.flow_control;
    case 5U: return (tab->serial.config.dtr ? 1U : 0U) | (tab->serial.config.rts ? 2U : 0U);
    case 6U: return tab->ui.wrap_text ? 0U : 1U;
    case 7U: return tab->ui.cursor_style == TEDIT_CURSOR_UNDERLINE ? 1U : 0U;
    default: return 0U;
    }
}

static void tedit_app_apply_setting_choice(TeditTab *tab) {
    static const unsigned baud_rates[] = { 50U, 75U, 110U, 134U, 150U, 200U, 300U, 600U, 1200U, 1800U,
                                           2400U, 4800U, 9600U, 19200U, 38400U, 57600U, 115200U, 230400U,
                                           460800U, 921600U };
    TeditSerialConfig candidate = tab->serial.config;
    switch (tab->ui.setting_index) {
    case 0U:
        if (tab->ui.setting_choice >= sizeof(baud_rates) / sizeof(baud_rates[0])) {
            tab->ui.settings_choice_open = false; tab->ui.custom_baud_open = true;
            tab->ui.custom_baud_length = (size_t)snprintf(tab->ui.custom_baud, sizeof(tab->ui.custom_baud), "%u", candidate.baud_rate);
            if (tab->ui.custom_baud_length >= sizeof(tab->ui.custom_baud)) tab->ui.custom_baud_length = sizeof(tab->ui.custom_baud) - 1U;
            return;
        }
        candidate.baud_rate = baud_rates[tab->ui.setting_choice]; break;
    case 1U: candidate.data_bits = 5U + tab->ui.setting_choice % 4U; break;
    case 2U: candidate.parity = (TeditParity)(tab->ui.setting_choice % 3U); break;
    case 3U: candidate.stop_bits = 1U + tab->ui.setting_choice % 2U; break;
    case 4U: candidate.flow_control = (TeditFlowControl)(tab->ui.setting_choice % 3U); break;
    case 5U: candidate.dtr = (tab->ui.setting_choice & 1U) != 0U; candidate.rts = (tab->ui.setting_choice & 2U) != 0U; break;
    case 6U: tab->ui.wrap_text = tab->ui.setting_choice == 0U; tedit_ui_set_status(&tab->ui, tab->ui.wrap_text ? "Text wrap enabled." : "Text wrap disabled."); return;
    case 7U:
        tab->ui.cursor_style = tab->ui.setting_choice == 1U ? TEDIT_CURSOR_UNDERLINE : TEDIT_CURSOR_BLOCK;
        tedit_ui_set_status(&tab->ui, tab->ui.cursor_style == TEDIT_CURSOR_UNDERLINE ? "Input cursor: underline." : "Input cursor: block.");
        return;
    default: return;
    }
    tedit_app_apply_config(tab, &candidate);
}

static void tedit_app_apply_custom_baud(TeditTab *tab) {
    TeditSerialConfig candidate = tab->serial.config;
    size_t index;
    unsigned baud = 0U;
    if (tab->ui.custom_baud_length == 0U) { tedit_ui_set_status(&tab->ui, "Enter a custom baud rate."); return; }
    for (index = 0U; index < tab->ui.custom_baud_length; index++) {
        unsigned digit;
        if (tab->ui.custom_baud[index] < '0' || tab->ui.custom_baud[index] > '9') { tedit_ui_set_status(&tab->ui, "Custom baud must contain digits only."); return; }
        digit = (unsigned)(tab->ui.custom_baud[index] - '0');
        if (baud > (4000000U - digit) / 10U) { tedit_ui_set_status(&tab->ui, "Custom baud must be between 1 and 4000000."); return; }
        baud = baud * 10U + digit;
    }
    candidate.baud_rate = baud;
    if (!tedit_serial_config_valid(&candidate)) { tedit_ui_set_status(&tab->ui, "This platform does not support that baud rate."); return; }
    tedit_app_apply_config(tab, &candidate); tab->ui.custom_baud_open = false;
}

static int tedit_app_hex_value(char character) {
    if (character >= '0' && character <= '9') return character - '0';
    if (character >= 'a' && character <= 'f') return character - 'a' + 10;
    if (character >= 'A' && character <= 'F') return character - 'A' + 10;
    return -1;
}

static bool tedit_app_queue_hex(TeditTab *tab, char *error, size_t error_capacity) {
    uint8_t bytes[512]; size_t byte_count = 0U, index = 0U; int high = -1;
    while (index < tab->ui.hex_editor_length) {
        char character = tab->ui.hex_editor[index++]; int value;
        if (character == '0' && index < tab->ui.hex_editor_length && (tab->ui.hex_editor[index] == 'x' || tab->ui.hex_editor[index] == 'X') && high < 0) { index++; continue; }
        if (character == ' ' || character == '\t' || character == '\r' || character == '\n' || character == ',') continue;
        value = tedit_app_hex_value(character);
        if (value < 0) { (void)snprintf(error, error_capacity, "Invalid HEX character: %c", character); return false; }
        if (high < 0) high = value;
        else { if (byte_count == sizeof(bytes)) { (void)snprintf(error, error_capacity, "HEX input exceeds %zu bytes.", sizeof(bytes)); return false; } bytes[byte_count++] = (uint8_t)((unsigned)high << 4U | (unsigned)value); high = -1; }
    }
    if (high >= 0) { (void)snprintf(error, error_capacity, "HEX input has an odd number of digits."); return false; }
    if (byte_count == 0U) { (void)snprintf(error, error_capacity, "No HEX bytes to send."); return false; }
    if (!tedit_serial_queue(&tab->serial, bytes, byte_count)) { (void)snprintf(error, error_capacity, "Transmit queue is full."); return false; }
    tedit_app_log_bytes(tab, "TX", bytes, byte_count);
    return true;
}

static void tedit_app_refresh_ports(TeditApp *app) {
    size_t index;
    app->port_count = tedit_serial_discover(app->ports, TEDIT_SERIAL_PORT_CAPACITY);
    for (index = 0U; index < app->tab_count; index++) {
        if (app->tabs[index].kind == TEDIT_TAB_SERIAL) {
            tedit_app_copy_ports_to_tab(app, &app->tabs[index]);
        }
    }
}

static void tedit_app_close_tab(TeditApp *app, size_t index) {
    size_t move;
    if (app->tab_count <= 1U || index >= app->tab_count) return;
    tedit_app_tab_destroy(&app->tabs[index]);
    for (move = index; move + 1U < app->tab_count; move++) app->tabs[move] = app->tabs[move + 1U];
    memset(&app->tabs[app->tab_count - 1U], 0, sizeof(app->tabs[0]));
    app->tab_count--;
    if (app->active_tab > index) app->active_tab--;
    else if (app->active_tab >= app->tab_count) app->active_tab = app->tab_count - 1U;
    tedit_ui_set_status(&tedit_app_active_tab(app)->ui, "Tab closed.");
}

static bool tedit_app_update_selection(TeditTab *tab, bool begin) {
    size_t start, end;
    int x, y;
    if (tab == NULL) return false;
    x = tab->ui.selection_mouse_x - tab->ui.layout.terminal.x - 2;
    y = tab->ui.selection_mouse_y - tab->ui.layout.terminal.y - 2;
    if (tab->ui.hex_open || x < 0 || y < 0 ||
        x >= tab->emulator.columns || y >= tab->emulator.rows) {
        if (begin) tab->ui.selection_active = false;
        return false;
    }
    start = (size_t)y * (size_t)tab->emulator.columns + (size_t)x;
    end = start + 1U;
    if (begin) {
        tab->ui.selection_anchor_start = start;
        tab->ui.selection_anchor_end = end;
        tab->ui.selection_start = start;
        tab->ui.selection_end = end;
        tab->ui.selection_active = true;
        return true;
    }
    if (!tab->ui.selection_active) return false;
    if (start != tab->ui.selection_anchor_start || end != tab->ui.selection_anchor_end) tab->ui.selection_moved = true;
    tab->ui.selection_start = start < tab->ui.selection_anchor_start ? start : tab->ui.selection_anchor_start;
    tab->ui.selection_end = end > tab->ui.selection_anchor_end ? end : tab->ui.selection_anchor_end;
    return true;
}

static bool tedit_app_clipboard_set(TeditApp *app, const uint8_t *data, size_t length,
                                     bool is_binary, bool publish_system) {
    uint8_t *copy;
    if (app == NULL || (data == NULL && length != 0U) || length > TEDIT_CLIPBOARD_MAX_BYTES) {
        return false;
    }
    if (length > app->clipboard.capacity) {
        copy = realloc(app->clipboard.data, length);
        if (copy == NULL) return false;
        app->clipboard.data = copy; app->clipboard.capacity = length;
    }
    if (length > 0U) memcpy(app->clipboard.data, data, length);
    app->clipboard.length = length; app->clipboard.is_binary = is_binary;
    if (publish_system) {
        app->clipboard_paste_pending = false;
        (void)tedit_system_clipboard_start_copy(&app->system_clipboard,
                                                 data, length, is_binary);
        if (app->osc52_enabled) {
            (void)tedit_terminal_copy_to_clipboard(
                &app->terminal, data, length);
        }
    }
    return true;
}

static void tedit_app_copy_selection(TeditApp *app, TeditTab *tab) {
    size_t length, copied;
    uint8_t *data;
    if (app == NULL || tab == NULL) return;
    if (!tab->ui.selection_active || tab->ui.selection_end <= tab->ui.selection_start ||
        tab->ui.selection_end > tab->emulator.cell_count) {
        tedit_ui_set_status(&tab->ui, "Select terminal text before copying.");
        return;
    }
    length = (tab->ui.selection_end - tab->ui.selection_start) * 5U;
    if (length > TEDIT_CLIPBOARD_MAX_BYTES) {
        tedit_ui_set_status(&tab->ui, "Selection exceeds the 64 MiB clipboard limit."); return;
    }
    data = malloc(length);
    if (data == NULL) { tedit_ui_set_status(&tab->ui, "Cannot allocate clipboard."); return; }
    copied = 0U;
    for (size_t position = tab->ui.selection_start; position < tab->ui.selection_end; position++) {
        int x = (int)(position % (size_t)tab->emulator.columns);
        int y = (int)(position / (size_t)tab->emulator.columns);
        const TeditVtCell *cell = tedit_terminal_emulator_view_cell(&tab->emulator, x, y);
        if (x == 0 && position > tab->ui.selection_start) data[copied++] = '\n';
        if (cell != NULL && cell->glyph != 0U) {
            copied += tedit_utf8_encode(cell->glyph, data + copied);
        }
    }
    if (copied == 0U || !tedit_app_clipboard_set(app, data, copied, false, true)) {
        free(data); tedit_ui_set_status(&tab->ui, "Selected text is no longer available."); return;
    }
    free(data);
    tedit_ui_set_status(&tab->ui, "Selection copied to the TEDIT clipboard.");
}

static void tedit_app_copy_editor_selection(TeditApp *app, TeditTab *tab, bool cut) {
    uint8_t *data = NULL;
    size_t length = 0U;
    if (!tedit_editor_copy_selection(&tab->editor, &data, &length)) {
        tedit_editor_set_status(&tab->editor, "Select text or bytes before copying."); return;
    }
    if (!tedit_app_clipboard_set(app, data, length,
                                  tab->editor.kind == TEDIT_EDITOR_HEX, true)) {
        free(data); tedit_editor_set_status(&tab->editor, "Selection exceeds clipboard limits."); return;
    }
    free(data);
    if (cut && !tedit_editor_delete_selection(&tab->editor)) {
        tedit_editor_set_status(&tab->editor, "Selection copied, but could not be deleted."); return;
    }
    tedit_editor_set_status(&tab->editor, cut ? "Selection cut." : "Selection copied.");
}

static bool tedit_app_add_text_tab(TeditApp *app, const uint8_t *text, size_t length,
                                    bool dirty) {
    TeditTab *tab;
    if (app->tab_count >= TEDIT_TAB_CAPACITY) return false;
    tab = &app->tabs[app->tab_count];
    if (!tedit_app_editor_tab_init(tab, app->next_tab_id++, TEDIT_EDITOR_TEXT,
                                    text, length, dirty)) return false;
    tedit_app_apply_syntax(app, tab);
    app->active_tab = app->tab_count++;
    return true;
}

static bool tedit_app_add_hex_tab(TeditApp *app) {
    TeditTab *tab;
    if (app->tab_count >= TEDIT_TAB_CAPACITY) return false;
    tab = &app->tabs[app->tab_count];
    if (!tedit_app_editor_tab_init(tab, app->next_tab_id++,
                                    TEDIT_EDITOR_HEX, NULL, 0U, false)) {
        return false;
    }
    app->active_tab = app->tab_count++;
    return true;
}

static bool tedit_app_find_open_file(TeditApp *app, const char *path,
                                      size_t *index) {
    char target[TEDIT_FILE_PATH_CAPACITY];
    size_t position;
    if (path == NULL || path[0] == '\0' ||
        realpath(path, target) == NULL) {
        return false;
    }
    for (position = 0U; position < app->tab_count; position++) {
        TeditTab *tab = &app->tabs[position];
        const char *candidate = NULL;
        char pending[TEDIT_FILE_PATH_CAPACITY];
        if (tab->kind == TEDIT_TAB_SERIAL) continue;
        if (tab->editor.file.has_path) {
            candidate = tab->editor.file.real_path;
        } else if (tab->editor.modal == TEDIT_EDITOR_MODAL_ENCODING &&
                   tab->editor.pending_path[0] != '\0' &&
                   realpath(tab->editor.pending_path, pending) != NULL) {
            candidate = pending;
        }
        if (candidate != NULL && strcmp(candidate, target) == 0) {
            if (index != NULL) *index = position;
            return true;
        }
    }
    return false;
}

static bool tedit_app_add_file_tab(TeditApp *app, const char *path, const char *encoding,
                                    char *error, size_t error_capacity) {
    TeditFileResult result;
    TeditTab *tab;
    size_t existing;
    if (app->tab_count >= TEDIT_TAB_CAPACITY) {
        (void)snprintf(error, error_capacity, "Maximum of %u tabs reached.",
                       (unsigned)TEDIT_TAB_CAPACITY);
        return false;
    }
    if (tedit_app_find_open_file(app, path, &existing)) {
        app->active_tab = existing;
        tedit_editor_set_status(
            &app->tabs[existing].editor,
            "File is already open in this tab.");
        return true;
    }
    tab = &app->tabs[app->tab_count];
    if (!tedit_app_file_tab_init(tab, app->next_tab_id++, path, encoding,
                                  error, error_capacity, &result)) return false;
    tedit_app_apply_syntax(app, tab);
    if (tab->editor.file.has_path &&
        tedit_app_find_open_file(app, tab->editor.file.real_path, &existing)) {
        tedit_app_tab_destroy(tab); app->active_tab = existing;
        tedit_editor_set_status(&app->tabs[existing].editor, "File is already open in this tab.");
        return true;
    }
    app->active_tab = app->tab_count++;
    return true;
}

static void tedit_app_continue_quit(TeditApp *app) {
    size_t index;
    for (index = 0U; index < app->tab_count; index++) {
        if (app->tabs[index].kind != TEDIT_TAB_SERIAL &&
            tedit_document_is_dirty(&app->tabs[index].editor.document)) {
            app->active_tab = index;
            app->tabs[index].editor.modal = TEDIT_EDITOR_MODAL_CLOSE_DIRTY;
            app->tabs[index].editor.close_after_save = false;
            return;
        }
    }
    app->should_quit = true;
}

static bool tedit_app_parse_size(const char *text, size_t *value) {
    size_t result = 0U, index;
    if (text == NULL || value == NULL || text[0] == '\0') return false;
    for (index = 0U; text[index] != '\0'; index++) {
        size_t digit;
        if (text[index] < '0' || text[index] > '9') return false;
        digit = (size_t)(text[index] - '0');
        if (result > (SIZE_MAX - digit) / 10U) return false;
        result = result * 10U + digit;
    }
    *value = result; return true;
}

static bool tedit_app_parse_offset(const char *text, size_t *value) {
    size_t result = 0U, index = 0U, base = 10U;
    if (text == NULL || value == NULL || text[0] == '\0') return false;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16U; index = 2U;
        if (text[index] == '\0') return false;
    }
    for (; text[index] != '\0'; index++) {
        size_t digit;
        if (text[index] >= '0' && text[index] <= '9') {
            digit = (size_t)(text[index] - '0');
        } else if (base == 16U && text[index] >= 'a' && text[index] <= 'f') {
            digit = (size_t)(text[index] - 'a') + 10U;
        } else if (base == 16U && text[index] >= 'A' && text[index] <= 'F') {
            digit = (size_t)(text[index] - 'A') + 10U;
        } else {
            return false;
        }
        if (digit >= base || result > (SIZE_MAX - digit) / base) return false;
        result = result * base + digit;
    }
    *value = result; return true;
}

static void tedit_app_editor_open_modal(TeditEditor *editor, TeditEditorModal modal,
                                         const char *initial) {
    size_t length = initial != NULL ? strlen(initial) : 0U;
    if (length >= sizeof(editor->input)) length = sizeof(editor->input) - 1U;
    editor->modal = modal;
    if (length > 0U) memcpy(editor->input, initial, length);
    editor->input[length] = '\0'; editor->input_length = length; editor->input_cursor = length;
}

static bool tedit_app_save_editor(TeditEditor *editor, bool overwrite, char *error,
                                   size_t error_capacity) {
    TeditFileResult result;
    if (!editor->file.has_path) {
        tedit_editor_set_status(editor, "Choose a destination with Save As.");
        return false;
    }
    result = tedit_editor_save(editor, overwrite, error, error_capacity);
    if (result == TEDIT_FILE_CONFLICT) {
        editor->modal = TEDIT_EDITOR_MODAL_FILE_CONFLICT;
    } else if (result == TEDIT_FILE_ENCODING_ERROR) {
        editor->modal = TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR;
    } else if (result != TEDIT_FILE_OK) {
        tedit_editor_set_status(editor, error);
    }
    return result == TEDIT_FILE_OK;
}

static void tedit_app_lint_status(TeditTab *tab) {
    char message[TEDIT_EDITOR_STATUS_CAPACITY];
    const TeditLintJob *lint = &tab->editor.lint;
    switch (lint->state) {
    case TEDIT_LINT_RUNNING:
        (void)snprintf(message, sizeof(message), "Lint running with %s...",
                       lint->tool);
        break;
    case TEDIT_LINT_COMPLETE:
        (void)snprintf(message, sizeof(message),
                       "Lint complete: %zu diagnostic%s%s%s.",
                       lint->diagnostic_count,
                       lint->diagnostic_count == 1U ? "" : "s",
                       lint->tool[0] != '\0' ? " using " : "",
                       lint->tool);
        break;
    case TEDIT_LINT_TIMED_OUT:
        (void)snprintf(message, sizeof(message),
                       "Lint timed out; %zu diagnostic%s retained.",
                       lint->diagnostic_count,
                       lint->diagnostic_count == 1U ? "" : "s");
        break;
    case TEDIT_LINT_FAILED:
        (void)snprintf(message, sizeof(message),
                       "External linter failed; %zu built-in diagnostic%s retained.",
                       lint->diagnostic_count,
                       lint->diagnostic_count == 1U ? "" : "s");
        break;
    case TEDIT_LINT_IDLE:
        (void)snprintf(message, sizeof(message), "Lint is idle.");
        break;
    }
    tedit_editor_set_status(&tab->editor, message);
}

static void tedit_app_open_selected_diagnostic(TeditTab *tab) {
    TeditLintJob *lint = &tab->editor.lint;
    const TeditDiagnostic *diagnostic;
    size_t line;
    if (lint->diagnostic_count == 0U ||
        lint->selected_diagnostic >= lint->diagnostic_count) return;
    diagnostic = &lint->diagnostics[lint->selected_diagnostic];
    line = diagnostic->line > 0U ? diagnostic->line - 1U : 0U;
    if (line >= tedit_document_line_count(&tab->editor.document)) {
        line = tedit_document_line_count(&tab->editor.document) - 1U;
    }
    tab->editor.cursor = tedit_editor_offset_for_column(
        &tab->editor, line,
        diagnostic->column > 0U ? diagnostic->column - 1U : 0U);
    tab->editor.preferred_column = SIZE_MAX;
    tedit_editor_clear_selection(&tab->editor);
    (void)snprintf(tab->editor.status, sizeof(tab->editor.status),
                   "Diagnostic %zu/%zu: %.190s",
                   lint->selected_diagnostic + 1U, lint->diagnostic_count,
                   diagnostic->message);
}

static void tedit_app_paste_bytes(TeditApp *app, TeditTab *tab) {
    if (app->clipboard.length == 0U) {
        if (tab->kind == TEDIT_TAB_SERIAL) {
            tedit_ui_set_status(&tab->ui, "TEDIT clipboard is empty.");
        } else {
            tedit_editor_set_status(&tab->editor, "TEDIT clipboard is empty.");
        }
    } else if (tab->kind == TEDIT_TAB_SERIAL) {
        if (tab->serial.fd < 0) {
            tedit_ui_set_status(&tab->ui,
                                 "Cannot paste: no serial port connected.");
        } else if (!tedit_serial_queue(&tab->serial, app->clipboard.data,
                                        app->clipboard.length)) {
            tedit_ui_set_status(&tab->ui, "Transmit queue is full.");
        } else {
            tedit_app_log_bytes(tab, "TX", app->clipboard.data,
                                 app->clipboard.length);
            tedit_ui_set_status(&tab->ui,
                                 "Clipboard bytes queued for transmission.");
        }
    } else if (!tedit_editor_paste(&tab->editor, app->clipboard.data,
                                     app->clipboard.length)) {
        tedit_editor_set_status(&tab->editor,
                                 "Clipboard data is not valid for this editor.");
    } else {
        tedit_editor_set_status(&tab->editor, "Clipboard pasted.");
    }
}

static TeditTab *tedit_app_find_tab_id(TeditApp *app, unsigned id) {
    size_t index;
    for (index = 0U; index < app->tab_count; index++) {
        if (app->tabs[index].id == id) return &app->tabs[index];
    }
    return NULL;
}

static bool tedit_app_load_syntax_definition(
    TeditApp *app, TeditTab *tab, const char *path,
    char *error, size_t error_capacity) {
    TeditSyntaxDefinition definition;
    size_t index;
    bool replacing = false;
    if (app == NULL || tab == NULL ||
        tab->kind != TEDIT_TAB_TEXT_EDITOR) return false;
    if (!tedit_syntax_definition_load(
            path, &definition, error, error_capacity)) {
        return false;
    }
    for (index = 0U; index < app->syntax_definition_count; index++) {
        if (strcmp(app->syntax_definitions[index].id,
                   definition.id) == 0) {
            replacing = true;
            break;
        }
    }
    if (index == app->syntax_definition_count) {
        if (app->syntax_definition_count >=
            TEDIT_PLUGIN_PATH_CAPACITY) {
            (void)snprintf(error, error_capacity,
                           "Syntax definition limit reached (%u).",
                           (unsigned)TEDIT_PLUGIN_PATH_CAPACITY);
            return false;
        }
        app->syntax_definition_count++;
    }
    app->syntax_definitions[index] = definition;
    if (!tedit_app_set_syntax(app, tab, definition.id)) {
        (void)snprintf(error, error_capacity,
                       "Syntax definition loaded but cannot be selected.");
        return false;
    }
    (void)snprintf(
        tab->editor.status, sizeof(tab->editor.status),
        replacing ?
        "Reloaded syntax definition %.31s (%.63s)." :
        "Loaded syntax definition %.31s (%.63s).",
        definition.id, definition.name);
    return true;
}

static bool tedit_app_finish_syntax_plugin(
    TeditApp *app, bool always_trust,
    char *error, size_t error_capacity) {
    TeditSyntaxPlugin plugin;
    TeditTab *owner;
    size_t index;
    if (app == NULL || !app->pending_plugin_active) {
        (void)snprintf(error, error_capacity,
                       "No native plugin is awaiting approval.");
        return false;
    }
    owner = tedit_app_find_tab_id(
        app, app->pending_plugin_owner_id);
    if (owner == NULL || owner->kind != TEDIT_TAB_TEXT_EDITOR) {
        app->pending_plugin_active = false;
        (void)snprintf(error, error_capacity,
                       "The requesting text tab no longer exists.");
        return false;
    }
    if (app->syntax_plugin_count >= TEDIT_PLUGIN_PATH_CAPACITY) {
        (void)snprintf(error, error_capacity,
                       "Native syntax plugin limit reached (%u).",
                       (unsigned)TEDIT_PLUGIN_PATH_CAPACITY);
        return false;
    }
    memset(&plugin, 0, sizeof(plugin));
    if (!tedit_syntax_plugin_load_identity(
            &app->pending_plugin_identity,
            &plugin, error, error_capacity)) {
        /* The approved file changed or cannot be loaded; retrying the same approval cannot succeed. */
        app->pending_plugin_active = false;
        owner->editor.modal = TEDIT_EDITOR_MODAL_NONE;
        return false;
    }
    if (!tedit_app_plugin_identity_same(
            &app->pending_plugin_identity, &plugin.identity)) {
        tedit_syntax_plugin_unload(&plugin);
        app->pending_plugin_active = false;
        owner->editor.modal = TEDIT_EDITOR_MODAL_NONE;
        (void)snprintf(
            error, error_capacity,
            "Plugin changed after approval; select the file again.");
        return false;
    }
    for (index = 0U; index < app->syntax_plugin_count; index++) {
        if (strcmp(app->syntax_plugins[index].id, plugin.id) == 0) {
            tedit_syntax_plugin_unload(&plugin);
            (void)snprintf(
                error, error_capacity,
                "A native plugin with ID %.31s is already loaded.",
                app->syntax_plugins[index].id);
            return false;
        }
    }
    if (always_trust &&
        (!tedit_plugin_trust_add(
             &plugin.identity, error, error_capacity) ||
         !tedit_plugin_registry_add(
             &plugin.identity, error, error_capacity))) {
        tedit_syntax_plugin_unload(&plugin);
        return false;
    }
    app->syntax_plugins[app->syntax_plugin_count] = plugin;
    app->syntax_plugin_count++;
    app->pending_plugin_active = false;
    owner->editor.modal = TEDIT_EDITOR_MODAL_NONE;
    if (!tedit_app_set_syntax(app, owner, plugin.id)) {
        tedit_editor_set_status(
            &owner->editor,
            "Plugin loaded but cannot be selected for this tab.");
        return true;
    }
    (void)snprintf(
        owner->editor.status, sizeof(owner->editor.status),
        "Loaded native syntax plugin %.31s (%.63s)%s.",
        plugin.id, plugin.name,
        always_trust ? " and enabled automatic loading" : "");
    return true;
}

static bool tedit_app_prepare_syntax_plugin(
    TeditApp *app, TeditTab *tab, const char *path,
    char *error, size_t error_capacity) {
    TeditSyntaxPluginIdentity identity;
    bool trusted = false;
    size_t index;
    if (app == NULL || tab == NULL ||
        tab->kind != TEDIT_TAB_TEXT_EDITOR ||
        !tedit_syntax_plugin_inspect(
            path, &identity, error, error_capacity)) {
        return false;
    }
    for (index = 0U; index < app->syntax_plugin_count; index++) {
        if (tedit_app_plugin_identity_same(
                &identity,
                &app->syntax_plugins[index].identity)) {
            char plugin_id[TEDIT_SYNTAX_ID_CAPACITY];
            (void)snprintf(plugin_id, sizeof(plugin_id), "%s",
                           app->syntax_plugins[index].id);
            (void)tedit_app_set_syntax(
                app, tab, plugin_id);
            (void)snprintf(
                tab->editor.status, sizeof(tab->editor.status),
                "Native syntax plugin %.31s is already loaded.",
                plugin_id);
            return true;
        }
        if (strcmp(identity.real_path,
                   app->syntax_plugins[index].identity.real_path) == 0) {
            (void)snprintf(
                error, error_capacity,
                "This plugin path changed after loading; restart TEDIT before reloading it.");
            return false;
        }
    }
    app->pending_plugin_identity = identity;
    app->pending_plugin_owner_id = tab->id;
    app->pending_plugin_active = true;
    (void)snprintf(tab->editor.pending_path,
                   sizeof(tab->editor.pending_path), "%s",
                   identity.real_path);
    error[0] = '\0';
    if (tedit_plugin_trust_contains(
            &identity, &trusted, error, error_capacity) &&
        trusted) {
        if (!tedit_plugin_registry_add(
                &identity, error, error_capacity)) {
            app->pending_plugin_active = false;
            return false;
        }
        return tedit_app_finish_syntax_plugin(
            app, false, error, error_capacity);
    }
    error[0] = '\0';
    tab->editor.modal = TEDIT_EDITOR_MODAL_PLUGIN_TRUST;
    return true;
}

static bool tedit_app_show_file_browser(TeditApp *app, TeditTab *tab,
                                         TeditFileBrowserMode mode,
                                         TeditFileBrowserPurpose purpose,
                                         char *error, size_t error_capacity) {
    const char *initial = NULL;
    const char *untitled;
    if (app == NULL || tab == NULL || tab->kind == TEDIT_TAB_SERIAL) {
        return false;
    }
    if (tab->editor.file.has_path) {
        initial = tab->editor.file.display_path;
    } else if (mode == TEDIT_FILE_BROWSER_SAVE_AS) {
        untitled = tab->editor.kind == TEDIT_EDITOR_HEX ?
                   "untitled.bin" : "untitled.txt";
        initial = untitled;
    }
    if (!tedit_file_browser_open(&app->file_browser, mode, purpose,
                                  tab->id, initial,
                                  error, error_capacity)) {
        tedit_editor_set_status(
            &tab->editor,
            error != NULL && error[0] != '\0' ?
            error : "Cannot open the file browser.");
        return false;
    }
    tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
    tab->ui.help_open = false;
    tab->ui.new_tab_menu_open = false;
    return true;
}

static void tedit_app_system_clipboard_result(
    TeditApp *app, TeditClipboardProcessResult result) {
    TeditTab *tab;
    if (result == TEDIT_CLIPBOARD_PROCESS_NONE) return;
    if (!app->clipboard_paste_pending) return;
    tab = tedit_app_find_tab_id(app, app->clipboard_paste_tab_id);
    if (result == TEDIT_CLIPBOARD_PROCESS_COMPLETE) {
        const uint8_t *data;
        size_t length;
        data = tedit_system_clipboard_data(&app->system_clipboard, &length);
        if (tedit_app_clipboard_set(app, data, length, app->system_clipboard.binary, false) &&
            tab != NULL) {
            tedit_app_paste_bytes(app, tab);
        } else if (tab != NULL) {
            if (tab->kind == TEDIT_TAB_SERIAL) {
                tedit_ui_set_status(&tab->ui,
                                     "System clipboard exceeds TEDIT limits.");
            } else {
                tedit_editor_set_status(
                    &tab->editor,
                    "System clipboard exceeds TEDIT limits.");
            }
        }
    } else if (tab != NULL) {
        tedit_app_paste_bytes(app, tab);
    }
    app->clipboard_paste_pending = false;
    tedit_system_clipboard_clear_result(&app->system_clipboard);
    app->needs_redraw = true;
}

static bool tedit_app_action_reveals_editor_cursor(TeditAction action) {
    return action == ACTION_PASTE_SELECTION ||
           action == ACTION_EDITOR_INPUT ||
           action == ACTION_EDITOR_NEWLINE ||
           action == ACTION_EDITOR_BACKSPACE ||
           action == ACTION_EDITOR_DELETE ||
           action == ACTION_EDITOR_MOVE ||
           action == ACTION_EDITOR_UNDO ||
           action == ACTION_EDITOR_REDO ||
           action == ACTION_EDITOR_CUT ||
           action == ACTION_EDITOR_SELECT_ALL ||
           action == ACTION_EDITOR_FIND_NEXT ||
           action == ACTION_EDITOR_REPLACE_CURRENT ||
           action == ACTION_EDITOR_REPLACE_ALL ||
           action == ACTION_EDITOR_APPLY_GOTO ||
           action == ACTION_EDITOR_TAB ||
           action == ACTION_EDITOR_REVERSE_TAB ||
           action == ACTION_EDITOR_SET_CURSOR ||
           action == ACTION_EDITOR_LINT_NEXT ||
           action == ACTION_EDITOR_LINT_PREVIOUS ||
           action == ACTION_EDITOR_LINT_SELECT;
}

static void tedit_app_action(TeditApp *app, TeditAction action) {
    TeditTab *tab = tedit_app_active_tab(app);
    char error[160];
    if (tab == NULL) return;
    if (tab->kind != TEDIT_TAB_SERIAL &&
        tedit_app_action_reveals_editor_cursor(action)) {
        tab->editor.viewport_detached = false;
    }
    switch (action) {
    case ACTION_QUIT:
        app->quit_after_dirty = true;
        tedit_app_continue_quit(app);
        break;
    case ACTION_SHOW_HELP: tab->ui.help_open = true; break;
    case ACTION_CLOSE_MODAL: tab->ui.help_open = false; break;
    case ACTION_FOCUS_NEXT: tab->ui.focus = tedit_app_focus_step(tab, 1); break;
    case ACTION_FOCUS_PREVIOUS: tab->ui.focus = tedit_app_focus_step(tab, -1); break;
    case ACTION_PORT_SELECT_NEXT: if (tab->ui.port_count > 0U) tab->ui.selected_port = (tab->ui.selected_port + 1U) % tab->ui.port_count; break;
    case ACTION_PORT_SELECT_PREVIOUS: if (tab->ui.port_count > 0U) tab->ui.selected_port = tab->ui.selected_port == 0U ? tab->ui.port_count - 1U : tab->ui.selected_port - 1U; break;
    case ACTION_CONNECT_TOGGLE:
        if (tab->serial.fd >= 0) { tedit_serial_close(&tab->serial); tedit_ui_set_status(&tab->ui, "Disconnected."); }
        else if (tab->ui.port_count == 0U) tedit_ui_set_status(&tab->ui, "No serial ports found.");
        else if (tedit_serial_open(&tab->serial, tab->ui.ports[tab->ui.selected_port], &tab->serial.config, error, sizeof(error))) {
            tedit_terminal_emulator_reset(&tab->emulator);
            tab->ui.scroll_offset = 0U;
            tab->ui.follow = true;
            tab->ui.selection_active = false;
            tab->ui.selection_dragging = false;
            tab->ui.ports_open = false;
            tab->ui.focus = TEDIT_FOCUS_TERMINAL;
            tedit_ui_set_status(&tab->ui, "Connected.");
        }
        else tedit_ui_set_status(&tab->ui, error);
        break;
    case ACTION_SEND:
        if (tab->serial.fd < 0) tedit_ui_set_status(&tab->ui, "Cannot send: no serial port connected.");
        else if (tab->ui.editor_length == 0U) tedit_ui_set_status(&tab->ui, "Nothing to send.");
        else if (!tedit_serial_queue(&tab->serial, (const uint8_t *)tab->ui.editor, tab->ui.editor_length)) tedit_ui_set_status(&tab->ui, "Transmit queue is full.");
        else { tedit_app_log_bytes(tab, "TX", (const uint8_t *)tab->ui.editor, tab->ui.editor_length); tab->ui.editor_length = 0U; tab->ui.editor_cursor = 0U; tab->ui.editor[0] = '\0'; tedit_ui_set_status(&tab->ui, "Queued for transmission."); }
        break;
    case ACTION_TERMINAL_INPUT:
        if (tab->serial.fd < 0) tedit_ui_set_status(&tab->ui, "Connect a serial port before typing to terminal.");
        else if (tab->ui.terminal_input_length == 0U || !tedit_serial_queue(&tab->serial, tab->ui.terminal_input, tab->ui.terminal_input_length)) tedit_ui_set_status(&tab->ui, "Transmit queue is full.");
        else tedit_app_log_bytes(tab, "TX", tab->ui.terminal_input, tab->ui.terminal_input_length);
        tab->ui.terminal_input_length = 0U; break;
    case ACTION_COPY_SELECTION:
        if (tab->kind == TEDIT_TAB_SERIAL) tedit_app_copy_selection(app, tab);
        else tedit_app_copy_editor_selection(app, tab, false);
        break;
    case ACTION_PASTE_SELECTION:
        if (tedit_system_clipboard_start_paste(&app->system_clipboard)) {
            app->clipboard_paste_pending = true;
            app->clipboard_paste_tab_id = tab->id;
            if (tab->kind == TEDIT_TAB_SERIAL) {
                tedit_ui_set_status(&tab->ui, "Reading the system clipboard...");
            } else {
                tedit_editor_set_status(&tab->editor,
                                         "Reading the system clipboard...");
            }
        } else {
            tedit_app_paste_bytes(app, tab);
        }
        break;
    case ACTION_SELECTION_BEGIN:
        (void)tedit_app_update_selection(tab, true);
        if (!tab->ui.selection_active) tab->ui.selection_dragging = false;
        break;
    case ACTION_SELECTION_UPDATE: (void)tedit_app_update_selection(tab, false); break;
    case ACTION_SELECTION_END:
        (void)tedit_app_update_selection(tab, false);
        tab->ui.selection_dragging = false;
        if (tab->ui.selection_moved) tedit_app_copy_selection(app, tab);
        break;
    case ACTION_TOGGLE_BATCH_SEND:
        tab->ui.batch_send_open = !tab->ui.batch_send_open; if (tab->ui.batch_send_open) tab->ui.hex_open = false;
        tedit_ui_set_status(&tab->ui, tab->ui.batch_send_open ? "Batch Send open: paste commands, then press Enter." : "Batch Send closed."); break;
    case ACTION_TOGGLE_PORTS:
        tab->ui.ports_open = !tab->ui.ports_open; tab->ui.settings_open = false; tab->ui.settings_choice_open = false; tab->ui.custom_baud_open = false;
        if (!tab->ui.ports_open && tab->ui.focus == TEDIT_FOCUS_SEND) tab->ui.focus = TEDIT_FOCUS_PORTS;
        if (tab->ui.ports_open) tab->ui.focus = TEDIT_FOCUS_PORTS;
        break;
    case ACTION_TOGGLE_SETTINGS:
        tab->ui.settings_open = !tab->ui.settings_open; tab->ui.ports_open = false; tab->ui.settings_choice_open = false; tab->ui.custom_baud_open = false;
        if (tab->ui.settings_open) tab->ui.focus = TEDIT_FOCUS_CONNECTION;
        break;
    case ACTION_REFRESH_PORTS:
        tedit_app_refresh_ports(app); (void)snprintf(error, sizeof(error), "Port list refreshed: %zu port%s found.", app->port_count, app->port_count == 1U ? "" : "s"); tedit_ui_set_status(&tab->ui, error); break;
    case ACTION_TOGGLE_HEX:
        tab->ui.hex_open = !tab->ui.hex_open; tab->ui.ports_open = false; tab->ui.settings_open = false; tab->ui.settings_choice_open = false; tab->ui.custom_baud_open = false;
        if (tab->ui.hex_open) tab->ui.batch_send_open = false;
        tab->ui.scroll_offset = 0U;
        tab->ui.follow = true;
        tedit_terminal_emulator_scroll(&tab->emulator, 0U);
        tedit_ui_set_status(&tab->ui, tab->ui.hex_open ? "HEX mode: edit bytes, then press Enter to send." : "HEX mode closed."); break;
    case ACTION_SEND_HEX:
        if (tab->serial.fd < 0) tedit_ui_set_status(&tab->ui, "Cannot send HEX: no serial port connected.");
        else if (tedit_app_queue_hex(tab, error, sizeof(error))) { tab->ui.hex_editor_length = 0U; tab->ui.hex_editor[0] = '\0'; tedit_ui_set_status(&tab->ui, "HEX bytes queued for transmission."); }
        else tedit_ui_set_status(&tab->ui, error);
        break;
    case ACTION_TOGGLE_LOG_MENU:
        tab->ui.log_open = !tab->ui.log_open; tab->ui.ports_open = false; tab->ui.settings_open = false; tab->ui.hex_open = false; tab->ui.settings_choice_open = false; tab->ui.custom_baud_open = false; break;
    case ACTION_TOGGLE_LOGGING:
        if (tab->log_fd >= 0) { (void)close(tab->log_fd); tab->log_fd = -1; tab->ui.logging_enabled = false; tedit_ui_set_status(&tab->ui, "Capture logging stopped."); }
        else if (tedit_app_log_open(tab)) { tab->ui.logging_enabled = true; (void)snprintf(error, sizeof(error), "Capture logging to tedit-capture-tab-%u.log.", tab->id); tedit_ui_set_status(&tab->ui, error); }
        else tedit_ui_set_status(&tab->ui, "Cannot open capture log.");
        break;
    case ACTION_TOGGLE_LOG_FORMAT: tab->ui.log_raw = !tab->ui.log_raw; tedit_ui_set_status(&tab->ui, tab->ui.log_raw ? "Log format: raw marker+bytes." : "Log format: text HEX records."); break;
    case ACTION_SETTING_SELECT_PREVIOUS: tab->ui.setting_index = tab->ui.setting_index == 0U ? TEDIT_UI_SETTING_COUNT - 1U : tab->ui.setting_index - 1U; break;
    case ACTION_SETTING_SELECT_NEXT: tab->ui.setting_index = (tab->ui.setting_index + 1U) % TEDIT_UI_SETTING_COUNT; break;
    case ACTION_SETTING_DECREASE: tedit_app_apply_settings(tab, -1); break;
    case ACTION_SETTING_INCREASE: tedit_app_apply_settings(tab, 1); break;
    case ACTION_OPEN_SETTING_CHOICES:
        if (tab->ui.settings_choice_open) tab->ui.settings_choice_open = false;
        else { tab->ui.setting_choice = tedit_app_current_setting_choice(tab); tab->ui.setting_choice_scroll = 0U; tab->ui.settings_choice_open = true; }
        break;
    case ACTION_APPLY_SETTING_CHOICE: tedit_app_apply_setting_choice(tab); if (!tab->ui.custom_baud_open) tab->ui.settings_choice_open = false; break;
    case ACTION_OPEN_CUSTOM_BAUD: tab->ui.custom_baud_open = !tab->ui.custom_baud_open; if (!tab->ui.custom_baud_open) tedit_ui_set_status(&tab->ui, "Custom baud entry cancelled."); break;
    case ACTION_APPLY_CUSTOM_BAUD: tedit_app_apply_custom_baud(tab); break;
    case ACTION_CLEAR_VIEW:
        tedit_buffer_clear(&tab->serial.rx);
        tedit_terminal_emulator_reset(&tab->emulator);
        tab->ui.scroll_offset = 0U;
        tab->ui.follow = true;
        tab->ui.selection_active = false;
        tab->ui.selection_dragging = false;
        tedit_ui_set_status(&tab->ui, "Terminal view cleared.");
        break;
    case ACTION_SCROLL_UP:
        {
            size_t limit = tedit_app_scroll_limit(tab);
            size_t step = tab->ui.hex_open ? TEDIT_SCROLL_STEP_BYTES : 3U;
            size_t remaining = limit > tab->ui.scroll_offset ?
                               limit - tab->ui.scroll_offset : 0U;
            tab->ui.scroll_offset += remaining < step ? remaining : step;
            if (!tab->ui.hex_open) tedit_terminal_emulator_scroll(&tab->emulator, tab->ui.scroll_offset);
            tab->ui.follow = tab->ui.scroll_offset == 0U;
            tab->ui.selection_active = false;
            tab->ui.selection_dragging = false;
        }
        break;
    case ACTION_SCROLL_DOWN:
        {
            size_t limit = tedit_app_scroll_limit(tab);
            if (tab->ui.scroll_offset > limit) {
                tab->ui.scroll_offset = limit;
            }
        }
        {
            size_t step = tab->ui.hex_open ? TEDIT_SCROLL_STEP_BYTES : 3U;
            tab->ui.scroll_offset = tab->ui.scroll_offset < step ? 0U : tab->ui.scroll_offset - step;
            if (!tab->ui.hex_open) tedit_terminal_emulator_scroll(&tab->emulator, tab->ui.scroll_offset);
        }
        tab->ui.follow = tab->ui.scroll_offset == 0U;
        tab->ui.selection_active = false;
        tab->ui.selection_dragging = false;
        break;
    case ACTION_SCROLL_HOME:
        tab->ui.scroll_offset = tedit_app_scroll_limit(tab);
        if (!tab->ui.hex_open) tedit_terminal_emulator_scroll(&tab->emulator, tab->ui.scroll_offset);
        tab->ui.follow = tab->ui.scroll_offset == 0U;
        tab->ui.selection_active = false;
        tab->ui.selection_dragging = false;
        break;
    case ACTION_SCROLL_END:
        tedit_terminal_emulator_scroll(&tab->emulator, 0U);
        tab->ui.scroll_offset = 0U;
        tab->ui.follow = true;
        tab->ui.selection_active = false;
        tab->ui.selection_dragging = false;
        break;
    case ACTION_TOGGLE_FOLLOW:
        tab->ui.follow = !tab->ui.follow;
        tab->emulator.follow = tab->ui.follow;
        if (tab->ui.follow) {
            tab->ui.scroll_offset = 0U;
            tedit_terminal_emulator_scroll(&tab->emulator, 0U);
        }
        break;
    case ACTION_TOGGLE_VIEW_MODE: tab->ui.view_mode = (TeditViewMode)((tab->ui.view_mode + 1) % 3); break;
    case ACTION_FORCE_REDRAW: app->renderer.force_full = true; break;
    case ACTION_NEW_TAB_MENU:
        tab->ui.new_tab_menu_open = true;
        tab->ui.help_open = false;
        if (tab->kind == TEDIT_TAB_SERIAL) {
            tab->ui.ports_open = false; tab->ui.settings_open = false;
            tab->ui.log_open = false; tab->ui.hex_open = false;
            tab->ui.batch_send_open = false;
        } else {
            tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
        }
        break;
    case ACTION_NEW_TAB:
        if (app->tab_count == TEDIT_TAB_CAPACITY) tedit_ui_set_status(&tab->ui, "Maximum of 32 tabs reached.");
        else if (tedit_app_tab_init(app, &app->tabs[app->tab_count], app->next_tab_id++)) { app->active_tab = app->tab_count++; tedit_ui_set_status(&tedit_app_active_tab(app)->ui, "New terminal tab ready. Press F2 to select a port."); }
        else tedit_ui_set_status(&tab->ui, "Cannot create terminal tab.");
        break;
    case ACTION_NEW_TEXT_TAB:
        if (!tedit_app_add_text_tab(app, NULL, 0U, false)) {
            if (tab->kind == TEDIT_TAB_SERIAL) tedit_ui_set_status(&tab->ui, "Cannot create text tab.");
            else tedit_editor_set_status(&tab->editor, "Cannot create text tab.");
        }
        break;
    case ACTION_NEW_HEX_TAB:
        if (!tedit_app_add_hex_tab(app)) {
            if (tab->kind == TEDIT_TAB_SERIAL) {
                tedit_ui_set_status(&tab->ui, "Cannot create HEX editor tab.");
            } else {
                tedit_editor_set_status(&tab->editor,
                                         "Cannot create HEX editor tab.");
            }
        }
        break;
    case ACTION_SWITCH_TAB_PREVIOUS: app->active_tab = app->active_tab == 0U ? app->tab_count - 1U : app->active_tab - 1U; break;
    case ACTION_SWITCH_TAB_NEXT: app->active_tab = (app->active_tab + 1U) % app->tab_count; break;
    case ACTION_SELECT_TAB: if (tab->ui.tab_target < app->tab_count) app->active_tab = tab->ui.tab_target; break;
    case ACTION_CLOSE_TAB_REQUEST:
        if (tab->ui.tab_target < app->tab_count) app->active_tab = tab->ui.tab_target;
        tab = tedit_app_active_tab(app);
        if (app->tab_count <= 1U) {
            if (tab->kind == TEDIT_TAB_SERIAL) tedit_ui_set_status(&tab->ui, "The last tab cannot be closed.");
            else tedit_editor_set_status(&tab->editor, "The last tab cannot be closed.");
        } else if (tab->kind != TEDIT_TAB_SERIAL &&
                   tedit_document_is_dirty(&tab->editor.document)) {
            tab->editor.modal = TEDIT_EDITOR_MODAL_CLOSE_DIRTY;
            tab->editor.close_after_save = true;
        } else if (tab->kind == TEDIT_TAB_SERIAL && tab->serial.fd >= 0) {
            tab->ui.close_confirm_open = true;
        }
        else tedit_app_close_tab(app, app->active_tab);
        break;
    case ACTION_CLOSE_TAB_CONFIRM: tedit_app_close_tab(app, app->active_tab); break;
    case ACTION_CLOSE_TAB_CANCEL:
        tab->ui.close_confirm_open = false; tab->ui.rename_open = false;
        if (tab->kind != TEDIT_TAB_SERIAL) {
            tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
            tab->editor.close_after_save = false;
        }
        app->quit_after_dirty = false;
        break;
    case ACTION_RENAME_TAB:
        if (tab->kind == TEDIT_TAB_SERIAL) {
            tab->ui.rename_open = true; tab->ui.close_confirm_open = false; tab->ui.hex_open = false; tab->ui.batch_send_open = false;
            tab->ui.ports_open = false; tab->ui.settings_open = false; tab->ui.settings_choice_open = false;
            tab->ui.custom_baud_open = false; tab->ui.log_open = false;
            memcpy(tab->ui.rename, tab->title, sizeof(tab->title)); tab->ui.rename_length = strlen(tab->ui.rename);
        } else {
            tedit_app_editor_open_modal(&tab->editor, TEDIT_EDITOR_MODAL_RENAME, tab->title);
        }
        break;
    case ACTION_APPLY_TAB_RENAME:
        if (tab->kind == TEDIT_TAB_SERIAL) {
            if (tab->ui.rename_length == 0U) tedit_ui_set_status(&tab->ui, "Terminal name cannot be empty.");
            else { memcpy(tab->title, tab->ui.rename, tab->ui.rename_length + 1U); tab->ui.rename_open = false; tedit_ui_set_status(&tab->ui, "Terminal tab renamed."); }
        } else if (tab->editor.input_length == 0U) {
            tedit_editor_set_status(&tab->editor, "Tab name cannot be empty.");
        } else {
            size_t length = tab->editor.input_length;
            if (length >= sizeof(tab->title)) length = sizeof(tab->title) - 1U;
            memcpy(tab->title, tab->editor.input, length); tab->title[length] = '\0';
            tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
            tedit_editor_set_status(&tab->editor, "Tab renamed.");
        }
        break;
    case ACTION_EDITOR_INPUT:
        {
            size_t input_index;
            for (input_index = 0U;
                 input_index < tab->editor.pending_input_length;
                 input_index++) {
                uint8_t byte = tab->editor.pending_input[input_index];
                (void)(tab->editor.pending_input_paste ?
                       tedit_editor_paste_byte(&tab->editor, byte) :
                       tedit_editor_input_byte(&tab->editor, byte));
            }
            tab->editor.pending_input_length = 0U;
            tab->editor.pending_input_paste = false;
        }
        break;
    case ACTION_EDITOR_NEWLINE:
        if (tab->editor.kind == TEDIT_EDITOR_HEX) {
            tedit_editor_set_status(&tab->editor, "Use printable ASCII or HEX digits to edit bytes.");
        } else {
            (void)tedit_editor_newline(&tab->editor);
        }
        break;
    case ACTION_EDITOR_BACKSPACE: (void)tedit_editor_backspace(&tab->editor); break;
    case ACTION_EDITOR_DELETE: (void)tedit_editor_delete_forward(&tab->editor); break;
    case ACTION_EDITOR_MOVE:
        tedit_editor_move(&tab->editor, (TeditEditorMove)tab->editor.pending_target_end,
                           tab->editor.pending_extend_selection);
        break;
    case ACTION_EDITOR_TOGGLE_INSERT:
        tab->editor.insert_mode = !tab->editor.insert_mode;
        tedit_editor_set_status(&tab->editor,
                                 tab->editor.insert_mode ? "Insert mode." : "Overwrite mode.");
        break;
    case ACTION_EDITOR_UNDO:
        if (!tedit_editor_undo(&tab->editor)) tedit_editor_set_status(&tab->editor, "Nothing to undo.");
        break;
    case ACTION_EDITOR_REDO:
        if (!tedit_editor_redo(&tab->editor)) tedit_editor_set_status(&tab->editor, "Nothing to redo.");
        break;
    case ACTION_EDITOR_CUT: tedit_app_copy_editor_selection(app, tab, true); break;
    case ACTION_EDITOR_SELECT_ALL: tedit_editor_select_all(&tab->editor); break;
    case ACTION_EDITOR_OPEN:
        error[0] = '\0';
        (void)tedit_app_show_file_browser(
            app, tab, TEDIT_FILE_BROWSER_OPEN,
            TEDIT_FILE_BROWSER_OPEN_DOCUMENT,
            error, sizeof(error));
        break;
    case ACTION_EDITOR_APPLY_OPEN:
        if (tab->editor.modal == TEDIT_EDITOR_MODAL_ENCODING) {
            char path[TEDIT_FILE_PATH_CAPACITY];
            char encoding[TEDIT_FILE_ENCODING_CAPACITY];
            TeditFileResult result;
            (void)snprintf(path, sizeof(path), "%s", tab->editor.pending_path);
            (void)snprintf(encoding, sizeof(encoding), "%.63s", tab->editor.input);
            result = tedit_editor_open(&tab->editor, path, encoding, error, sizeof(error));
            if (result == TEDIT_FILE_OK) {
                tab->kind = tab->editor.kind == TEDIT_EDITOR_HEX ?
                            TEDIT_TAB_HEX_EDITOR : TEDIT_TAB_TEXT_EDITOR;
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                tedit_app_apply_syntax(app, tab);
            } else {
                tedit_editor_set_status(&tab->editor, error);
            }
        } else {
            char path[TEDIT_FILE_PATH_CAPACITY];
            (void)snprintf(path, sizeof(path), "%s", tab->editor.input);
            tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
            if (!tedit_app_add_file_tab(app, path, NULL, error, sizeof(error))) {
                tedit_editor_set_status(&tab->editor, error);
            }
        }
        break;
    case ACTION_EDITOR_SAVE:
        if (!tab->editor.file.has_path) {
            error[0] = '\0';
            (void)tedit_app_show_file_browser(
                app, tab, TEDIT_FILE_BROWSER_SAVE_AS,
                TEDIT_FILE_BROWSER_SAVE_DOCUMENT,
                error, sizeof(error));
        } else {
            (void)tedit_app_save_editor(
                &tab->editor, false, error, sizeof(error));
        }
        break;
    case ACTION_EDITOR_SAVE_AS:
        if (tab->editor.modal == TEDIT_EDITOR_MODAL_ENCODING_SAVE_ERROR) {
            (void)snprintf(tab->editor.pending_encoding,
                           sizeof(tab->editor.pending_encoding), "UTF-8");
        } else {
            tab->editor.pending_encoding[0] = '\0';
        }
        tab->editor.has_pending_file = false;
        error[0] = '\0';
        (void)tedit_app_show_file_browser(
            app, tab, TEDIT_FILE_BROWSER_SAVE_AS,
            TEDIT_FILE_BROWSER_SAVE_DOCUMENT,
            error, sizeof(error));
        break;
    case ACTION_EDITOR_APPLY_SAVE_AS:
        {
            TeditFileInfo candidate = tab->editor.file;
            TeditFileResult result = tedit_file_prepare_save_as(
                tab->editor.input, &candidate, error, sizeof(error));
            if ((result == TEDIT_FILE_OK || result == TEDIT_FILE_CONFLICT) &&
                strcmp(tab->editor.pending_encoding, "UTF-8") == 0) {
                candidate.encoding_kind = TEDIT_FILE_ENCODING_UTF8;
                candidate.has_bom = false;
                (void)snprintf(candidate.encoding, sizeof(candidate.encoding),
                               "UTF-8");
            }
            if (result == TEDIT_FILE_OK) {
                bool saved;
                bool close_after = tab->editor.close_after_save;
                tab->editor.file = candidate;
                tab->editor.pending_encoding[0] = '\0';
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                saved = tedit_app_save_editor(
                    &tab->editor, false, error, sizeof(error));
                (void)snprintf(tab->title, sizeof(tab->title), "%.48s",
                               tedit_app_basename(tab->editor.file.display_path));
                tedit_app_apply_syntax(app, tab);
                if (saved) {
                    if (app->quit_after_dirty) {
                        tedit_app_continue_quit(app);
                    } else if (close_after) {
                        tedit_app_close_tab(app, app->active_tab);
                    }
                }
            } else if (result == TEDIT_FILE_CONFLICT) {
                tab->editor.pending_file = candidate;
                tab->editor.has_pending_file = true;
                tab->editor.modal = TEDIT_EDITOR_MODAL_FILE_CONFLICT;
            } else {
                tedit_editor_set_status(&tab->editor, error);
            }
        }
        break;
    case ACTION_EDITOR_RELOAD:
        if (tab->editor.file.has_path) {
            char path[TEDIT_FILE_PATH_CAPACITY];
            char encoding[TEDIT_FILE_ENCODING_CAPACITY];
            TeditFileResult result;
            (void)snprintf(path, sizeof(path), "%s",
                           tab->editor.file.display_path);
            (void)snprintf(encoding, sizeof(encoding), "%s",
                           tab->editor.file.encoding);
            result = tedit_editor_open(&tab->editor, path, encoding,
                                        error, sizeof(error));
            if (result == TEDIT_FILE_OK) {
                tab->kind = tab->editor.kind == TEDIT_EDITOR_HEX ?
                            TEDIT_TAB_HEX_EDITOR : TEDIT_TAB_TEXT_EDITOR;
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                tab->editor.has_pending_file = false;
                tedit_app_apply_syntax(app, tab);
                tedit_editor_set_status(&tab->editor,
                                         "Reloaded the file from disk.");
            } else {
                tedit_editor_set_status(&tab->editor, error);
            }
        }
        break;
    case ACTION_EDITOR_CONVERT_UTF8:
        tab->editor.file.encoding_kind = TEDIT_FILE_ENCODING_UTF8;
        tab->editor.file.has_bom = false;
        (void)snprintf(tab->editor.file.encoding,
                       sizeof(tab->editor.file.encoding), "UTF-8");
        tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
        (void)tedit_app_save_editor(&tab->editor, false, error, sizeof(error));
        break;
    case ACTION_EDITOR_FIND:
        {
            char prompt[TEDIT_EDITOR_INPUT_CAPACITY];
            tedit_editor_search_prompt(&tab->editor, prompt, sizeof(prompt));
            tedit_app_editor_open_modal(&tab->editor, TEDIT_EDITOR_MODAL_FIND, prompt);
        }
        break;
    case ACTION_EDITOR_FIND_NEXT: (void)tedit_editor_find_next(&tab->editor, false); break;
    case ACTION_EDITOR_REPLACE:
        if (tab->editor.modal == TEDIT_EDITOR_MODAL_COMMAND_PALETTE) {
            if (strcmp(tab->editor.input, "open") == 0) {
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                tedit_app_action(app, ACTION_EDITOR_OPEN);
            } else if (strcmp(tab->editor.input, "save") == 0) {
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                tedit_app_action(app, ACTION_EDITOR_SAVE);
            } else if (strcmp(tab->editor.input, "save-as") == 0) {
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                tedit_app_action(app, ACTION_EDITOR_SAVE_AS);
            } else if (strcmp(tab->editor.input, "settings") == 0) {
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                tedit_app_action(app, ACTION_EDITOR_SETTINGS);
            } else if (strcmp(tab->editor.input, "lines") == 0) {
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                tab->editor.line_numbers = !tab->editor.line_numbers;
            } else if (strcmp(tab->editor.input, "find") == 0) {
                char prompt[TEDIT_EDITOR_INPUT_CAPACITY];
                tedit_editor_search_prompt(&tab->editor, prompt, sizeof(prompt));
                tedit_app_editor_open_modal(&tab->editor, TEDIT_EDITOR_MODAL_FIND, prompt);
            } else if (strcmp(tab->editor.input, "goto") == 0) {
                tedit_app_editor_open_modal(&tab->editor, TEDIT_EDITOR_MODAL_GOTO, "");
            } else if (strcmp(tab->editor.input, "lint") == 0) {
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                tedit_app_action(app, ACTION_EDITOR_LINT);
            } else if (strcmp(
                           tab->editor.input,
                           "load-syntax-definition") == 0) {
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                tedit_app_action(
                    app, ACTION_EDITOR_LOAD_SYNTAX_DEFINITION);
            } else if (strcmp(
                           tab->editor.input,
                           "load-syntax-plugin") == 0) {
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                tedit_app_action(
                    app, ACTION_EDITOR_LOAD_SYNTAX_PLUGIN);
            } else if (strncmp(tab->editor.input, "syntax:", 7U) == 0) {
                char syntax_name[TEDIT_SYNTAX_ID_CAPACITY];
                (void)snprintf(syntax_name, sizeof(syntax_name), "%.31s",
                               tab->editor.input + 7);
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                if (tedit_app_set_syntax(app, tab, syntax_name)) {
                    (void)snprintf(tab->editor.status,
                                   sizeof(tab->editor.status),
                                   "Syntax mode: %.31s.", syntax_name);
                } else {
                    tedit_editor_set_status(&tab->editor,
                                             "Unknown syntax mode.");
                }
            } else {
                tedit_editor_set_status(&tab->editor, "Unknown command.");
            }
        } else {
            if (tab->editor.kind == TEDIT_EDITOR_HEX) {
                tedit_editor_set_status(&tab->editor,
                                         "HEX editor supports byte/ASCII find; replacement is disabled.");
                break;
            }
            tab->editor.modal_field = 0U;
            tedit_app_editor_open_modal(&tab->editor, TEDIT_EDITOR_MODAL_REPLACE,
                                         tab->editor.search);
        }
        break;
    case ACTION_EDITOR_REPLACE_CURRENT:
        if (!tedit_editor_replace_current(&tab->editor) &&
            (!tedit_editor_find_next(&tab->editor, false) ||
             !tedit_editor_replace_current(&tab->editor))) {
            tedit_editor_set_status(&tab->editor,
                                     "No matching occurrence was found.");
        }
        break;
    case ACTION_EDITOR_REPLACE_ALL:
        {
            char previous_status[TEDIT_EDITOR_STATUS_CAPACITY];
            size_t replaced;
            (void)snprintf(previous_status, sizeof(previous_status), "%s",
                           tab->editor.status);
            replaced = tedit_editor_replace_all(&tab->editor);
            if (replaced > 0U) {
                bool undo_truncated =
                    strstr(tab->editor.status, "undo-history") != NULL;
                (void)snprintf(
                    tab->editor.status, sizeof(tab->editor.status),
                    undo_truncated ?
                    "Replaced %zu occurrence%s; undo history was truncated." :
                    "Replaced %zu occurrence%s.",
                    replaced, replaced == 1U ? "" : "s");
            } else if (strcmp(previous_status, tab->editor.status) == 0) {
                tedit_editor_set_status(&tab->editor,
                                         "No matching occurrence was found.");
            }
        }
        break;
    case ACTION_EDITOR_GOTO:
        tedit_app_editor_open_modal(&tab->editor, TEDIT_EDITOR_MODAL_GOTO, "");
        break;
    case ACTION_EDITOR_APPLY_GOTO:
        {
            size_t position;
            if (!(tab->editor.kind == TEDIT_EDITOR_HEX ?
                  tedit_app_parse_offset(tab->editor.input, &position) :
                  tedit_app_parse_size(tab->editor.input, &position))) {
                tedit_editor_set_status(
                    &tab->editor,
                    tab->editor.kind == TEDIT_EDITOR_HEX ?
                    "Enter a decimal or 0x-prefixed HEX offset." :
                    "Enter an unsigned decimal line number.");
            } else if (tab->editor.kind == TEDIT_EDITOR_HEX) {
                if (position > tab->editor.document.length) {
                    tedit_editor_set_status(&tab->editor, "Offset is outside the document.");
                } else {
                    tab->editor.cursor = position; tedit_editor_clear_selection(&tab->editor);
                    tab->editor.preferred_column = SIZE_MAX;
                    tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                }
            } else if (tedit_editor_goto_line(&tab->editor, position)) {
                tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
            } else {
                tedit_editor_set_status(&tab->editor, "Line is outside the document.");
            }
        }
        break;
    case ACTION_EDITOR_SETTINGS:
        if (tab->kind != TEDIT_TAB_TEXT_EDITOR &&
            tab->kind != TEDIT_TAB_HEX_EDITOR) break;
        if (tab->editor.modal == TEDIT_EDITOR_MODAL_SETTINGS) {
            tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
        } else {
            tab->ui.help_open = false;
            tab->editor.modal = TEDIT_EDITOR_MODAL_SETTINGS;
            tab->editor.modal_field = 0U;
        }
        break;
    case ACTION_EDITOR_TOGGLE_AUTO_INDENT:
        tab->editor.auto_indent = !tab->editor.auto_indent;
        tedit_editor_set_status(
            &tab->editor,
            tab->editor.auto_indent ?
            "Auto-indent enabled." : "Auto-indent disabled.");
        break;
    case ACTION_EDITOR_TOGGLE_WRAP:
        if (tab->editor.kind != TEDIT_EDITOR_TEXT) {
            tedit_editor_set_status(
                &tab->editor, "Text wrap is available for text documents.");
        } else {
            tab->editor.wrap_text = !tab->editor.wrap_text;
            tab->editor.scroll_column = 0U;
            tab->editor.scroll_wrap_row = 0U;
            tedit_editor_set_status(
                &tab->editor, tab->editor.wrap_text ?
                "Text wrap enabled." : "Text wrap disabled.");
        }
        break;
    case ACTION_EDITOR_TOGGLE_FOLDING:
        if (tab->editor.kind != TEDIT_EDITOR_TEXT) {
            tedit_editor_set_status(
                &tab->editor, "Text folding is available for text documents.");
        } else {
            tab->editor.folding_enabled = !tab->editor.folding_enabled;
            if (!tab->editor.folding_enabled) {
                tedit_editor_clear_folds(&tab->editor);
            }
            tedit_editor_set_status(
                &tab->editor, tab->editor.folding_enabled ?
                "Text folding enabled. Click +/- in the gutter or press Ctrl+-." :
                "Text folding disabled.");
        }
        break;
    case ACTION_EDITOR_TOGGLE_FOLD:
        if (tab->editor.kind != TEDIT_EDITOR_TEXT ||
            !tab->editor.folding_enabled) {
            tedit_editor_set_status(
                &tab->editor, "Enable text folding in Editor Settings first.");
        } else {
            size_t line = tab->editor.pending_fold_line;
            if (line == SIZE_MAX) {
                tedit_document_offset_position(
                    &tab->editor.document, tab->editor.cursor, &line, NULL);
            }
            tab->editor.pending_fold_line = SIZE_MAX;
            if (!tedit_editor_toggle_fold(&tab->editor, line)) {
                tedit_editor_set_status(
                    &tab->editor, "The current line has no foldable block.");
            }
        }
        break;
    case ACTION_EDITOR_SYNTAX_SELECT:
        if (tab->kind != TEDIT_TAB_TEXT_EDITOR) {
            tedit_editor_set_status(
                &tab->editor,
                "Syntax highlighting is available for text tabs.");
            break;
        }
        tedit_app_editor_open_modal(
            &tab->editor, TEDIT_EDITOR_MODAL_SYNTAX,
            tab->editor.syntax_plugin != NULL ?
            tab->editor.syntax_plugin->id :
            tab->editor.syntax_enabled &&
            tab->editor.syntax.id[0] != '\0' ?
            tab->editor.syntax.id : "none");
        break;
    case ACTION_EDITOR_APPLY_SYNTAX:
        if (tedit_app_set_syntax(
                app, tab, tab->editor.input)) {
            char syntax_name[TEDIT_SYNTAX_ID_CAPACITY];
            (void)snprintf(syntax_name, sizeof(syntax_name),
                           "%.31s", tab->editor.input);
            tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
            (void)snprintf(
                tab->editor.status, sizeof(tab->editor.status),
                "Syntax mode: %s.", syntax_name);
        } else {
            tedit_editor_set_status(
                &tab->editor,
                "Unknown syntax mode or extension ID.");
        }
        break;
    case ACTION_EDITOR_LOAD_SYNTAX_DEFINITION:
        if (tab->kind != TEDIT_TAB_TEXT_EDITOR) {
            tedit_editor_set_status(
                &tab->editor,
                "Syntax definitions can be loaded from text tabs.");
            break;
        }
        error[0] = '\0';
        (void)tedit_app_show_file_browser(
            app, tab, TEDIT_FILE_BROWSER_OPEN,
            TEDIT_FILE_BROWSER_SYNTAX_DEFINITION,
            error, sizeof(error));
        break;
    case ACTION_EDITOR_LOAD_SYNTAX_PLUGIN:
        if (tab->kind != TEDIT_TAB_TEXT_EDITOR) {
            tedit_editor_set_status(
                &tab->editor,
                "Syntax plugins can be loaded from text tabs.");
            break;
        }
        error[0] = '\0';
        (void)tedit_app_show_file_browser(
            app, tab, TEDIT_FILE_BROWSER_OPEN,
            TEDIT_FILE_BROWSER_SYNTAX_PLUGIN,
            error, sizeof(error));
        break;
    case ACTION_EDITOR_APPLY_SYNTAX_DEFINITION:
        error[0] = '\0';
        tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
        if (!tedit_app_load_syntax_definition(
                app, tab, tab->editor.input,
                error, sizeof(error))) {
            tedit_editor_set_status(
                &tab->editor,
                error[0] != '\0' ? error :
                "Cannot load syntax definition.");
        }
        break;
    case ACTION_EDITOR_APPLY_SYNTAX_PLUGIN:
        error[0] = '\0';
        tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
        if (!tedit_app_prepare_syntax_plugin(
                app, tab, tab->editor.input,
                error, sizeof(error))) {
            tedit_editor_set_status(
                &tab->editor,
                error[0] != '\0' ? error :
                "Cannot inspect native syntax plugin.");
        }
        break;
    case ACTION_EDITOR_PLUGIN_TRUST_ONCE:
    case ACTION_EDITOR_PLUGIN_TRUST_ALWAYS:
        error[0] = '\0';
        if (!tedit_app_finish_syntax_plugin(
                app,
                action == ACTION_EDITOR_PLUGIN_TRUST_ALWAYS,
                error, sizeof(error))) {
            tedit_editor_set_status(
                &tab->editor,
                error[0] != '\0' ? error :
                "Cannot load native syntax plugin.");
        }
        break;
    case ACTION_EDITOR_PLUGIN_CANCEL:
        app->pending_plugin_active = false;
        tab->editor.pending_path[0] = '\0';
        tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
        tedit_editor_set_status(
            &tab->editor, "Native plugin loading cancelled.");
        break;
    case ACTION_EDITOR_TOGGLE_LINES:
        tab->editor.line_numbers = !tab->editor.line_numbers;
        tedit_editor_set_status(&tab->editor,
                                 tab->editor.line_numbers ? "Line numbers enabled." :
                                 "Line numbers disabled.");
        break;
    case ACTION_EDITOR_TOGGLE_HEX_COLUMN: (void)tedit_editor_hex_toggle_column(&tab->editor); break;
    case ACTION_EDITOR_TAB: (void)tedit_editor_tab(&tab->editor, false); break;
    case ACTION_EDITOR_REVERSE_TAB: (void)tedit_editor_tab(&tab->editor, true); break;
    case ACTION_EDITOR_SET_CURSOR:
        if (tab->editor.pending_mouse_selection == 1U) {
            tedit_editor_select_word_at(&tab->editor, tab->editor.pending_target);
        } else if (tab->editor.pending_mouse_selection == 2U) {
            tedit_editor_select_line_at(&tab->editor, tab->editor.pending_target_end);
        } else {
            if (tab->editor.pending_extend_selection && !tab->editor.selection_active) {
                tab->editor.anchor = tab->editor.cursor;
                tab->editor.selection_active = true;
            }
            tab->editor.cursor = tab->editor.pending_target;
            tab->editor.preferred_column = SIZE_MAX;
            if (!tab->editor.pending_extend_selection) {
                tab->editor.anchor = tab->editor.cursor;
                tab->editor.selection_active = false;
            } else if (tab->editor.cursor == tab->editor.anchor) {
                tab->editor.selection_active = false;
            }
        }
        break;
    case ACTION_EDITOR_LINT:
        if (tab->editor.kind != TEDIT_EDITOR_TEXT) {
            tedit_editor_set_status(&tab->editor, "Lint is available for text documents.");
        } else {
            TeditSyntaxFlavor flavor = tab->editor.syntax_enabled &&
                                         tab->editor.syntax_plugin == NULL ?
                                         tab->editor.syntax.flavor :
                                         TEDIT_SYNTAX_GENERIC;
            error[0] = '\0';
            if (!tedit_lint_start(&tab->editor.lint, &tab->editor.document,
                                   flavor, error, sizeof(error))) {
                tedit_editor_set_status(&tab->editor,
                                         error[0] != '\0' ? error :
                                         "Cannot start lint.");
            } else {
                tedit_app_lint_status(tab);
            }
        }
        break;
    case ACTION_EDITOR_LINT_NEXT:
        tedit_lint_select(&tab->editor.lint, 1);
        tedit_app_open_selected_diagnostic(tab);
        break;
    case ACTION_EDITOR_LINT_PREVIOUS:
        tedit_lint_select(&tab->editor.lint, -1);
        tedit_app_open_selected_diagnostic(tab);
        break;
    case ACTION_EDITOR_LINT_SELECT:
        if (tab->editor.pending_target < tab->editor.lint.diagnostic_count) {
            tab->editor.lint.selected_diagnostic = tab->editor.pending_target;
            tedit_app_open_selected_diagnostic(tab);
        }
        break;
    case ACTION_EDITOR_DISCARD_CLOSE:
        tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
        if (app->quit_after_dirty) {
            tedit_document_mark_clean(&tab->editor.document);
            tedit_app_continue_quit(app);
        } else {
            tedit_app_close_tab(app, app->active_tab);
        }
        break;
    case ACTION_EDITOR_SAVE_CLOSE:
        if (!tab->editor.file.has_path) {
            tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
            error[0] = '\0';
            (void)tedit_app_show_file_browser(
                app, tab, TEDIT_FILE_BROWSER_SAVE_AS,
                TEDIT_FILE_BROWSER_SAVE_DOCUMENT,
                error, sizeof(error));
        } else if (tedit_app_save_editor(
                       &tab->editor, false, error, sizeof(error))) {
            tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
            if (app->quit_after_dirty) tedit_app_continue_quit(app);
            else if (tab->editor.close_after_save) tedit_app_close_tab(app, app->active_tab);
        }
        break;
    case ACTION_EDITOR_OVERWRITE:
        if (tab->editor.has_pending_file) {
            tab->editor.file = tab->editor.pending_file;
            tab->editor.has_pending_file = false;
            tab->editor.pending_encoding[0] = '\0';
            (void)snprintf(tab->title, sizeof(tab->title), "%.48s",
                           tedit_app_basename(tab->editor.file.display_path));
            tedit_app_apply_syntax(app, tab);
        }
        if (tedit_app_save_editor(&tab->editor, true, error, sizeof(error))) {
            bool close_after = tab->editor.close_after_save;
            tab->editor.modal = TEDIT_EDITOR_MODAL_NONE;
            if (app->quit_after_dirty) tedit_app_continue_quit(app);
            else if (close_after) tedit_app_close_tab(app, app->active_tab);
        }
        break;
    case ACTION_FILE_BROWSER_CANCEL:
        {
            TeditTab *owner = tedit_app_find_tab_id(
                app, app->file_browser.owner_tab_id);
            tedit_file_browser_close(&app->file_browser);
            /* Cancelling a save that was part of closing a tab or quitting
             * abandons that close; a later save must not complete it. */
            app->quit_after_dirty = false;
            if (owner != NULL && owner->kind != TEDIT_TAB_SERIAL) {
                owner->editor.modal = TEDIT_EDITOR_MODAL_NONE;
                owner->editor.close_after_save = false;
                owner->editor.pending_encoding[0] = '\0';
                owner->editor.has_pending_file = false;
                tedit_editor_set_status(&owner->editor,
                                         "File operation cancelled.");
            }
        }
        break;
    case ACTION_FILE_BROWSER_MOVE:
        tedit_file_browser_move(&app->file_browser,
                                 app->file_browser.pending_move);
        app->file_browser.pending_move = 0;
        break;
    case ACTION_FILE_BROWSER_HOME:
        tedit_file_browser_select_home(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_END:
        tedit_file_browser_select_end(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_PARENT:
        error[0] = '\0';
        if (!tedit_file_browser_parent(
                &app->file_browser, error, sizeof(error))) {
            (void)snprintf(app->file_browser.status,
                           sizeof(app->file_browser.status), "%s",
                           error[0] != '\0' ? error :
                           "Cannot open the parent directory.");
        }
        break;
    case ACTION_FILE_BROWSER_ACTIVATE:
        {
            char path[TEDIT_FILE_PATH_CAPACITY];
            TeditFileBrowserResult browser_result;
            TeditFileBrowserMode browser_mode =
                app->file_browser.mode;
            TeditFileBrowserPurpose browser_purpose =
                app->file_browser.purpose;
            unsigned owner_id = app->file_browser.owner_tab_id;
            error[0] = '\0';
            browser_result = tedit_file_browser_activate(
                &app->file_browser, path, error, sizeof(error));
            if (browser_result == TEDIT_FILE_BROWSER_RESULT_ERROR) {
                (void)snprintf(app->file_browser.status,
                               sizeof(app->file_browser.status), "%s",
                               error[0] != '\0' ? error :
                               "Cannot use the selected item.");
            } else if (browser_result ==
                       TEDIT_FILE_BROWSER_RESULT_SELECTED) {
                TeditTab *owner =
                    tedit_app_find_tab_id(app, owner_id);
                if (owner == NULL ||
                    owner->kind == TEDIT_TAB_SERIAL) {
                    tedit_file_browser_close(
                        &app->file_browser);
                } else {
                    size_t owner_index =
                        (size_t)(owner - app->tabs);
                    size_t path_length = strlen(path);
                    if (path_length >=
                        sizeof(owner->editor.input)) {
                        (void)snprintf(
                            app->file_browser.status,
                            sizeof(app->file_browser.status),
                            "Selected path is too long.");
                        break;
                    }
                    app->active_tab = owner_index;
                    memcpy(owner->editor.input, path,
                           path_length + 1U);
                    owner->editor.input_length = path_length;
                    owner->editor.input_cursor = path_length;
                    if (browser_purpose ==
                        TEDIT_FILE_BROWSER_OPEN_DOCUMENT) {
                        owner->editor.modal =
                            TEDIT_EDITOR_MODAL_OPEN;
                    } else if (browser_purpose ==
                               TEDIT_FILE_BROWSER_SAVE_DOCUMENT) {
                        owner->editor.modal =
                            TEDIT_EDITOR_MODAL_SAVE_AS;
                    } else {
                        owner->editor.modal =
                            TEDIT_EDITOR_MODAL_NONE;
                    }
                    tedit_file_browser_close(
                        &app->file_browser);
                    if (browser_purpose ==
                        TEDIT_FILE_BROWSER_SYNTAX_DEFINITION) {
                        tedit_app_action(
                            app,
                            ACTION_EDITOR_APPLY_SYNTAX_DEFINITION);
                    } else if (browser_purpose ==
                               TEDIT_FILE_BROWSER_SYNTAX_PLUGIN) {
                        tedit_app_action(
                            app,
                            ACTION_EDITOR_APPLY_SYNTAX_PLUGIN);
                    } else {
                        tedit_app_action(
                            app,
                            browser_mode ==
                            TEDIT_FILE_BROWSER_OPEN ?
                            ACTION_EDITOR_APPLY_OPEN :
                            ACTION_EDITOR_APPLY_SAVE_AS);
                    }
                }
            }
        }
        break;
    case ACTION_FILE_BROWSER_TOGGLE_HIDDEN:
        error[0] = '\0';
        if (!tedit_file_browser_toggle_hidden(
                &app->file_browser, error, sizeof(error))) {
            (void)snprintf(app->file_browser.status,
                           sizeof(app->file_browser.status), "%s",
                           error[0] != '\0' ? error :
                           "Cannot refresh hidden files.");
        }
        break;
    case ACTION_FILE_BROWSER_INPUT:
        if (!tedit_file_browser_insert(
                &app->file_browser,
                app->file_browser.pending_input,
                app->file_browser.pending_input_length)) {
            (void)snprintf(
                app->file_browser.status,
                sizeof(app->file_browser.status),
                "Filename input is invalid or too long.");
        }
        app->file_browser.pending_input_length = 0U;
        break;
    case ACTION_FILE_BROWSER_BACKSPACE:
        tedit_file_browser_backspace(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_DELETE:
        tedit_file_browser_delete(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_CURSOR_LEFT:
        tedit_file_browser_cursor_left(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_CURSOR_RIGHT:
        tedit_file_browser_cursor_right(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_CURSOR_HOME:
        app->file_browser.filename_cursor = 0U;
        break;
    case ACTION_FILE_BROWSER_CURSOR_END:
        app->file_browser.filename_cursor =
            app->file_browser.filename_length;
        break;
    case ACTION_FILE_BROWSER_SELECT:
        tedit_file_browser_select(
            &app->file_browser,
            app->file_browser.pending_selection);
        break;
    case ACTION_FILE_BROWSER_FOCUS_LIST:
        app->file_browser.focus =
            TEDIT_FILE_BROWSER_FOCUS_LIST;
        break;
    case ACTION_FILE_BROWSER_FOCUS_NAME:
        if (app->file_browser.mode ==
            TEDIT_FILE_BROWSER_SAVE_AS) {
            app->file_browser.focus =
                TEDIT_FILE_BROWSER_FOCUS_NAME;
        }
        break;
    case ACTION_NONE: case ACTION_COUNT: break;
    default: break;
    }
    app->needs_redraw = true;
}

/*
 * Bracketed paste arrives as one input event per byte.  Bytes the editor would
 * insert as pasted text are collected and inserted with one edit, so a paste
 * is one undo step instead of one per byte.  A paste longer than one batch
 * becomes a few edits; a CR ending one batch still pairs with an LF that
 * starts the next.
 */
typedef struct TeditAppPasteBatch {
    TeditTab *tab;
    size_t length;
    uint8_t data[TEDIT_INPUT_EVENT_CAPACITY * 4U];
} TeditAppPasteBatch;

static void tedit_app_flush_paste(TeditApp *app, TeditAppPasteBatch *batch) {
    TeditEditor *editor;
    const uint8_t *data = batch->data;
    size_t length = batch->length;
    batch->length = 0U;
    if (batch->tab == NULL || length == 0U) return;
    editor = &batch->tab->editor;
    if (editor->kind == TEDIT_EDITOR_TEXT && editor->paste_pending_cr && data[0] == (uint8_t)'\n') {
        data++;
        length--;
    }
    if (length > 0U) {
        bool ends_with_cr = data[length - 1U] == (uint8_t)'\r';
        (void)tedit_editor_paste(editor, data, length);
        editor->paste_pending_cr = editor->kind == TEDIT_EDITOR_TEXT && ends_with_cr;
    }
    editor->viewport_detached = false;
    app->needs_redraw = true;
}

static void tedit_app_process_input(TeditApp *app) {
    TeditInputEvent event;
    TeditAppPasteBatch batch;
    batch.tab = NULL;
    batch.length = 0U;
    while (tedit_input_next(&app->input, &event)) {
        TeditTab *tab = tedit_app_active_tab(app);
        if (tab != NULL) {
            TeditAction action =
                app->file_browser.active ?
                tedit_file_browser_input_action(
                    &app->file_browser, &event) :
                tab->kind == TEDIT_TAB_SERIAL ?
                tedit_ui_input_action_for_terminal(
                    &tab->ui, &tab->emulator, &event) :
                tedit_editor_ui_input_action(
                    &tab->ui, &tab->editor, &event);
            bool is_paste = !app->file_browser.active && tab->kind != TEDIT_TAB_SERIAL &&
                            tab->editor.kind == TEDIT_EDITOR_TEXT &&
                            action == ACTION_EDITOR_INPUT && tab->editor.pending_input_paste;
            if (is_paste && (batch.tab != tab ||
                             batch.length + tab->editor.pending_input_length > sizeof(batch.data))) {
                tedit_app_flush_paste(app, &batch);
            }
            if (is_paste) {
                batch.tab = tab;
                memcpy(batch.data + batch.length, tab->editor.pending_input,
                       tab->editor.pending_input_length);
                batch.length += tab->editor.pending_input_length;
                tab->editor.pending_input_length = 0U;
                tab->editor.pending_input_paste = false;
                continue;
            }
            tedit_app_flush_paste(app, &batch);
            tedit_app_action(app, action);
        }
    }
    tedit_app_flush_paste(app, &batch);
}

/*
 * Non-interactive exit (signal, hangup, I/O failure).  The interactive quit
 * path only finishes once every editor tab is saved or discarded, so any tab
 * still dirty at shutdown is written to a recovery file.
 */
static void tedit_app_request_exit(TeditApp *app, const char *reason) {
    if (app->exit_reason == NULL) app->exit_reason = reason;
    app->should_quit = true;
}

/* ---- Emergency recovery of unsaved editor tabs ------------------------ */

typedef struct TeditAppRecovery {
    size_t count;
    bool written[TEDIT_TAB_CAPACITY];
    char titles[TEDIT_TAB_CAPACITY][TEDIT_TAB_TITLE_CAPACITY];
    char paths[TEDIT_TAB_CAPACITY][TEDIT_FILE_PATH_CAPACITY];
    char errors[TEDIT_TAB_CAPACITY][TEDIT_FILE_ERROR_CAPACITY];
} TeditAppRecovery;

/* Static storage: nothing has to be allocated while the process exits. */
static TeditAppRecovery tedit_app_recovery_report;

/*
 * Writes every editor tab that is still dirty at shutdown.  The interactive
 * quit path only completes after each dirty tab was saved or discarded, so a
 * dirty tab here means an exit by signal, hangup, or I/O failure.
 */
static void tedit_app_write_recovery(TeditApp *app, TeditAppRecovery *report) {
    size_t index;
    memset(report, 0, sizeof(*report));
    for (index = 0U; index < app->tab_count; index++) {
        TeditTab *tab = &app->tabs[index];
        size_t slot = report->count;
        if (tab->kind == TEDIT_TAB_SERIAL || !tedit_document_is_dirty(&tab->editor.document)) continue;
        (void)snprintf(report->titles[slot], sizeof(report->titles[slot]), "%s", tab->title);
        report->written[slot] = tedit_file_write_document_recovery(
            &tab->editor.document, &tab->editor.file, report->paths[slot],
            report->errors[slot], sizeof(report->errors[slot]));
        report->count++;
    }
}

/* Runs after the terminal is restored so the report is readable. */
static int tedit_app_report_exit(const TeditAppRecovery *report, const char *reason) {
    size_t index;
    if (reason == NULL && report->count == 0U) return 0;
    if (reason == NULL) reason = "unexpected exit";
    (void)fprintf(stderr, "tedit: %s.\n", reason);
    for (index = 0U; index < report->count; index++) {
        if (report->written[index]) {
            (void)fprintf(stderr, "tedit: unsaved changes in \"%s\" were written to %s\n",
                          report->titles[index], report->paths[index]);
        } else {
            (void)fprintf(stderr, "tedit: could not write a recovery copy of \"%s\": %s\n",
                          report->titles[index], report->errors[index]);
        }
    }
    return 1;
}

/* SIGTSTP: give the terminal back to the shell before stopping. */
static int tedit_app_suspend(TeditApp *app) {
#ifndef _WIN32
    tedit_terminal_restore(&app->terminal);
    (void)raise(SIGSTOP);
    return TEDIT_TERMINAL_SIGNAL_RESUMED;
#else
    (void)app;
    return 0;
#endif
}

/* SIGCONT: the shell may have changed modes and screens while stopped. */
static void tedit_app_resume(TeditApp *app) {
    char error[160];
    int input_fd = app->terminal.input_fd, output_fd = app->terminal.output_fd;
    tedit_terminal_restore(&app->terminal);
    if (!tedit_terminal_start(&app->terminal, input_fd, output_fd, error, sizeof(error))) {
        tedit_app_request_exit(app, "terminal setup failed after resume");
        return;
    }
    app->renderer.force_full = true;
    app->needs_redraw = true;
}

static void tedit_app_redraw(TeditApp *app) {
    TeditTabLabel labels[TEDIT_TAB_CAPACITY];
    TeditTab *tab;
    size_t index;
    if (!app->needs_redraw) return;
    tab = tedit_app_active_tab(app); if (tab == NULL) return;
    for (index = 0U; index < app->tab_count; index++) {
        TeditTab *label_tab = &app->tabs[index];
        labels[index] = (TeditTabLabel){
            .title = label_tab->title,
            .connected = label_tab->kind == TEDIT_TAB_SERIAL && label_tab->serial.fd >= 0,
            .dirty = label_tab->kind != TEDIT_TAB_SERIAL &&
                     tedit_document_is_dirty(&label_tab->editor.document),
            .kind_marker = label_tab->kind == TEDIT_TAB_SERIAL ? 'S' :
                           label_tab->kind == TEDIT_TAB_HEX_EDITOR ? 'H' : 'T'
        };
    }
    tab->ui.suppress_cursor = app->file_browser.active;
    if (tab->kind == TEDIT_TAB_SERIAL) {
        if (!tab->ui.hex_open) {
            tab->ui.scroll_offset = tab->emulator.view_offset;
            tab->ui.follow = tab->emulator.follow;
        }
        tedit_ui_render(&tab->ui, &app->renderer, &tab->serial, &tab->emulator,
                         labels, app->tab_count, app->active_tab);
    } else {
        tedit_editor_ui_render(&tab->ui, &tab->editor, &app->renderer,
                                labels, app->tab_count, app->active_tab);
    }
    tab->ui.suppress_cursor = false;
    if (app->file_browser.active) {
        tedit_file_browser_render(
            &app->file_browser, &app->renderer,
            tab->ui.cursor_style);
    }
    if (tedit_renderer_present(&app->renderer, app->terminal.output_fd)) app->needs_redraw = false;
    else tedit_app_request_exit(app, "terminal output failed");
}

static void tedit_app_process_serial_event(TeditApp *app, size_t tab_index, short revents) {
    TeditTab *tab = &app->tabs[tab_index];
    char error[160];
    bool hangup = (revents & (POLLERR | POLLHUP | POLLNVAL)) != 0;
    if (tab->kind != TEDIT_TAB_SERIAL) return;
    /* Drain bytes received before an unplug/hangup before closing the port. */
    if ((revents & POLLNVAL) == 0 && (revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        bool read_ok = tedit_serial_read_available(&tab->serial, tedit_app_receive_serial, tab,
                                                    error, sizeof(error));
        app->needs_redraw = true;
        if (!read_ok && !hangup) {
            tedit_serial_close(&tab->serial); tedit_ui_set_status(&tab->ui, error); return;
        }
    }
    if (hangup) {
        tedit_serial_close(&tab->serial); tedit_ui_set_status(&tab->ui, "Serial device disconnected.");
        app->needs_redraw = true; return;
    }
    if ((revents & POLLOUT) != 0 && !tedit_serial_flush(&tab->serial, error, sizeof(error))) {
        tedit_serial_close(&tab->serial); tedit_ui_set_status(&tab->ui, error); app->needs_redraw = true;
    }
}

static int tedit_app_run_allocated(TeditApp *app_state,
                                    const TeditAppOptions *options) {
/*
 * TeditApp contains the state for up to TEDIT_TAB_CAPACITY editor tabs.
 * In particular, every editor owns a bounded diagnostics buffer.  Keeping
 * the aggregate on the main thread's stack can exceed the common 8 MiB
 * process stack limit before terminal setup even begins.  The public entry
 * point therefore owns this state on the heap; this alias keeps the
 * established field access readable inside the event loop.
 */
#define app (*app_state)
    char error[160];
    size_t startup_count, startup_index;
    size_t startup_sources[TEDIT_TAB_CAPACITY] = { 0U };
    memset(&app, 0, sizeof(app));
    app.next_tab_id = 1U;
    tedit_input_init(&app.input);
    tedit_file_browser_init(&app.file_browser);
    app.osc52_enabled = options != NULL && options->osc52_enabled;
    tedit_system_clipboard_init(&app.system_clipboard,
                                 TEDIT_CLIPBOARD_MAX_BYTES);
    error[0] = '\0';
    if (options != NULL) {
        for (startup_index = 0U; startup_index < options->syntax_definition_count;
             startup_index++) {
            if (!tedit_syntax_definition_load(options->syntax_definitions[startup_index],
                                               &app.syntax_definitions[
                                                   app.syntax_definition_count],
                                               error, sizeof(error))) {
                (void)fprintf(stderr, "%s: %s\n",
                              options->syntax_definitions[startup_index],
                              error[0] != '\0' ? error :
                              "cannot load syntax definition");
                return 1;
            }
            app.syntax_definition_count++;
        }
        for (startup_index = 0U; startup_index < options->syntax_plugin_count;
             startup_index++) {
            TeditSyntaxPluginIdentity approved_identity;
            bool approved;
            if (!tedit_syntax_plugin_inspect(options->syntax_plugins[startup_index],
                                              &approved_identity, error,
                                              sizeof(error)) ||
                !tedit_app_plugin_confirmation(&approved_identity, &approved,
                                                error, sizeof(error))) {
                (void)fprintf(stderr, "%s: %s\n",
                              options->syntax_plugins[startup_index],
                              error[0] != '\0' ? error :
                              "native plugin approval failed");
                tedit_app_unload_plugins(&app);
                return 1;
            }
            if (!approved) continue;
            if (!tedit_syntax_plugin_load_identity(
                    &approved_identity,
                    &app.syntax_plugins[app.syntax_plugin_count],
                    error, sizeof(error)) ||
                !tedit_app_plugin_identity_same(
                    &approved_identity,
                    &app.syntax_plugins[app.syntax_plugin_count].identity)) {
                if (app.syntax_plugins[app.syntax_plugin_count].loaded) {
                    tedit_syntax_plugin_unload(
                        &app.syntax_plugins[app.syntax_plugin_count]);
                }
                (void)fprintf(stderr, "%s: %s\n",
                              options->syntax_plugins[startup_index],
                              error[0] != '\0' ? error :
                              "plugin changed after approval");
                tedit_app_unload_plugins(&app);
                return 1;
            }
            app.syntax_plugin_count++;
        }
    }
    tedit_app_load_persistent_plugins(&app);
    app.port_count = tedit_serial_discover(app.ports, TEDIT_SERIAL_PORT_CAPACITY);
    startup_count = options != NULL ? options->startup_count : 0U;
    if (startup_count == 0U) {
        if (!tedit_app_editor_tab_init(
                &app.tabs[0], app.next_tab_id++,
                TEDIT_EDITOR_TEXT, NULL, 0U, false)) {
            tedit_app_unload_plugins(&app);
            return 1;
        }
        app.tab_count = 1U;
        if (options != NULL) {
            app.tabs[0].ui.cursor_style = options->cursor_style;
        }
    } else {
        for (startup_index = 0U; startup_index < startup_count; startup_index++) {
            const TeditStartupItem *item = &options->startup[startup_index];
            TeditTab *startup_tab = &app.tabs[app.tab_count];
            bool initialized = false;
            if (item->kind == TEDIT_STARTUP_DEVICE) {
                initialized = tedit_app_tab_init(&app, startup_tab, app.next_tab_id++);
                if (initialized) startup_tab->serial.config = options->serial_config;
            } else if (item->kind == TEDIT_STARTUP_TEXT) {
                initialized = tedit_app_editor_tab_init(startup_tab, app.next_tab_id++,
                                                         TEDIT_EDITOR_TEXT,
                                                         (const uint8_t *)item->value,
                                                         strlen(item->value), true);
            } else {
                const char *encoding = strcmp(options->encoding, "auto") == 0 ?
                                       NULL : options->encoding;
                TeditFileResult load_result;
                size_t existing;
                if (tedit_app_find_open_file(
                        &app, item->value, &existing)) {
                    tedit_editor_set_status(
                        &app.tabs[existing].editor,
                        "File is already open in this tab.");
                    app.active_tab = existing;
                    continue;
                }
                initialized = tedit_app_file_tab_init(startup_tab, app.next_tab_id++,
                                                       item->value, encoding, error,
                                                       sizeof(error), &load_result);
                (void)load_result;
            }
            if (!initialized) {
                size_t destroy_index;
                for (destroy_index = 0U; destroy_index < app.tab_count; destroy_index++) {
                    tedit_app_tab_destroy(&app.tabs[destroy_index]);
                }
                (void)fprintf(stderr, "%s\n", error[0] != '\0' ? error :
                              "cannot initialize startup tab");
                tedit_app_unload_plugins(&app);
                return 1;
            }
            if (startup_tab->kind != TEDIT_TAB_SERIAL) {
                tedit_app_apply_syntax(&app, startup_tab);
                if (startup_tab->editor.file.has_path) {
                    size_t existing;
                    if (tedit_app_find_open_file(
                            &app, startup_tab->editor.file.real_path,
                            &existing)) {
                        tedit_app_tab_destroy(startup_tab);
                        tedit_editor_set_status(
                            &app.tabs[existing].editor,
                            "File is already open in this tab.");
                        app.active_tab = existing;
                        continue;
                    }
                }
            }
            startup_tab->ui.cursor_style = options->cursor_style;
            startup_sources[app.tab_count] = startup_index;
            app.tab_count++;
        }
    }
    tedit_terminal_install_signal_handlers();
    if (!tedit_terminal_start(&app.terminal, STDIN_FILENO, STDOUT_FILENO, error, sizeof(error))) {
        (void)fprintf(stderr, "%s\n", error);
        for (startup_index = 0U; startup_index < app.tab_count; startup_index++) {
            tedit_app_tab_destroy(&app.tabs[startup_index]);
        }
        tedit_app_unload_plugins(&app);
        return 1;
    }
    if (!tedit_renderer_resize(&app.renderer, app.terminal.columns, app.terminal.rows) || !tedit_app_resize_emulators(&app)) {
        tedit_terminal_restore(&app.terminal);
        for (startup_index = 0U; startup_index < app.tab_count; startup_index++) {
            tedit_app_tab_destroy(&app.tabs[startup_index]);
        }
        tedit_app_unload_plugins(&app);
        (void)fprintf(stderr, "cannot allocate terminal screen\n"); return 1;
    }
    if (options != NULL && options->startup_count > 0U) {
        for (startup_index = 0U; startup_index < app.tab_count; startup_index++) {
            TeditTab *startup_tab = &app.tabs[startup_index];
            const TeditStartupItem *item =
                &options->startup[startup_sources[startup_index]];
            if (startup_tab->kind == TEDIT_TAB_SERIAL &&
                item->kind == TEDIT_STARTUP_DEVICE) {
                if (!tedit_serial_open(&startup_tab->serial, item->value,
                                        &startup_tab->serial.config, error, sizeof(error))) {
                    tedit_ui_set_status(&startup_tab->ui, error);
                } else {
                    startup_tab->ui.focus = TEDIT_FOCUS_TERMINAL;
                    (void)snprintf(startup_tab->ui.status, sizeof(startup_tab->ui.status),
                                   "Connected to %.140s.", item->value);
                }
            }
        }
    } else if (options != NULL && options->connect_on_start && app.tabs[0].kind == TEDIT_TAB_SERIAL) {
        if (!tedit_serial_open(&app.tabs[0].serial, options->device,
                                &app.tabs[0].serial.config, error, sizeof(error))) {
            tedit_ui_set_status(&app.tabs[0].ui, error);
        }
    }
    app.active_tab = 0U;
    app.needs_redraw = true;
    while (!app.should_quit) {
        struct pollfd fds[2U + TEDIT_TAB_CAPACITY];
        size_t tab_map[TEDIT_TAB_CAPACITY];
        size_t clipboard_poll_index = SIZE_MAX;
        nfds_t count = 1U;
        int signals, result; uint8_t input[TEDIT_INPUT_READ_CAPACITY]; size_t index;
        fds[0] = (struct pollfd){ .fd = app.terminal.input_fd, .events = POLLIN, .revents = 0 };
        for (index = 0U; index < app.tab_count; index++) {
            if (app.tabs[index].kind == TEDIT_TAB_SERIAL && app.tabs[index].serial.fd >= 0) {
                tab_map[count - 1U] = index;
                fds[count++] = (struct pollfd){ .fd = app.tabs[index].serial.fd,
                    .events = (short)(POLLIN | (app.tabs[index].serial.tx.length > 0U ? POLLOUT : 0)), .revents = 0 };
            } else if (app.tabs[index].kind != TEDIT_TAB_SERIAL &&
                       app.tabs[index].editor.lint.state == TEDIT_LINT_RUNNING &&
                       app.tabs[index].editor.lint.output_fd >= 0) {
                tab_map[count - 1U] = index;
                fds[count++] = (struct pollfd){
                    .fd = app.tabs[index].editor.lint.output_fd,
                    .events = POLLIN, .revents = 0
                };
            }
        }
        {
            short clipboard_events =
                tedit_system_clipboard_events(&app.system_clipboard);
            if (clipboard_events != 0) {
                clipboard_poll_index = (size_t)count;
                fds[count++] = (struct pollfd){
                    .fd = app.system_clipboard.fd,
                    .events = clipboard_events, .revents = 0
                };
            }
        }
        tedit_app_redraw(&app); result = poll(fds, count, TEDIT_POLL_TIMEOUT_MS);
        if (result < 0 && errno != EINTR) tedit_app_request_exit(&app, "poll failed");
        signals = tedit_terminal_take_signals();
        if ((signals & TEDIT_TERMINAL_SIGNAL_TERMINATE) != 0) {
            tedit_app_request_exit(&app, "terminated by signal");
        }
        if ((signals & TEDIT_TERMINAL_SIGNAL_SUSPEND) != 0 && !app.should_quit) {
            signals |= tedit_app_suspend(&app);
        }
        if ((signals & TEDIT_TERMINAL_SIGNAL_RESUMED) != 0 && !app.should_quit) {
            tedit_app_resume(&app);
            signals |= TEDIT_TERMINAL_SIGNAL_RESIZE;
        }
        if ((signals & TEDIT_TERMINAL_SIGNAL_QUIT_REQUEST) != 0 && !app.should_quit) {
            tedit_app_action(&app, ACTION_QUIT);
        }
        if ((signals & TEDIT_TERMINAL_SIGNAL_RESIZE) != 0 && tedit_terminal_refresh_size(&app.terminal) &&
            tedit_renderer_resize(&app.renderer, app.terminal.columns, app.terminal.rows)) {
            if (tedit_app_resize_emulators(&app)) app.needs_redraw = true;
            else tedit_ui_set_status(&tedit_app_active_tab(&app)->ui, "Terminal screen resize failed.");
        }
        if (result > 0 && (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
            tedit_app_request_exit(&app, "terminal hung up");
        }
        if (result > 0 && (fds[0].revents & POLLIN) != 0) {
            /* Read only what the decoder can queue; unread bytes wait in the terminal for the next pass. */
            size_t room = tedit_input_room(&app.input);
            ssize_t read_count = 0;
            if (room > sizeof(input)) room = sizeof(input);
            if (room > 0U) read_count = tedit_terminal_read_input(&app.terminal, input, room);
            if (read_count > 0) {
                size_t fed = 0U;
                while (fed < (size_t)read_count) {
                    fed += tedit_input_feed(&app.input, input + fed, (size_t)read_count - fed);
                    if (fed < (size_t)read_count) tedit_app_process_input(&app);
                }
            } else if (read_count < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
                app.should_quit = true;
            }
        }
        if (result > 0) {
            for (index = 1U; index < (size_t)count; index++) {
                TeditTab *event_tab;
                if (index == clipboard_poll_index) continue;
                event_tab = &app.tabs[tab_map[index - 1U]];
                if (fds[index].revents == 0) continue;
                if (event_tab->kind == TEDIT_TAB_SERIAL) {
                    tedit_app_process_serial_event(&app, tab_map[index - 1U],
                                                    fds[index].revents);
                } else if (tedit_lint_process(&event_tab->editor.lint,
                                               fds[index].revents)) {
                    tedit_app_lint_status(event_tab);
                    app.needs_redraw = true;
                }
            }
        }
        for (index = 0U; index < app.tab_count; index++) {
            if (app.tabs[index].kind != TEDIT_TAB_SERIAL &&
                tedit_lint_process(&app.tabs[index].editor.lint, 0)) {
                tedit_app_lint_status(&app.tabs[index]);
                app.needs_redraw = true;
            }
        }
        tedit_app_system_clipboard_result(
            &app, tedit_system_clipboard_process(
                      &app.system_clipboard,
                      clipboard_poll_index != SIZE_MAX ?
                      fds[clipboard_poll_index].revents : 0));
        /*
         * Terminal emulators are allowed to deliver an escape sequence in
         * more than one read.  Only turn a pending ESC into a standalone
         * Escape key after no terminal byte extended it for a poll interval;
         * flushing it after every serial event splits F-keys and cursor keys
         * into unrelated bytes, while waiting for an idle poll starves the
         * flush whenever a serial tab is busy.
         */
        if (result == 0) tedit_input_timeout(&app.input);
        else tedit_input_expire(&app.input, TEDIT_POLL_TIMEOUT_MS);
        tedit_app_process_input(&app);
    }
    /*
     * Recovery copies come first: on Windows, restoring the console releases
     * a pending close/logoff event and the process may end right afterwards.
     * The terminal is then restored before serial ports are closed, because
     * close() can wait for a transmit queue stalled by flow control.
     */
    tedit_app_write_recovery(&app, &tedit_app_recovery_report);
    tedit_terminal_restore(&app.terminal);
    for (size_t index = 0U; index < app.tab_count; index++) tedit_app_tab_destroy(&app.tabs[index]);
    free(app.clipboard.data);
    tedit_system_clipboard_destroy(&app.system_clipboard);
    tedit_file_browser_destroy(&app.file_browser);
    tedit_renderer_destroy(&app.renderer);
    tedit_app_unload_plugins(&app);
    return tedit_app_report_exit(&tedit_app_recovery_report, app.exit_reason);
#undef app
}

int tedit_app_run(const TeditAppOptions *options) {
    TeditApp *app;
    int result;

    app = malloc(sizeof(*app));
    if (app == NULL) {
        (void)fprintf(stderr, "cannot allocate application state\n");
        return 1;
    }
    result = tedit_app_run_allocated(app, options);
    free(app);
    return result;
}
