#include "tuicon/app.h"
#include "tuicon/editor_ui.h"
#include "tuicon/plugin_trust.h"
#include "tuicon/unicode.h"
#include "tuicon/poll.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    TUICON_POLL_TIMEOUT_MS = 50, TUICON_INPUT_READ_CAPACITY = 4096,
    TUICON_SCROLL_STEP_BYTES = 32, TUICON_CLIPBOARD_MAX_BYTES = 64U * 1024U * 1024U
};

static TuiconTab *tuicon_app_active_tab(TuiconApp *app) {
    return app != NULL && app->active_tab < app->tab_count ? &app->tabs[app->active_tab] : NULL;
}

/* Terminal history is measured in rendered rows; HEX history uses RX bytes. */
static size_t tuicon_app_scroll_limit(const TuiconTab *tab) {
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

static void tuicon_app_unload_plugins(TuiconApp *app) {
    size_t index;
    if (app == NULL) return;
    for (index = 0U; index < app->syntax_plugin_count; index++) {
        tuicon_syntax_plugin_unload(&app->syntax_plugins[index]);
    }
    app->syntax_plugin_count = 0U;
}

static bool tuicon_app_plugin_identity_same(
    const TuiconSyntaxPluginIdentity *left,
    const TuiconSyntaxPluginIdentity *right) {
    return left->device == right->device && left->inode == right->inode &&
           left->size == right->size &&
           left->mtime_seconds == right->mtime_seconds &&
           left->mtime_nanoseconds == right->mtime_nanoseconds &&
           strcmp(left->real_path, right->real_path) == 0;
}

static void tuicon_app_load_persistent_plugins(TuiconApp *app) {
    char paths[TUICON_PLUGIN_PATH_CAPACITY]
              [TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char error[TUICON_APP_ERROR_CAPACITY];
    size_t path_count = 0U;
    size_t path_index;
    if (!tuicon_plugin_registry_list(
            paths, TUICON_PLUGIN_PATH_CAPACITY, &path_count,
            error, sizeof(error))) {
        (void)fprintf(
            stderr, "TUICON persistent plugins: %s\n",
            error[0] != '\0' ? error : "cannot read plugin registry");
        return;
    }
    for (path_index = 0U; path_index < path_count; path_index++) {
        TuiconSyntaxPluginIdentity identity;
        TuiconSyntaxPlugin plugin;
        bool trusted = false;
        bool duplicate = false;
        size_t loaded_index;
        error[0] = '\0';
        if (!tuicon_syntax_plugin_inspect(
                paths[path_index], &identity, error, sizeof(error))) {
            (void)fprintf(
                stderr, "%s: persistent plugin unavailable: %s\n",
                paths[path_index],
                error[0] != '\0' ? error : "inspection failed");
            continue;
        }
        if (!tuicon_plugin_trust_contains(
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
            if (tuicon_app_plugin_identity_same(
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
            TUICON_PLUGIN_PATH_CAPACITY) {
            (void)fprintf(
                stderr,
                "TUICON persistent plugin limit reached (%u); "
                "remaining plugins were not loaded.\n",
                (unsigned)TUICON_PLUGIN_PATH_CAPACITY);
            return;
        }
        memset(&plugin, 0, sizeof(plugin));
        if (!tuicon_syntax_plugin_load(
                identity.real_path, &plugin, error, sizeof(error)) ||
            !tuicon_app_plugin_identity_same(
                &identity, &plugin.identity)) {
            if (plugin.loaded) tuicon_syntax_plugin_unload(&plugin);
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
            tuicon_syntax_plugin_unload(&plugin);
            continue;
        }
        app->syntax_plugins[app->syntax_plugin_count] = plugin;
        app->syntax_plugin_count++;
    }
}

static bool tuicon_app_plugin_confirmation(
    const TuiconSyntaxPluginIdentity *identity, bool *approved,
    char *error, size_t error_capacity) {
    uint8_t answer[64];
    ssize_t count;
    bool trusted = false;
    *approved = false;
    error[0] = '\0';
    if (tuicon_plugin_trust_contains(identity, &trusted, error, error_capacity) &&
        trusted) {
        if (!tuicon_plugin_registry_add(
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
        "\nTUICON native syntax plugin warning:\n"
        "  %s\n"
        "This shared object can execute arbitrary code inside TUICON.\n"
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
            if (!tuicon_plugin_trust_add(
                    identity, error, error_capacity) ||
                !tuicon_plugin_registry_add(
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

static bool tuicon_app_resize_emulators(TuiconApp *app) {
    int columns, rows;
    size_t index;
    if (app == NULL) return false;
    columns = app->terminal.columns - 6;
    rows = app->terminal.rows - 7;
    if (columns <= 0 || rows <= 0) return false;
    for (index = 0U; index < app->tab_count; index++) {
        if (app->tabs[index].kind == TUICON_TAB_SERIAL) {
            if (!tuicon_terminal_emulator_resize(&app->tabs[index].emulator, columns, rows)) return false;
            if (!app->tabs[index].ui.hex_open) {
                app->tabs[index].ui.scroll_offset = app->tabs[index].emulator.view_offset;
            }
        }
    }
    return true;
}

static void tuicon_app_copy_ports_to_tab(const TuiconApp *app, TuiconTab *tab) {
    char selected[TUICON_SERIAL_PATH_CAPACITY];
    size_t index;
    if (app == NULL || tab == NULL || tab->kind != TUICON_TAB_SERIAL) return;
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

static bool tuicon_app_tab_init(TuiconApp *app, TuiconTab *tab, unsigned id) {
    int result;
    if (app == NULL || tab == NULL) return false;
    memset(tab, 0, sizeof(*tab));
    tab->id = id; tab->kind = TUICON_TAB_SERIAL; tab->log_fd = -1;
    result = snprintf(tab->title, sizeof(tab->title), "Terminal %u", id);
    if (result < 0 || (size_t)result >= sizeof(tab->title)) return false;
    tuicon_ui_init(&tab->ui); tuicon_serial_init(&tab->serial);
    if (!tuicon_terminal_emulator_init(&tab->emulator, app->terminal.columns > 6 ? app->terminal.columns - 6 : 80,
                                       app->terminal.rows > 7 ? app->terminal.rows - 7 : 24)) {
        tuicon_serial_destroy(&tab->serial);
        return false;
    }
    tuicon_app_copy_ports_to_tab(app, tab);
    return true;
}

static const char *tuicon_app_basename(const char *path) {
    const char *slash;
    if (path == NULL || path[0] == '\0') return "Untitled";
    slash = strrchr(path, '/');
    return slash != NULL && slash[1] != '\0' ? slash + 1 : path;
}

static void tuicon_app_apply_syntax(TuiconApp *app, TuiconTab *tab) {
    uint8_t first_line[256];
    size_t first_length, index;
    const char *path;
    if (app == NULL || tab == NULL || tab->kind != TUICON_TAB_TEXT_EDITOR) return;
    first_length = tuicon_document_line_end(&tab->editor.document, 0U);
    if (first_length > sizeof(first_line)) first_length = sizeof(first_line);
    if (first_length > 0U) {
        (void)tuicon_document_copy(&tab->editor.document, 0U, first_line, first_length);
    }
    path = tab->editor.file.has_path ? tab->editor.file.display_path : NULL;
    tab->editor.syntax_plugin = NULL;
    for (index = 0U; index < app->syntax_plugin_count; index++) {
        if (tuicon_syntax_plugin_matches(&app->syntax_plugins[index], path,
                                         first_line, first_length)) {
            tab->editor.syntax_plugin = &app->syntax_plugins[index];
            tab->editor.syntax_enabled = true;
            tab->editor.syntax_valid_lines = 0U;
            tab->editor.syntax_document_state = UINT64_MAX;
            return;
        }
    }
    for (index = 0U; index < app->syntax_definition_count; index++) {
        if (tuicon_syntax_definition_matches(&app->syntax_definitions[index], path,
                                             first_line, first_length)) {
            tab->editor.syntax = app->syntax_definitions[index];
            tab->editor.syntax_enabled = true;
            tab->editor.syntax_valid_lines = 0U;
            tab->editor.syntax_document_state = UINT64_MAX;
            return;
        }
    }
    tab->editor.syntax_enabled = tuicon_syntax_detect(path, first_line, first_length,
                                                       &tab->editor.syntax);
    tab->editor.syntax_valid_lines = 0U;
    tab->editor.syntax_document_state = UINT64_MAX;
}

static bool tuicon_app_set_syntax(TuiconApp *app, TuiconTab *tab,
                                  const char *name) {
    size_t index;
    if (tab->kind != TUICON_TAB_TEXT_EDITOR || name == NULL) return false;
    tab->editor.syntax_plugin = NULL;
    if (strcmp(name, "auto") == 0) {
        tuicon_app_apply_syntax(app, tab); return true;
    }
    if (strcmp(name, "none") == 0 || strcmp(name, "off") == 0) {
        tab->editor.syntax_enabled = false;
    } else if (strcmp(name, "c") == 0) {
        tuicon_syntax_builtin_c(&tab->editor.syntax);
        tab->editor.syntax_enabled = true;
    } else if (strcmp(name, "cpp") == 0 || strcmp(name, "c++") == 0) {
        tuicon_syntax_builtin_cpp(&tab->editor.syntax);
        tab->editor.syntax_enabled = true;
    } else if (strcmp(name, "python") == 0 || strcmp(name, "py") == 0) {
        tuicon_syntax_builtin_python(&tab->editor.syntax);
        tab->editor.syntax_enabled = true;
    } else if (strcmp(name, "markdown") == 0 || strcmp(name, "md") == 0) {
        tuicon_syntax_builtin_markdown(&tab->editor.syntax);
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

static bool tuicon_app_editor_tab_init(TuiconTab *tab, unsigned id, TuiconEditorKind kind,
                                       const uint8_t *text, size_t length, bool dirty) {
    int result;
    if (tab == NULL) return false;
    memset(tab, 0, sizeof(*tab));
    tab->id = id;
    tab->kind = kind == TUICON_EDITOR_HEX ? TUICON_TAB_HEX_EDITOR : TUICON_TAB_TEXT_EDITOR;
    tuicon_ui_init(&tab->ui);
    tuicon_editor_init(&tab->editor, kind);
    if (kind == TUICON_EDITOR_TEXT && !tuicon_editor_new_text(&tab->editor, text, length, dirty)) {
        tuicon_editor_destroy(&tab->editor); return false;
    }
    if (kind == TUICON_EDITOR_HEX && !tuicon_document_set(&tab->editor.document, text, length)) {
        tuicon_editor_destroy(&tab->editor); return false;
    }
    result = snprintf(tab->title, sizeof(tab->title), "%s %u",
                      kind == TUICON_EDITOR_HEX ? "HEX" : "Text", id);
    if (result < 0 || (size_t)result >= sizeof(tab->title)) {
        tuicon_editor_destroy(&tab->editor); return false;
    }
    (void)snprintf(tab->ui.status, sizeof(tab->ui.status), "Editor ready.");
    return true;
}

static bool tuicon_app_file_tab_init(TuiconTab *tab, unsigned id, const char *path,
                                     const char *encoding, char *error, size_t error_capacity,
                                     TuiconFileResult *load_result) {
    TuiconFileResult result;
    if (!tuicon_app_editor_tab_init(tab, id, TUICON_EDITOR_TEXT, NULL, 0U, false)) return false;
    result = tuicon_editor_open(&tab->editor, path, encoding, error, error_capacity);
    if (result == TUICON_FILE_OK) {
        const char *base = tuicon_app_basename(path);
        tab->kind = tab->editor.kind == TUICON_EDITOR_HEX ?
                    TUICON_TAB_HEX_EDITOR : TUICON_TAB_TEXT_EDITOR;
        (void)snprintf(tab->title, sizeof(tab->title), "%.48s", base);
    } else if (result == TUICON_FILE_IO_ERROR) {
        struct stat status;
        if (stat(path, &status) != 0 && errno == ENOENT &&
            tuicon_file_prepare_new(path, &tab->editor.file, error, error_capacity) == TUICON_FILE_OK) {
            const char *base = tuicon_app_basename(path);
            (void)snprintf(tab->title, sizeof(tab->title), "%.48s", base);
            result = TUICON_FILE_OK;
            tuicon_editor_set_status(&tab->editor, "New file; it will be created on save.");
        }
    } else if (result == TUICON_FILE_NEEDS_ENCODING) {
        (void)snprintf(tab->editor.pending_path, sizeof(tab->editor.pending_path), "%s", path);
        tab->editor.modal = TUICON_EDITOR_MODAL_ENCODING;
        tab->editor.input[0] = '\0'; tab->editor.input_length = 0U; tab->editor.input_cursor = 0U;
        (void)snprintf(tab->title, sizeof(tab->title), "%.48s", tuicon_app_basename(path));
    }
    if (load_result != NULL) *load_result = result;
    if (result != TUICON_FILE_OK && result != TUICON_FILE_NEEDS_ENCODING) {
        tuicon_editor_destroy(&tab->editor); memset(tab, 0, sizeof(*tab)); return false;
    }
    return true;
}

static void tuicon_app_tab_destroy(TuiconTab *tab) {
    if (tab == NULL) return;
    if (tab->kind == TUICON_TAB_SERIAL) {
        if (tab->log_fd >= 0) (void)close(tab->log_fd);
        tab->log_fd = -1; tab->ui.logging_enabled = false;
        tuicon_serial_destroy(&tab->serial);
        tuicon_terminal_emulator_destroy(&tab->emulator);
    } else {
        tuicon_editor_destroy(&tab->editor);
    }
    memset(tab, 0, sizeof(*tab));
}

static TuiconFocus tuicon_app_focus_step(const TuiconTab *tab, int direction) {
    TuiconFocus focus = tab->ui.focus;
    unsigned attempts;
    for (attempts = 0U; attempts < TUICON_FOCUS_COUNT; attempts++) {
        focus = direction > 0 ? (TuiconFocus)((focus + 1) % TUICON_FOCUS_COUNT)
                              : (focus == TUICON_FOCUS_PORTS ? TUICON_FOCUS_COUNT - 1 : (TuiconFocus)(focus - 1));
        if (focus != TUICON_FOCUS_SEND || tab->ui.ports_open) return focus;
    }
    return tab->ui.focus;
}

static bool tuicon_app_log_write_all(int fd, const uint8_t *data, size_t length) {
    while (length > 0U) {
        ssize_t written = write(fd, data, length);
        if (written > 0) { data += (size_t)written; length -= (size_t)written; }
        else if (written < 0 && errno == EINTR) continue;
        else return false;
    }
    return true;
}

static void tuicon_app_log_bytes(TuiconTab *tab, const char *direction, const uint8_t *data, size_t length) {
    char line[2048];
    size_t index, used = 0U;
    if (tab == NULL || tab->log_fd < 0 || data == NULL || length == 0U) return;
    if (tab->ui.log_raw) {
        uint8_t header[5];
        uint32_t record_length = length > UINT32_MAX ? UINT32_MAX : (uint32_t)length;
        header[0] = direction[0] == 'R' ? (uint8_t)'R' : (uint8_t)'T';
        header[1] = (uint8_t)(record_length >> 24U); header[2] = (uint8_t)(record_length >> 16U);
        header[3] = (uint8_t)(record_length >> 8U); header[4] = (uint8_t)record_length;
        (void)tuicon_app_log_write_all(tab->log_fd, header, sizeof(header));
        (void)tuicon_app_log_write_all(tab->log_fd, data, length);
        return;
    }
    (void)snprintf(line, sizeof(line), "%s ", direction); used = strlen(line);
    for (index = 0U; index < length && used + 4U < sizeof(line); index++) {
        int result = snprintf(line + used, sizeof(line) - used, "%02X ", data[index]);
        if (result < 0) return;
        used += (size_t)result;
    }
    if (used + 1U < sizeof(line)) line[used++] = '\n';
    (void)tuicon_app_log_write_all(tab->log_fd, (const uint8_t *)line, used);
}

static void tuicon_app_receive_serial(void *context, const uint8_t *data, size_t length) {
    TuiconTab *tab = context;
    if (tab == NULL || data == NULL || length == 0U) return;
    /* scroll_offset is measured from the live end of the RX ring.  Preserve
     * the inspected position while new bytes arrive instead of letting the
     * detached view drift back toward live output. */
    if (tab->ui.hex_open && !tab->ui.follow && tab->ui.scroll_offset > 0U) {
        size_t limit = tuicon_app_scroll_limit(tab);
        size_t remaining = limit > tab->ui.scroll_offset ?
                           limit - tab->ui.scroll_offset : 0U;
        tab->ui.scroll_offset += length < remaining ? length : remaining;
    }
    tuicon_terminal_emulator_feed(&tab->emulator, data, length);
    if (!tab->ui.hex_open) tab->ui.scroll_offset = tab->emulator.view_offset;
    tuicon_app_log_bytes(tab, "RX", data, length);
}

static bool tuicon_app_log_open(TuiconTab *tab) {
    char filename[64];
    int result, fd;
    if (tab == NULL) return false;
    result = snprintf(filename, sizeof(filename), "tuicon-capture-tab-%u.log", tab->id);
    if (result < 0 || (size_t)result >= sizeof(filename)) return false;
    fd = open(filename, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    tab->log_fd = fd;
    return true;
}

static void tuicon_app_apply_config(TuiconTab *tab, const TuiconSerialConfig *candidate) {
    char error[160];
    if (tab->serial.fd >= 0 && !tuicon_serial_reconfigure(&tab->serial, candidate, error, sizeof(error))) {
        tuicon_ui_set_status(&tab->ui, error);
    } else {
        tab->serial.config = *candidate;
        tuicon_ui_set_status(&tab->ui, tab->serial.fd >= 0 ? "Serial settings applied." : "Settings will apply on connect.");
    }
}

static void tuicon_app_apply_settings(TuiconTab *tab, int direction) {
    static const unsigned baud_rates[] = { 50U, 75U, 110U, 134U, 150U, 200U, 300U, 600U, 1200U, 1800U,
                                           2400U, 4800U, 9600U, 19200U, 38400U, 57600U, 115200U, 230400U,
                                           460800U, 921600U };
    TuiconSerialConfig candidate = tab->serial.config;
    size_t index;
    if (tab->ui.setting_index == 6U) {
        (void)direction; tab->ui.wrap_text = !tab->ui.wrap_text;
        tuicon_ui_set_status(&tab->ui, tab->ui.wrap_text ? "Text wrap enabled." : "Text wrap disabled.");
        return;
    }
    if (tab->ui.setting_index == 7U) {
        (void)direction;
        tab->ui.cursor_style = tab->ui.cursor_style == TUICON_CURSOR_BLOCK ? TUICON_CURSOR_UNDERLINE : TUICON_CURSOR_BLOCK;
        tuicon_ui_set_status(&tab->ui, tab->ui.cursor_style == TUICON_CURSOR_UNDERLINE ? "Input cursor: underline." : "Input cursor: block.");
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
    case 2U: candidate.parity = direction > 0 ? (candidate.parity == TUICON_PARITY_ODD ? TUICON_PARITY_NONE : (TuiconParity)(candidate.parity + 1)) : (candidate.parity == TUICON_PARITY_NONE ? TUICON_PARITY_ODD : (TuiconParity)(candidate.parity - 1)); break;
    case 3U: candidate.stop_bits = candidate.stop_bits == 1U ? 2U : 1U; break;
    case 4U: candidate.flow_control = direction > 0 ? (candidate.flow_control == TUICON_FLOW_HARDWARE ? TUICON_FLOW_NONE : (TuiconFlowControl)(candidate.flow_control + 1)) : (candidate.flow_control == TUICON_FLOW_NONE ? TUICON_FLOW_HARDWARE : (TuiconFlowControl)(candidate.flow_control - 1)); break;
    case 5U: candidate.dtr = !candidate.dtr; candidate.rts = !candidate.rts; break;
    default: return;
    }
    tuicon_app_apply_config(tab, &candidate);
}

static unsigned tuicon_app_current_setting_choice(const TuiconTab *tab) {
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
    case 7U: return tab->ui.cursor_style == TUICON_CURSOR_UNDERLINE ? 1U : 0U;
    default: return 0U;
    }
}

static void tuicon_app_apply_setting_choice(TuiconTab *tab) {
    static const unsigned baud_rates[] = { 50U, 75U, 110U, 134U, 150U, 200U, 300U, 600U, 1200U, 1800U,
                                           2400U, 4800U, 9600U, 19200U, 38400U, 57600U, 115200U, 230400U,
                                           460800U, 921600U };
    TuiconSerialConfig candidate = tab->serial.config;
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
    case 2U: candidate.parity = (TuiconParity)(tab->ui.setting_choice % 3U); break;
    case 3U: candidate.stop_bits = 1U + tab->ui.setting_choice % 2U; break;
    case 4U: candidate.flow_control = (TuiconFlowControl)(tab->ui.setting_choice % 3U); break;
    case 5U: candidate.dtr = (tab->ui.setting_choice & 1U) != 0U; candidate.rts = (tab->ui.setting_choice & 2U) != 0U; break;
    case 6U: tab->ui.wrap_text = tab->ui.setting_choice == 0U; tuicon_ui_set_status(&tab->ui, tab->ui.wrap_text ? "Text wrap enabled." : "Text wrap disabled."); return;
    case 7U:
        tab->ui.cursor_style = tab->ui.setting_choice == 1U ? TUICON_CURSOR_UNDERLINE : TUICON_CURSOR_BLOCK;
        tuicon_ui_set_status(&tab->ui, tab->ui.cursor_style == TUICON_CURSOR_UNDERLINE ? "Input cursor: underline." : "Input cursor: block.");
        return;
    default: return;
    }
    tuicon_app_apply_config(tab, &candidate);
}

static void tuicon_app_apply_custom_baud(TuiconTab *tab) {
    TuiconSerialConfig candidate = tab->serial.config;
    size_t index;
    unsigned baud = 0U;
    if (tab->ui.custom_baud_length == 0U) { tuicon_ui_set_status(&tab->ui, "Enter a custom baud rate."); return; }
    for (index = 0U; index < tab->ui.custom_baud_length; index++) {
        unsigned digit;
        if (tab->ui.custom_baud[index] < '0' || tab->ui.custom_baud[index] > '9') { tuicon_ui_set_status(&tab->ui, "Custom baud must contain digits only."); return; }
        digit = (unsigned)(tab->ui.custom_baud[index] - '0');
        if (baud > (4000000U - digit) / 10U) { tuicon_ui_set_status(&tab->ui, "Custom baud must be between 1 and 4000000."); return; }
        baud = baud * 10U + digit;
    }
    candidate.baud_rate = baud;
    if (!tuicon_serial_config_valid(&candidate)) { tuicon_ui_set_status(&tab->ui, "This platform does not support that baud rate."); return; }
    tuicon_app_apply_config(tab, &candidate); tab->ui.custom_baud_open = false;
}

static int tuicon_app_hex_value(char character) {
    if (character >= '0' && character <= '9') return character - '0';
    if (character >= 'a' && character <= 'f') return character - 'a' + 10;
    if (character >= 'A' && character <= 'F') return character - 'A' + 10;
    return -1;
}

static bool tuicon_app_queue_hex(TuiconTab *tab, char *error, size_t error_capacity) {
    uint8_t bytes[512]; size_t byte_count = 0U, index = 0U; int high = -1;
    while (index < tab->ui.hex_editor_length) {
        char character = tab->ui.hex_editor[index++]; int value;
        if (character == '0' && index < tab->ui.hex_editor_length && (tab->ui.hex_editor[index] == 'x' || tab->ui.hex_editor[index] == 'X') && high < 0) { index++; continue; }
        if (character == ' ' || character == '\t' || character == '\r' || character == '\n' || character == ',') continue;
        value = tuicon_app_hex_value(character);
        if (value < 0) { (void)snprintf(error, error_capacity, "Invalid HEX character: %c", character); return false; }
        if (high < 0) high = value;
        else { if (byte_count == sizeof(bytes)) { (void)snprintf(error, error_capacity, "HEX input exceeds %zu bytes.", sizeof(bytes)); return false; } bytes[byte_count++] = (uint8_t)((unsigned)high << 4U | (unsigned)value); high = -1; }
    }
    if (high >= 0) { (void)snprintf(error, error_capacity, "HEX input has an odd number of digits."); return false; }
    if (byte_count == 0U) { (void)snprintf(error, error_capacity, "No HEX bytes to send."); return false; }
    if (!tuicon_serial_queue(&tab->serial, bytes, byte_count)) { (void)snprintf(error, error_capacity, "Transmit queue is full."); return false; }
    tuicon_app_log_bytes(tab, "TX", bytes, byte_count);
    return true;
}

static void tuicon_app_refresh_ports(TuiconApp *app) {
    size_t index;
    app->port_count = tuicon_serial_discover(app->ports, TUICON_SERIAL_PORT_CAPACITY);
    for (index = 0U; index < app->tab_count; index++) {
        if (app->tabs[index].kind == TUICON_TAB_SERIAL) {
            tuicon_app_copy_ports_to_tab(app, &app->tabs[index]);
        }
    }
}

static void tuicon_app_close_tab(TuiconApp *app, size_t index) {
    size_t move;
    if (app->tab_count <= 1U || index >= app->tab_count) return;
    tuicon_app_tab_destroy(&app->tabs[index]);
    for (move = index; move + 1U < app->tab_count; move++) app->tabs[move] = app->tabs[move + 1U];
    memset(&app->tabs[app->tab_count - 1U], 0, sizeof(app->tabs[0]));
    app->tab_count--;
    if (app->active_tab > index) app->active_tab--;
    else if (app->active_tab >= app->tab_count) app->active_tab = app->tab_count - 1U;
    tuicon_ui_set_status(&tuicon_app_active_tab(app)->ui, "Tab closed.");
}

static bool tuicon_app_update_selection(TuiconTab *tab, bool begin) {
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

static bool tuicon_app_clipboard_set(TuiconApp *app, const uint8_t *data, size_t length,
                                     bool is_binary, bool publish_system) {
    uint8_t *copy;
    if (app == NULL || (data == NULL && length != 0U) || length > TUICON_CLIPBOARD_MAX_BYTES) {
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
        (void)tuicon_system_clipboard_start_copy(&app->system_clipboard,
                                                 data, length, is_binary);
        if (app->osc52_enabled) {
            (void)tuicon_terminal_copy_to_clipboard(
                &app->terminal, data, length);
        }
    }
    return true;
}

static void tuicon_app_copy_selection(TuiconApp *app, TuiconTab *tab) {
    size_t length, copied;
    uint8_t *data;
    if (app == NULL || tab == NULL) return;
    if (!tab->ui.selection_active || tab->ui.selection_end <= tab->ui.selection_start ||
        tab->ui.selection_end > tab->emulator.cell_count) {
        tuicon_ui_set_status(&tab->ui, "Select terminal text before copying.");
        return;
    }
    length = (tab->ui.selection_end - tab->ui.selection_start) * 5U;
    if (length > TUICON_CLIPBOARD_MAX_BYTES) {
        tuicon_ui_set_status(&tab->ui, "Selection exceeds the 64 MiB clipboard limit."); return;
    }
    data = malloc(length);
    if (data == NULL) { tuicon_ui_set_status(&tab->ui, "Cannot allocate clipboard."); return; }
    copied = 0U;
    for (size_t position = tab->ui.selection_start; position < tab->ui.selection_end; position++) {
        int x = (int)(position % (size_t)tab->emulator.columns);
        int y = (int)(position / (size_t)tab->emulator.columns);
        const TuiconVtCell *cell = tuicon_terminal_emulator_view_cell(&tab->emulator, x, y);
        if (x == 0 && position > tab->ui.selection_start) data[copied++] = '\n';
        if (cell != NULL && cell->glyph != 0U) {
            copied += tuicon_utf8_encode(cell->glyph, data + copied);
        }
    }
    if (copied == 0U || !tuicon_app_clipboard_set(app, data, copied, false, true)) {
        free(data); tuicon_ui_set_status(&tab->ui, "Selected text is no longer available."); return;
    }
    free(data);
    tuicon_ui_set_status(&tab->ui, "Selection copied to the TUICON clipboard.");
}

static void tuicon_app_copy_editor_selection(TuiconApp *app, TuiconTab *tab, bool cut) {
    uint8_t *data = NULL;
    size_t length = 0U;
    if (!tuicon_editor_copy_selection(&tab->editor, &data, &length)) {
        tuicon_editor_set_status(&tab->editor, "Select text or bytes before copying."); return;
    }
    if (!tuicon_app_clipboard_set(app, data, length,
                                  tab->editor.kind == TUICON_EDITOR_HEX, true)) {
        free(data); tuicon_editor_set_status(&tab->editor, "Selection exceeds clipboard limits."); return;
    }
    free(data);
    if (cut && !tuicon_editor_delete_selection(&tab->editor)) {
        tuicon_editor_set_status(&tab->editor, "Selection copied, but could not be deleted."); return;
    }
    tuicon_editor_set_status(&tab->editor, cut ? "Selection cut." : "Selection copied.");
}

static bool tuicon_app_add_text_tab(TuiconApp *app, const uint8_t *text, size_t length,
                                    bool dirty) {
    TuiconTab *tab;
    if (app->tab_count >= TUICON_TAB_CAPACITY) return false;
    tab = &app->tabs[app->tab_count];
    if (!tuicon_app_editor_tab_init(tab, app->next_tab_id++, TUICON_EDITOR_TEXT,
                                    text, length, dirty)) return false;
    tuicon_app_apply_syntax(app, tab);
    app->active_tab = app->tab_count++;
    return true;
}

static bool tuicon_app_add_hex_tab(TuiconApp *app) {
    TuiconTab *tab;
    if (app->tab_count >= TUICON_TAB_CAPACITY) return false;
    tab = &app->tabs[app->tab_count];
    if (!tuicon_app_editor_tab_init(tab, app->next_tab_id++,
                                    TUICON_EDITOR_HEX, NULL, 0U, false)) {
        return false;
    }
    app->active_tab = app->tab_count++;
    return true;
}

static bool tuicon_app_find_open_file(TuiconApp *app, const char *path,
                                      size_t *index) {
    char target[TUICON_FILE_PATH_CAPACITY];
    size_t position;
    if (path == NULL || path[0] == '\0' ||
        realpath(path, target) == NULL) {
        return false;
    }
    for (position = 0U; position < app->tab_count; position++) {
        TuiconTab *tab = &app->tabs[position];
        const char *candidate = NULL;
        char pending[TUICON_FILE_PATH_CAPACITY];
        if (tab->kind == TUICON_TAB_SERIAL) continue;
        if (tab->editor.file.has_path) {
            candidate = tab->editor.file.real_path;
        } else if (tab->editor.modal == TUICON_EDITOR_MODAL_ENCODING &&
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

static bool tuicon_app_add_file_tab(TuiconApp *app, const char *path, const char *encoding,
                                    char *error, size_t error_capacity) {
    TuiconFileResult result;
    TuiconTab *tab;
    size_t existing;
    if (app->tab_count >= TUICON_TAB_CAPACITY) {
        (void)snprintf(error, error_capacity, "Maximum of %u tabs reached.",
                       (unsigned)TUICON_TAB_CAPACITY);
        return false;
    }
    if (tuicon_app_find_open_file(app, path, &existing)) {
        app->active_tab = existing;
        tuicon_editor_set_status(
            &app->tabs[existing].editor,
            "File is already open in this tab.");
        return true;
    }
    tab = &app->tabs[app->tab_count];
    if (!tuicon_app_file_tab_init(tab, app->next_tab_id++, path, encoding,
                                  error, error_capacity, &result)) return false;
    tuicon_app_apply_syntax(app, tab);
    if (tab->editor.file.has_path &&
        tuicon_app_find_open_file(app, tab->editor.file.real_path, &existing)) {
        tuicon_app_tab_destroy(tab); app->active_tab = existing;
        tuicon_editor_set_status(&app->tabs[existing].editor, "File is already open in this tab.");
        return true;
    }
    app->active_tab = app->tab_count++;
    return true;
}

static void tuicon_app_continue_quit(TuiconApp *app) {
    size_t index;
    for (index = 0U; index < app->tab_count; index++) {
        if (app->tabs[index].kind != TUICON_TAB_SERIAL &&
            tuicon_document_is_dirty(&app->tabs[index].editor.document)) {
            app->active_tab = index;
            app->tabs[index].editor.modal = TUICON_EDITOR_MODAL_CLOSE_DIRTY;
            app->tabs[index].editor.close_after_save = false;
            return;
        }
    }
    app->should_quit = true;
}

static bool tuicon_app_parse_size(const char *text, size_t *value) {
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

static bool tuicon_app_parse_offset(const char *text, size_t *value) {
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

static void tuicon_app_editor_open_modal(TuiconEditor *editor, TuiconEditorModal modal,
                                         const char *initial) {
    size_t length = initial != NULL ? strlen(initial) : 0U;
    if (length >= sizeof(editor->input)) length = sizeof(editor->input) - 1U;
    editor->modal = modal;
    if (length > 0U) memcpy(editor->input, initial, length);
    editor->input[length] = '\0'; editor->input_length = length; editor->input_cursor = length;
}

static bool tuicon_app_save_editor(TuiconEditor *editor, bool overwrite, char *error,
                                   size_t error_capacity) {
    TuiconFileResult result;
    if (!editor->file.has_path) {
        tuicon_editor_set_status(editor, "Choose a destination with Save As.");
        return false;
    }
    result = tuicon_editor_save(editor, overwrite, error, error_capacity);
    if (result == TUICON_FILE_CONFLICT) {
        editor->modal = TUICON_EDITOR_MODAL_FILE_CONFLICT;
    } else if (result == TUICON_FILE_ENCODING_ERROR) {
        editor->modal = TUICON_EDITOR_MODAL_ENCODING_SAVE_ERROR;
    } else if (result != TUICON_FILE_OK) {
        tuicon_editor_set_status(editor, error);
    }
    return result == TUICON_FILE_OK;
}

static void tuicon_app_lint_status(TuiconTab *tab) {
    char message[TUICON_EDITOR_STATUS_CAPACITY];
    const TuiconLintJob *lint = &tab->editor.lint;
    switch (lint->state) {
    case TUICON_LINT_RUNNING:
        (void)snprintf(message, sizeof(message), "Lint running with %s...",
                       lint->tool);
        break;
    case TUICON_LINT_COMPLETE:
        (void)snprintf(message, sizeof(message),
                       "Lint complete: %zu diagnostic%s%s%s.",
                       lint->diagnostic_count,
                       lint->diagnostic_count == 1U ? "" : "s",
                       lint->tool[0] != '\0' ? " using " : "",
                       lint->tool);
        break;
    case TUICON_LINT_TIMED_OUT:
        (void)snprintf(message, sizeof(message),
                       "Lint timed out; %zu diagnostic%s retained.",
                       lint->diagnostic_count,
                       lint->diagnostic_count == 1U ? "" : "s");
        break;
    case TUICON_LINT_FAILED:
        (void)snprintf(message, sizeof(message),
                       "External linter failed; %zu built-in diagnostic%s retained.",
                       lint->diagnostic_count,
                       lint->diagnostic_count == 1U ? "" : "s");
        break;
    case TUICON_LINT_IDLE:
        (void)snprintf(message, sizeof(message), "Lint is idle.");
        break;
    }
    tuicon_editor_set_status(&tab->editor, message);
}

static void tuicon_app_open_selected_diagnostic(TuiconTab *tab) {
    TuiconLintJob *lint = &tab->editor.lint;
    const TuiconDiagnostic *diagnostic;
    size_t line;
    if (lint->diagnostic_count == 0U ||
        lint->selected_diagnostic >= lint->diagnostic_count) return;
    diagnostic = &lint->diagnostics[lint->selected_diagnostic];
    line = diagnostic->line > 0U ? diagnostic->line - 1U : 0U;
    if (line >= tuicon_document_line_count(&tab->editor.document)) {
        line = tuicon_document_line_count(&tab->editor.document) - 1U;
    }
    tab->editor.cursor = tuicon_editor_offset_for_column(
        &tab->editor, line,
        diagnostic->column > 0U ? diagnostic->column - 1U : 0U);
    tab->editor.preferred_column = SIZE_MAX;
    tuicon_editor_clear_selection(&tab->editor);
    (void)snprintf(tab->editor.status, sizeof(tab->editor.status),
                   "Diagnostic %zu/%zu: %.190s",
                   lint->selected_diagnostic + 1U, lint->diagnostic_count,
                   diagnostic->message);
}

static void tuicon_app_paste_bytes(TuiconApp *app, TuiconTab *tab) {
    if (app->clipboard.length == 0U) {
        if (tab->kind == TUICON_TAB_SERIAL) {
            tuicon_ui_set_status(&tab->ui, "TUICON clipboard is empty.");
        } else {
            tuicon_editor_set_status(&tab->editor, "TUICON clipboard is empty.");
        }
    } else if (tab->kind == TUICON_TAB_SERIAL) {
        if (tab->serial.fd < 0) {
            tuicon_ui_set_status(&tab->ui,
                                 "Cannot paste: no serial port connected.");
        } else if (!tuicon_serial_queue(&tab->serial, app->clipboard.data,
                                        app->clipboard.length)) {
            tuicon_ui_set_status(&tab->ui, "Transmit queue is full.");
        } else {
            tuicon_app_log_bytes(tab, "TX", app->clipboard.data,
                                 app->clipboard.length);
            tuicon_ui_set_status(&tab->ui,
                                 "Clipboard bytes queued for transmission.");
        }
    } else if (!tuicon_editor_insert(&tab->editor, app->clipboard.data,
                                      app->clipboard.length)) {
        tuicon_editor_set_status(&tab->editor,
                                 "Clipboard data is not valid for this editor.");
    } else {
        tuicon_editor_set_status(&tab->editor, "Clipboard pasted.");
    }
}

static TuiconTab *tuicon_app_find_tab_id(TuiconApp *app, unsigned id) {
    size_t index;
    for (index = 0U; index < app->tab_count; index++) {
        if (app->tabs[index].id == id) return &app->tabs[index];
    }
    return NULL;
}

static bool tuicon_app_load_syntax_definition(
    TuiconApp *app, TuiconTab *tab, const char *path,
    char *error, size_t error_capacity) {
    TuiconSyntaxDefinition definition;
    size_t index;
    bool replacing = false;
    if (app == NULL || tab == NULL ||
        tab->kind != TUICON_TAB_TEXT_EDITOR) return false;
    if (!tuicon_syntax_definition_load(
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
            TUICON_PLUGIN_PATH_CAPACITY) {
            (void)snprintf(error, error_capacity,
                           "Syntax definition limit reached (%u).",
                           (unsigned)TUICON_PLUGIN_PATH_CAPACITY);
            return false;
        }
        app->syntax_definition_count++;
    }
    app->syntax_definitions[index] = definition;
    if (!tuicon_app_set_syntax(app, tab, definition.id)) {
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

static bool tuicon_app_finish_syntax_plugin(
    TuiconApp *app, bool always_trust,
    char *error, size_t error_capacity) {
    TuiconSyntaxPlugin plugin;
    TuiconTab *owner;
    size_t index;
    if (app == NULL || !app->pending_plugin_active) {
        (void)snprintf(error, error_capacity,
                       "No native plugin is awaiting approval.");
        return false;
    }
    owner = tuicon_app_find_tab_id(
        app, app->pending_plugin_owner_id);
    if (owner == NULL || owner->kind != TUICON_TAB_TEXT_EDITOR) {
        app->pending_plugin_active = false;
        (void)snprintf(error, error_capacity,
                       "The requesting text tab no longer exists.");
        return false;
    }
    if (app->syntax_plugin_count >= TUICON_PLUGIN_PATH_CAPACITY) {
        (void)snprintf(error, error_capacity,
                       "Native syntax plugin limit reached (%u).",
                       (unsigned)TUICON_PLUGIN_PATH_CAPACITY);
        return false;
    }
    memset(&plugin, 0, sizeof(plugin));
    if (!tuicon_syntax_plugin_load(
            app->pending_plugin_identity.real_path,
            &plugin, error, error_capacity)) {
        return false;
    }
    if (!tuicon_app_plugin_identity_same(
            &app->pending_plugin_identity, &plugin.identity)) {
        tuicon_syntax_plugin_unload(&plugin);
        app->pending_plugin_active = false;
        owner->editor.modal = TUICON_EDITOR_MODAL_NONE;
        (void)snprintf(
            error, error_capacity,
            "Plugin changed after approval; select the file again.");
        return false;
    }
    for (index = 0U; index < app->syntax_plugin_count; index++) {
        if (strcmp(app->syntax_plugins[index].id, plugin.id) == 0) {
            tuicon_syntax_plugin_unload(&plugin);
            (void)snprintf(
                error, error_capacity,
                "A native plugin with ID %.31s is already loaded.",
                app->syntax_plugins[index].id);
            return false;
        }
    }
    if (always_trust &&
        (!tuicon_plugin_trust_add(
             &plugin.identity, error, error_capacity) ||
         !tuicon_plugin_registry_add(
             &plugin.identity, error, error_capacity))) {
        tuicon_syntax_plugin_unload(&plugin);
        return false;
    }
    app->syntax_plugins[app->syntax_plugin_count] = plugin;
    app->syntax_plugin_count++;
    app->pending_plugin_active = false;
    owner->editor.modal = TUICON_EDITOR_MODAL_NONE;
    if (!tuicon_app_set_syntax(app, owner, plugin.id)) {
        tuicon_editor_set_status(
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

static bool tuicon_app_prepare_syntax_plugin(
    TuiconApp *app, TuiconTab *tab, const char *path,
    char *error, size_t error_capacity) {
    TuiconSyntaxPluginIdentity identity;
    bool trusted = false;
    size_t index;
    if (app == NULL || tab == NULL ||
        tab->kind != TUICON_TAB_TEXT_EDITOR ||
        !tuicon_syntax_plugin_inspect(
            path, &identity, error, error_capacity)) {
        return false;
    }
    for (index = 0U; index < app->syntax_plugin_count; index++) {
        if (tuicon_app_plugin_identity_same(
                &identity,
                &app->syntax_plugins[index].identity)) {
            char plugin_id[TUICON_SYNTAX_ID_CAPACITY];
            (void)snprintf(plugin_id, sizeof(plugin_id), "%s",
                           app->syntax_plugins[index].id);
            (void)tuicon_app_set_syntax(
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
                "This plugin path changed after loading; restart TUICON before reloading it.");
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
    if (tuicon_plugin_trust_contains(
            &identity, &trusted, error, error_capacity) &&
        trusted) {
        if (!tuicon_plugin_registry_add(
                &identity, error, error_capacity)) {
            app->pending_plugin_active = false;
            return false;
        }
        return tuicon_app_finish_syntax_plugin(
            app, false, error, error_capacity);
    }
    error[0] = '\0';
    tab->editor.modal = TUICON_EDITOR_MODAL_PLUGIN_TRUST;
    return true;
}

static bool tuicon_app_show_file_browser(TuiconApp *app, TuiconTab *tab,
                                         TuiconFileBrowserMode mode,
                                         TuiconFileBrowserPurpose purpose,
                                         char *error, size_t error_capacity) {
    const char *initial = NULL;
    const char *untitled;
    if (app == NULL || tab == NULL || tab->kind == TUICON_TAB_SERIAL) {
        return false;
    }
    if (tab->editor.file.has_path) {
        initial = tab->editor.file.display_path;
    } else if (mode == TUICON_FILE_BROWSER_SAVE_AS) {
        untitled = tab->editor.kind == TUICON_EDITOR_HEX ?
                   "untitled.bin" : "untitled.txt";
        initial = untitled;
    }
    if (!tuicon_file_browser_open(&app->file_browser, mode, purpose,
                                  tab->id, initial,
                                  error, error_capacity)) {
        tuicon_editor_set_status(
            &tab->editor,
            error != NULL && error[0] != '\0' ?
            error : "Cannot open the file browser.");
        return false;
    }
    tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
    tab->ui.help_open = false;
    tab->ui.new_tab_menu_open = false;
    return true;
}

static void tuicon_app_system_clipboard_result(
    TuiconApp *app, TuiconClipboardProcessResult result) {
    TuiconTab *tab;
    if (result == TUICON_CLIPBOARD_PROCESS_NONE) return;
    if (!app->clipboard_paste_pending) return;
    tab = tuicon_app_find_tab_id(app, app->clipboard_paste_tab_id);
    if (result == TUICON_CLIPBOARD_PROCESS_COMPLETE) {
        const uint8_t *data;
        size_t length;
        data = tuicon_system_clipboard_data(&app->system_clipboard, &length);
        if (tuicon_app_clipboard_set(app, data, length, app->system_clipboard.binary, false) &&
            tab != NULL) {
            tuicon_app_paste_bytes(app, tab);
        } else if (tab != NULL) {
            if (tab->kind == TUICON_TAB_SERIAL) {
                tuicon_ui_set_status(&tab->ui,
                                     "System clipboard exceeds TUICON limits.");
            } else {
                tuicon_editor_set_status(
                    &tab->editor,
                    "System clipboard exceeds TUICON limits.");
            }
        }
    } else if (tab != NULL) {
        tuicon_app_paste_bytes(app, tab);
    }
    app->clipboard_paste_pending = false;
    tuicon_system_clipboard_clear_result(&app->system_clipboard);
    app->needs_redraw = true;
}

static bool tuicon_app_action_reveals_editor_cursor(TuiconAction action) {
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

static void tuicon_app_action(TuiconApp *app, TuiconAction action) {
    TuiconTab *tab = tuicon_app_active_tab(app);
    char error[160];
    if (tab == NULL) return;
    if (tab->kind != TUICON_TAB_SERIAL &&
        tuicon_app_action_reveals_editor_cursor(action)) {
        tab->editor.viewport_detached = false;
    }
    switch (action) {
    case ACTION_QUIT:
        app->quit_after_dirty = true;
        tuicon_app_continue_quit(app);
        break;
    case ACTION_SHOW_HELP: tab->ui.help_open = true; break;
    case ACTION_CLOSE_MODAL: tab->ui.help_open = false; break;
    case ACTION_FOCUS_NEXT: tab->ui.focus = tuicon_app_focus_step(tab, 1); break;
    case ACTION_FOCUS_PREVIOUS: tab->ui.focus = tuicon_app_focus_step(tab, -1); break;
    case ACTION_PORT_SELECT_NEXT: if (tab->ui.port_count > 0U) tab->ui.selected_port = (tab->ui.selected_port + 1U) % tab->ui.port_count; break;
    case ACTION_PORT_SELECT_PREVIOUS: if (tab->ui.port_count > 0U) tab->ui.selected_port = tab->ui.selected_port == 0U ? tab->ui.port_count - 1U : tab->ui.selected_port - 1U; break;
    case ACTION_CONNECT_TOGGLE:
        if (tab->serial.fd >= 0) { tuicon_serial_close(&tab->serial); tuicon_ui_set_status(&tab->ui, "Disconnected."); }
        else if (tab->ui.port_count == 0U) tuicon_ui_set_status(&tab->ui, "No serial ports found.");
        else if (tuicon_serial_open(&tab->serial, tab->ui.ports[tab->ui.selected_port], &tab->serial.config, error, sizeof(error))) {
            tuicon_terminal_emulator_reset(&tab->emulator);
            tab->ui.scroll_offset = 0U;
            tab->ui.follow = true;
            tab->ui.selection_active = false;
            tab->ui.selection_dragging = false;
            tab->ui.ports_open = false;
            tab->ui.focus = TUICON_FOCUS_TERMINAL;
            tuicon_ui_set_status(&tab->ui, "Connected.");
        }
        else tuicon_ui_set_status(&tab->ui, error);
        break;
    case ACTION_SEND:
        if (tab->serial.fd < 0) tuicon_ui_set_status(&tab->ui, "Cannot send: no serial port connected.");
        else if (tab->ui.editor_length == 0U) tuicon_ui_set_status(&tab->ui, "Nothing to send.");
        else if (!tuicon_serial_queue(&tab->serial, (const uint8_t *)tab->ui.editor, tab->ui.editor_length)) tuicon_ui_set_status(&tab->ui, "Transmit queue is full.");
        else { tuicon_app_log_bytes(tab, "TX", (const uint8_t *)tab->ui.editor, tab->ui.editor_length); tab->ui.editor_length = 0U; tab->ui.editor_cursor = 0U; tab->ui.editor[0] = '\0'; tuicon_ui_set_status(&tab->ui, "Queued for transmission."); }
        break;
    case ACTION_TERMINAL_INPUT:
        if (tab->serial.fd < 0) tuicon_ui_set_status(&tab->ui, "Connect a serial port before typing to terminal.");
        else if (tab->ui.terminal_input_length == 0U || !tuicon_serial_queue(&tab->serial, tab->ui.terminal_input, tab->ui.terminal_input_length)) tuicon_ui_set_status(&tab->ui, "Transmit queue is full.");
        else tuicon_app_log_bytes(tab, "TX", tab->ui.terminal_input, tab->ui.terminal_input_length);
        tab->ui.terminal_input_length = 0U; break;
    case ACTION_COPY_SELECTION:
        if (tab->kind == TUICON_TAB_SERIAL) tuicon_app_copy_selection(app, tab);
        else tuicon_app_copy_editor_selection(app, tab, false);
        break;
    case ACTION_PASTE_SELECTION:
        if (tuicon_system_clipboard_start_paste(&app->system_clipboard)) {
            app->clipboard_paste_pending = true;
            app->clipboard_paste_tab_id = tab->id;
            if (tab->kind == TUICON_TAB_SERIAL) {
                tuicon_ui_set_status(&tab->ui, "Reading the system clipboard...");
            } else {
                tuicon_editor_set_status(&tab->editor,
                                         "Reading the system clipboard...");
            }
        } else {
            tuicon_app_paste_bytes(app, tab);
        }
        break;
    case ACTION_SELECTION_BEGIN:
        (void)tuicon_app_update_selection(tab, true);
        if (!tab->ui.selection_active) tab->ui.selection_dragging = false;
        break;
    case ACTION_SELECTION_UPDATE: (void)tuicon_app_update_selection(tab, false); break;
    case ACTION_SELECTION_END:
        (void)tuicon_app_update_selection(tab, false);
        tab->ui.selection_dragging = false;
        if (tab->ui.selection_moved) tuicon_app_copy_selection(app, tab);
        break;
    case ACTION_TOGGLE_BATCH_SEND:
        tab->ui.batch_send_open = !tab->ui.batch_send_open; if (tab->ui.batch_send_open) tab->ui.hex_open = false;
        tuicon_ui_set_status(&tab->ui, tab->ui.batch_send_open ? "Batch Send open: paste commands, then press Enter." : "Batch Send closed."); break;
    case ACTION_TOGGLE_PORTS:
        tab->ui.ports_open = !tab->ui.ports_open; tab->ui.settings_open = false; tab->ui.settings_choice_open = false; tab->ui.custom_baud_open = false;
        if (!tab->ui.ports_open && tab->ui.focus == TUICON_FOCUS_SEND) tab->ui.focus = TUICON_FOCUS_PORTS;
        if (tab->ui.ports_open) tab->ui.focus = TUICON_FOCUS_PORTS;
        break;
    case ACTION_TOGGLE_SETTINGS:
        tab->ui.settings_open = !tab->ui.settings_open; tab->ui.ports_open = false; tab->ui.settings_choice_open = false; tab->ui.custom_baud_open = false;
        if (tab->ui.settings_open) tab->ui.focus = TUICON_FOCUS_CONNECTION;
        break;
    case ACTION_REFRESH_PORTS:
        tuicon_app_refresh_ports(app); (void)snprintf(error, sizeof(error), "Port list refreshed: %zu port%s found.", app->port_count, app->port_count == 1U ? "" : "s"); tuicon_ui_set_status(&tab->ui, error); break;
    case ACTION_TOGGLE_HEX:
        tab->ui.hex_open = !tab->ui.hex_open; tab->ui.ports_open = false; tab->ui.settings_open = false; tab->ui.settings_choice_open = false; tab->ui.custom_baud_open = false;
        if (tab->ui.hex_open) tab->ui.batch_send_open = false;
        tab->ui.scroll_offset = 0U;
        tab->ui.follow = true;
        tuicon_terminal_emulator_scroll(&tab->emulator, 0U);
        tuicon_ui_set_status(&tab->ui, tab->ui.hex_open ? "HEX mode: edit bytes, then press Enter to send." : "HEX mode closed."); break;
    case ACTION_SEND_HEX:
        if (tab->serial.fd < 0) tuicon_ui_set_status(&tab->ui, "Cannot send HEX: no serial port connected.");
        else if (tuicon_app_queue_hex(tab, error, sizeof(error))) { tab->ui.hex_editor_length = 0U; tab->ui.hex_editor[0] = '\0'; tuicon_ui_set_status(&tab->ui, "HEX bytes queued for transmission."); }
        else tuicon_ui_set_status(&tab->ui, error);
        break;
    case ACTION_TOGGLE_LOG_MENU:
        tab->ui.log_open = !tab->ui.log_open; tab->ui.ports_open = false; tab->ui.settings_open = false; tab->ui.hex_open = false; tab->ui.settings_choice_open = false; tab->ui.custom_baud_open = false; break;
    case ACTION_TOGGLE_LOGGING:
        if (tab->log_fd >= 0) { (void)close(tab->log_fd); tab->log_fd = -1; tab->ui.logging_enabled = false; tuicon_ui_set_status(&tab->ui, "Capture logging stopped."); }
        else if (tuicon_app_log_open(tab)) { tab->ui.logging_enabled = true; (void)snprintf(error, sizeof(error), "Capture logging to tuicon-capture-tab-%u.log.", tab->id); tuicon_ui_set_status(&tab->ui, error); }
        else tuicon_ui_set_status(&tab->ui, "Cannot open capture log.");
        break;
    case ACTION_TOGGLE_LOG_FORMAT: tab->ui.log_raw = !tab->ui.log_raw; tuicon_ui_set_status(&tab->ui, tab->ui.log_raw ? "Log format: raw marker+bytes." : "Log format: text HEX records."); break;
    case ACTION_SETTING_SELECT_PREVIOUS: tab->ui.setting_index = tab->ui.setting_index == 0U ? TUICON_UI_SETTING_COUNT - 1U : tab->ui.setting_index - 1U; break;
    case ACTION_SETTING_SELECT_NEXT: tab->ui.setting_index = (tab->ui.setting_index + 1U) % TUICON_UI_SETTING_COUNT; break;
    case ACTION_SETTING_DECREASE: tuicon_app_apply_settings(tab, -1); break;
    case ACTION_SETTING_INCREASE: tuicon_app_apply_settings(tab, 1); break;
    case ACTION_OPEN_SETTING_CHOICES:
        if (tab->ui.settings_choice_open) tab->ui.settings_choice_open = false;
        else { tab->ui.setting_choice = tuicon_app_current_setting_choice(tab); tab->ui.setting_choice_scroll = 0U; tab->ui.settings_choice_open = true; }
        break;
    case ACTION_APPLY_SETTING_CHOICE: tuicon_app_apply_setting_choice(tab); if (!tab->ui.custom_baud_open) tab->ui.settings_choice_open = false; break;
    case ACTION_OPEN_CUSTOM_BAUD: tab->ui.custom_baud_open = !tab->ui.custom_baud_open; if (!tab->ui.custom_baud_open) tuicon_ui_set_status(&tab->ui, "Custom baud entry cancelled."); break;
    case ACTION_APPLY_CUSTOM_BAUD: tuicon_app_apply_custom_baud(tab); break;
    case ACTION_CLEAR_VIEW:
        tuicon_buffer_clear(&tab->serial.rx);
        tuicon_terminal_emulator_reset(&tab->emulator);
        tab->ui.scroll_offset = 0U;
        tab->ui.follow = true;
        tab->ui.selection_active = false;
        tab->ui.selection_dragging = false;
        tuicon_ui_set_status(&tab->ui, "Terminal view cleared.");
        break;
    case ACTION_SCROLL_UP:
        {
            size_t limit = tuicon_app_scroll_limit(tab);
            size_t step = tab->ui.hex_open ? TUICON_SCROLL_STEP_BYTES : 3U;
            size_t remaining = limit > tab->ui.scroll_offset ?
                               limit - tab->ui.scroll_offset : 0U;
            tab->ui.scroll_offset += remaining < step ? remaining : step;
            if (!tab->ui.hex_open) tuicon_terminal_emulator_scroll(&tab->emulator, tab->ui.scroll_offset);
            tab->ui.follow = tab->ui.scroll_offset == 0U;
            tab->ui.selection_active = false;
            tab->ui.selection_dragging = false;
        }
        break;
    case ACTION_SCROLL_DOWN:
        {
            size_t limit = tuicon_app_scroll_limit(tab);
            if (tab->ui.scroll_offset > limit) {
                tab->ui.scroll_offset = limit;
            }
        }
        {
            size_t step = tab->ui.hex_open ? TUICON_SCROLL_STEP_BYTES : 3U;
            tab->ui.scroll_offset = tab->ui.scroll_offset < step ? 0U : tab->ui.scroll_offset - step;
            if (!tab->ui.hex_open) tuicon_terminal_emulator_scroll(&tab->emulator, tab->ui.scroll_offset);
        }
        tab->ui.follow = tab->ui.scroll_offset == 0U;
        tab->ui.selection_active = false;
        tab->ui.selection_dragging = false;
        break;
    case ACTION_SCROLL_HOME:
        tab->ui.scroll_offset = tuicon_app_scroll_limit(tab);
        if (!tab->ui.hex_open) tuicon_terminal_emulator_scroll(&tab->emulator, tab->ui.scroll_offset);
        tab->ui.follow = tab->ui.scroll_offset == 0U;
        tab->ui.selection_active = false;
        tab->ui.selection_dragging = false;
        break;
    case ACTION_SCROLL_END:
        tuicon_terminal_emulator_scroll(&tab->emulator, 0U);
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
            tuicon_terminal_emulator_scroll(&tab->emulator, 0U);
        }
        break;
    case ACTION_TOGGLE_VIEW_MODE: tab->ui.view_mode = (TuiconViewMode)((tab->ui.view_mode + 1) % 3); break;
    case ACTION_FORCE_REDRAW: app->renderer.force_full = true; break;
    case ACTION_NEW_TAB_MENU:
        tab->ui.new_tab_menu_open = true;
        tab->ui.help_open = false;
        if (tab->kind == TUICON_TAB_SERIAL) {
            tab->ui.ports_open = false; tab->ui.settings_open = false;
            tab->ui.log_open = false; tab->ui.hex_open = false;
            tab->ui.batch_send_open = false;
        } else {
            tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
        }
        break;
    case ACTION_NEW_TAB:
        if (app->tab_count == TUICON_TAB_CAPACITY) tuicon_ui_set_status(&tab->ui, "Maximum of 32 tabs reached.");
        else if (tuicon_app_tab_init(app, &app->tabs[app->tab_count], app->next_tab_id++)) { app->active_tab = app->tab_count++; tuicon_ui_set_status(&tuicon_app_active_tab(app)->ui, "New terminal tab ready. Press F2 to select a port."); }
        else tuicon_ui_set_status(&tab->ui, "Cannot create terminal tab.");
        break;
    case ACTION_NEW_TEXT_TAB:
        if (!tuicon_app_add_text_tab(app, NULL, 0U, false)) {
            if (tab->kind == TUICON_TAB_SERIAL) tuicon_ui_set_status(&tab->ui, "Cannot create text tab.");
            else tuicon_editor_set_status(&tab->editor, "Cannot create text tab.");
        }
        break;
    case ACTION_NEW_HEX_TAB:
        if (!tuicon_app_add_hex_tab(app)) {
            if (tab->kind == TUICON_TAB_SERIAL) {
                tuicon_ui_set_status(&tab->ui, "Cannot create HEX editor tab.");
            } else {
                tuicon_editor_set_status(&tab->editor,
                                         "Cannot create HEX editor tab.");
            }
        }
        break;
    case ACTION_SWITCH_TAB_PREVIOUS: app->active_tab = app->active_tab == 0U ? app->tab_count - 1U : app->active_tab - 1U; break;
    case ACTION_SWITCH_TAB_NEXT: app->active_tab = (app->active_tab + 1U) % app->tab_count; break;
    case ACTION_SELECT_TAB: if (tab->ui.tab_target < app->tab_count) app->active_tab = tab->ui.tab_target; break;
    case ACTION_CLOSE_TAB_REQUEST:
        if (tab->ui.tab_target < app->tab_count) app->active_tab = tab->ui.tab_target;
        tab = tuicon_app_active_tab(app);
        if (app->tab_count <= 1U) {
            if (tab->kind == TUICON_TAB_SERIAL) tuicon_ui_set_status(&tab->ui, "The last tab cannot be closed.");
            else tuicon_editor_set_status(&tab->editor, "The last tab cannot be closed.");
        } else if (tab->kind != TUICON_TAB_SERIAL &&
                   tuicon_document_is_dirty(&tab->editor.document)) {
            tab->editor.modal = TUICON_EDITOR_MODAL_CLOSE_DIRTY;
            tab->editor.close_after_save = true;
        } else if (tab->kind == TUICON_TAB_SERIAL && tab->serial.fd >= 0) {
            tab->ui.close_confirm_open = true;
        }
        else tuicon_app_close_tab(app, app->active_tab);
        break;
    case ACTION_CLOSE_TAB_CONFIRM: tuicon_app_close_tab(app, app->active_tab); break;
    case ACTION_CLOSE_TAB_CANCEL:
        tab->ui.close_confirm_open = false; tab->ui.rename_open = false;
        if (tab->kind != TUICON_TAB_SERIAL) tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
        app->quit_after_dirty = false;
        break;
    case ACTION_RENAME_TAB:
        if (tab->kind == TUICON_TAB_SERIAL) {
            tab->ui.rename_open = true; tab->ui.close_confirm_open = false; tab->ui.hex_open = false; tab->ui.batch_send_open = false;
            tab->ui.ports_open = false; tab->ui.settings_open = false; tab->ui.settings_choice_open = false;
            tab->ui.custom_baud_open = false; tab->ui.log_open = false;
            memcpy(tab->ui.rename, tab->title, sizeof(tab->title)); tab->ui.rename_length = strlen(tab->ui.rename);
        } else {
            tuicon_app_editor_open_modal(&tab->editor, TUICON_EDITOR_MODAL_RENAME, tab->title);
        }
        break;
    case ACTION_APPLY_TAB_RENAME:
        if (tab->kind == TUICON_TAB_SERIAL) {
            if (tab->ui.rename_length == 0U) tuicon_ui_set_status(&tab->ui, "Terminal name cannot be empty.");
            else { memcpy(tab->title, tab->ui.rename, tab->ui.rename_length + 1U); tab->ui.rename_open = false; tuicon_ui_set_status(&tab->ui, "Terminal tab renamed."); }
        } else if (tab->editor.input_length == 0U) {
            tuicon_editor_set_status(&tab->editor, "Tab name cannot be empty.");
        } else {
            size_t length = tab->editor.input_length;
            if (length >= sizeof(tab->title)) length = sizeof(tab->title) - 1U;
            memcpy(tab->title, tab->editor.input, length); tab->title[length] = '\0';
            tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
            tuicon_editor_set_status(&tab->editor, "Tab renamed.");
        }
        break;
    case ACTION_EDITOR_INPUT:
        {
            size_t input_index;
            for (input_index = 0U;
                 input_index < tab->editor.pending_input_length;
                 input_index++) {
                (void)tuicon_editor_input_byte(
                    &tab->editor, tab->editor.pending_input[input_index]);
            }
            tab->editor.pending_input_length = 0U;
        }
        break;
    case ACTION_EDITOR_NEWLINE:
        if (tab->editor.kind == TUICON_EDITOR_HEX) {
            tuicon_editor_set_status(&tab->editor, "Use printable ASCII or HEX digits to edit bytes.");
        } else {
            (void)tuicon_editor_newline(&tab->editor);
        }
        break;
    case ACTION_EDITOR_BACKSPACE: (void)tuicon_editor_backspace(&tab->editor); break;
    case ACTION_EDITOR_DELETE: (void)tuicon_editor_delete_forward(&tab->editor); break;
    case ACTION_EDITOR_MOVE:
        tuicon_editor_move(&tab->editor, (TuiconEditorMove)tab->editor.pending_target_end,
                           tab->editor.pending_extend_selection);
        break;
    case ACTION_EDITOR_TOGGLE_INSERT:
        tab->editor.insert_mode = !tab->editor.insert_mode;
        tuicon_editor_set_status(&tab->editor,
                                 tab->editor.insert_mode ? "Insert mode." : "Overwrite mode.");
        break;
    case ACTION_EDITOR_UNDO:
        if (!tuicon_editor_undo(&tab->editor)) tuicon_editor_set_status(&tab->editor, "Nothing to undo.");
        break;
    case ACTION_EDITOR_REDO:
        if (!tuicon_editor_redo(&tab->editor)) tuicon_editor_set_status(&tab->editor, "Nothing to redo.");
        break;
    case ACTION_EDITOR_CUT: tuicon_app_copy_editor_selection(app, tab, true); break;
    case ACTION_EDITOR_SELECT_ALL: tuicon_editor_select_all(&tab->editor); break;
    case ACTION_EDITOR_OPEN:
        error[0] = '\0';
        (void)tuicon_app_show_file_browser(
            app, tab, TUICON_FILE_BROWSER_OPEN,
            TUICON_FILE_BROWSER_OPEN_DOCUMENT,
            error, sizeof(error));
        break;
    case ACTION_EDITOR_APPLY_OPEN:
        if (tab->editor.modal == TUICON_EDITOR_MODAL_ENCODING) {
            char path[TUICON_FILE_PATH_CAPACITY];
            char encoding[TUICON_FILE_ENCODING_CAPACITY];
            TuiconFileResult result;
            (void)snprintf(path, sizeof(path), "%s", tab->editor.pending_path);
            (void)snprintf(encoding, sizeof(encoding), "%.63s", tab->editor.input);
            result = tuicon_editor_open(&tab->editor, path, encoding, error, sizeof(error));
            if (result == TUICON_FILE_OK) {
                tab->kind = tab->editor.kind == TUICON_EDITOR_HEX ?
                            TUICON_TAB_HEX_EDITOR : TUICON_TAB_TEXT_EDITOR;
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                tuicon_app_apply_syntax(app, tab);
            } else {
                tuicon_editor_set_status(&tab->editor, error);
            }
        } else {
            char path[TUICON_FILE_PATH_CAPACITY];
            (void)snprintf(path, sizeof(path), "%s", tab->editor.input);
            tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
            if (!tuicon_app_add_file_tab(app, path, NULL, error, sizeof(error))) {
                tuicon_editor_set_status(&tab->editor, error);
            }
        }
        break;
    case ACTION_EDITOR_SAVE:
        if (!tab->editor.file.has_path) {
            error[0] = '\0';
            (void)tuicon_app_show_file_browser(
                app, tab, TUICON_FILE_BROWSER_SAVE_AS,
                TUICON_FILE_BROWSER_SAVE_DOCUMENT,
                error, sizeof(error));
        } else {
            (void)tuicon_app_save_editor(
                &tab->editor, false, error, sizeof(error));
        }
        break;
    case ACTION_EDITOR_SAVE_AS:
        if (tab->editor.modal == TUICON_EDITOR_MODAL_ENCODING_SAVE_ERROR) {
            (void)snprintf(tab->editor.pending_encoding,
                           sizeof(tab->editor.pending_encoding), "UTF-8");
        } else {
            tab->editor.pending_encoding[0] = '\0';
        }
        tab->editor.has_pending_file = false;
        error[0] = '\0';
        (void)tuicon_app_show_file_browser(
            app, tab, TUICON_FILE_BROWSER_SAVE_AS,
            TUICON_FILE_BROWSER_SAVE_DOCUMENT,
            error, sizeof(error));
        break;
    case ACTION_EDITOR_APPLY_SAVE_AS:
        {
            TuiconFileInfo candidate = tab->editor.file;
            TuiconFileResult result = tuicon_file_prepare_save_as(
                tab->editor.input, &candidate, error, sizeof(error));
            if ((result == TUICON_FILE_OK || result == TUICON_FILE_CONFLICT) &&
                strcmp(tab->editor.pending_encoding, "UTF-8") == 0) {
                candidate.encoding_kind = TUICON_FILE_ENCODING_UTF8;
                candidate.has_bom = false;
                (void)snprintf(candidate.encoding, sizeof(candidate.encoding),
                               "UTF-8");
            }
            if (result == TUICON_FILE_OK) {
                bool saved;
                bool close_after = tab->editor.close_after_save;
                tab->editor.file = candidate;
                tab->editor.pending_encoding[0] = '\0';
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                saved = tuicon_app_save_editor(
                    &tab->editor, false, error, sizeof(error));
                (void)snprintf(tab->title, sizeof(tab->title), "%.48s",
                               tuicon_app_basename(tab->editor.file.display_path));
                tuicon_app_apply_syntax(app, tab);
                if (saved) {
                    if (app->quit_after_dirty) {
                        tuicon_app_continue_quit(app);
                    } else if (close_after) {
                        tuicon_app_close_tab(app, app->active_tab);
                    }
                }
            } else if (result == TUICON_FILE_CONFLICT) {
                tab->editor.pending_file = candidate;
                tab->editor.has_pending_file = true;
                tab->editor.modal = TUICON_EDITOR_MODAL_FILE_CONFLICT;
            } else {
                tuicon_editor_set_status(&tab->editor, error);
            }
        }
        break;
    case ACTION_EDITOR_RELOAD:
        if (tab->editor.file.has_path) {
            char path[TUICON_FILE_PATH_CAPACITY];
            char encoding[TUICON_FILE_ENCODING_CAPACITY];
            TuiconFileResult result;
            (void)snprintf(path, sizeof(path), "%s",
                           tab->editor.file.display_path);
            (void)snprintf(encoding, sizeof(encoding), "%s",
                           tab->editor.file.encoding);
            result = tuicon_editor_open(&tab->editor, path, encoding,
                                        error, sizeof(error));
            if (result == TUICON_FILE_OK) {
                tab->kind = tab->editor.kind == TUICON_EDITOR_HEX ?
                            TUICON_TAB_HEX_EDITOR : TUICON_TAB_TEXT_EDITOR;
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                tab->editor.has_pending_file = false;
                tuicon_app_apply_syntax(app, tab);
                tuicon_editor_set_status(&tab->editor,
                                         "Reloaded the file from disk.");
            } else {
                tuicon_editor_set_status(&tab->editor, error);
            }
        }
        break;
    case ACTION_EDITOR_CONVERT_UTF8:
        tab->editor.file.encoding_kind = TUICON_FILE_ENCODING_UTF8;
        tab->editor.file.has_bom = false;
        (void)snprintf(tab->editor.file.encoding,
                       sizeof(tab->editor.file.encoding), "UTF-8");
        tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
        (void)tuicon_app_save_editor(&tab->editor, false, error, sizeof(error));
        break;
    case ACTION_EDITOR_FIND:
        tuicon_app_editor_open_modal(&tab->editor, TUICON_EDITOR_MODAL_FIND,
                                     tab->editor.search_is_binary ?
                                     "hex:" : tab->editor.search);
        break;
    case ACTION_EDITOR_FIND_NEXT: (void)tuicon_editor_find_next(&tab->editor, false); break;
    case ACTION_EDITOR_REPLACE:
        if (tab->editor.modal == TUICON_EDITOR_MODAL_COMMAND_PALETTE) {
            if (strcmp(tab->editor.input, "open") == 0) {
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                tuicon_app_action(app, ACTION_EDITOR_OPEN);
            } else if (strcmp(tab->editor.input, "save") == 0) {
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                tuicon_app_action(app, ACTION_EDITOR_SAVE);
            } else if (strcmp(tab->editor.input, "save-as") == 0) {
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                tuicon_app_action(app, ACTION_EDITOR_SAVE_AS);
            } else if (strcmp(tab->editor.input, "settings") == 0) {
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                tuicon_app_action(app, ACTION_EDITOR_SETTINGS);
            } else if (strcmp(tab->editor.input, "lines") == 0) {
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                tab->editor.line_numbers = !tab->editor.line_numbers;
            } else if (strcmp(tab->editor.input, "find") == 0) {
                tuicon_app_editor_open_modal(&tab->editor, TUICON_EDITOR_MODAL_FIND,
                                             tab->editor.search_is_binary ?
                                             "hex:" : tab->editor.search);
            } else if (strcmp(tab->editor.input, "goto") == 0) {
                tuicon_app_editor_open_modal(&tab->editor, TUICON_EDITOR_MODAL_GOTO, "");
            } else if (strcmp(tab->editor.input, "lint") == 0) {
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                tuicon_app_action(app, ACTION_EDITOR_LINT);
            } else if (strcmp(
                           tab->editor.input,
                           "load-syntax-definition") == 0) {
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                tuicon_app_action(
                    app, ACTION_EDITOR_LOAD_SYNTAX_DEFINITION);
            } else if (strcmp(
                           tab->editor.input,
                           "load-syntax-plugin") == 0) {
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                tuicon_app_action(
                    app, ACTION_EDITOR_LOAD_SYNTAX_PLUGIN);
            } else if (strncmp(tab->editor.input, "syntax:", 7U) == 0) {
                char syntax_name[TUICON_SYNTAX_ID_CAPACITY];
                (void)snprintf(syntax_name, sizeof(syntax_name), "%.31s",
                               tab->editor.input + 7);
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                if (tuicon_app_set_syntax(app, tab, syntax_name)) {
                    (void)snprintf(tab->editor.status,
                                   sizeof(tab->editor.status),
                                   "Syntax mode: %.31s.", syntax_name);
                } else {
                    tuicon_editor_set_status(&tab->editor,
                                             "Unknown syntax mode.");
                }
            } else {
                tuicon_editor_set_status(&tab->editor, "Unknown command.");
            }
        } else {
            if (tab->editor.kind == TUICON_EDITOR_HEX) {
                tuicon_editor_set_status(&tab->editor,
                                         "HEX editor supports byte/ASCII find; replacement is disabled.");
                break;
            }
            tab->editor.modal_field = 0U;
            tuicon_app_editor_open_modal(&tab->editor, TUICON_EDITOR_MODAL_REPLACE,
                                         tab->editor.search);
        }
        break;
    case ACTION_EDITOR_REPLACE_CURRENT:
        if (!tuicon_editor_replace_current(&tab->editor) &&
            (!tuicon_editor_find_next(&tab->editor, false) ||
             !tuicon_editor_replace_current(&tab->editor))) {
            tuicon_editor_set_status(&tab->editor,
                                     "No matching occurrence was found.");
        }
        break;
    case ACTION_EDITOR_REPLACE_ALL:
        {
            char previous_status[TUICON_EDITOR_STATUS_CAPACITY];
            size_t replaced;
            (void)snprintf(previous_status, sizeof(previous_status), "%s",
                           tab->editor.status);
            replaced = tuicon_editor_replace_all(&tab->editor);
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
                tuicon_editor_set_status(&tab->editor,
                                         "No matching occurrence was found.");
            }
        }
        break;
    case ACTION_EDITOR_GOTO:
        tuicon_app_editor_open_modal(&tab->editor, TUICON_EDITOR_MODAL_GOTO, "");
        break;
    case ACTION_EDITOR_APPLY_GOTO:
        {
            size_t position;
            if (!(tab->editor.kind == TUICON_EDITOR_HEX ?
                  tuicon_app_parse_offset(tab->editor.input, &position) :
                  tuicon_app_parse_size(tab->editor.input, &position))) {
                tuicon_editor_set_status(
                    &tab->editor,
                    tab->editor.kind == TUICON_EDITOR_HEX ?
                    "Enter a decimal or 0x-prefixed HEX offset." :
                    "Enter an unsigned decimal line number.");
            } else if (tab->editor.kind == TUICON_EDITOR_HEX) {
                if (position > tab->editor.document.length) {
                    tuicon_editor_set_status(&tab->editor, "Offset is outside the document.");
                } else {
                    tab->editor.cursor = position; tuicon_editor_clear_selection(&tab->editor);
                    tab->editor.preferred_column = SIZE_MAX;
                    tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
                }
            } else if (tuicon_editor_goto_line(&tab->editor, position)) {
                tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
            } else {
                tuicon_editor_set_status(&tab->editor, "Line is outside the document.");
            }
        }
        break;
    case ACTION_EDITOR_SETTINGS:
        if (tab->kind != TUICON_TAB_TEXT_EDITOR &&
            tab->kind != TUICON_TAB_HEX_EDITOR) break;
        if (tab->editor.modal == TUICON_EDITOR_MODAL_SETTINGS) {
            tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
        } else {
            tab->ui.help_open = false;
            tab->editor.modal = TUICON_EDITOR_MODAL_SETTINGS;
            tab->editor.modal_field = 0U;
        }
        break;
    case ACTION_EDITOR_TOGGLE_AUTO_INDENT:
        tab->editor.auto_indent = !tab->editor.auto_indent;
        tuicon_editor_set_status(
            &tab->editor,
            tab->editor.auto_indent ?
            "Auto-indent enabled." : "Auto-indent disabled.");
        break;
    case ACTION_EDITOR_TOGGLE_WRAP:
        if (tab->editor.kind != TUICON_EDITOR_TEXT) {
            tuicon_editor_set_status(
                &tab->editor, "Text wrap is available for text documents.");
        } else {
            tab->editor.wrap_text = !tab->editor.wrap_text;
            tab->editor.scroll_column = 0U;
            tab->editor.scroll_wrap_row = 0U;
            tuicon_editor_set_status(
                &tab->editor, tab->editor.wrap_text ?
                "Text wrap enabled." : "Text wrap disabled.");
        }
        break;
    case ACTION_EDITOR_TOGGLE_FOLDING:
        if (tab->editor.kind != TUICON_EDITOR_TEXT) {
            tuicon_editor_set_status(
                &tab->editor, "Text folding is available for text documents.");
        } else {
            tab->editor.folding_enabled = !tab->editor.folding_enabled;
            if (!tab->editor.folding_enabled) {
                tuicon_editor_clear_folds(&tab->editor);
            }
            tuicon_editor_set_status(
                &tab->editor, tab->editor.folding_enabled ?
                "Text folding enabled. Click +/- in the gutter or press Ctrl+-." :
                "Text folding disabled.");
        }
        break;
    case ACTION_EDITOR_TOGGLE_FOLD:
        if (tab->editor.kind != TUICON_EDITOR_TEXT ||
            !tab->editor.folding_enabled) {
            tuicon_editor_set_status(
                &tab->editor, "Enable text folding in Editor Settings first.");
        } else {
            size_t line = tab->editor.pending_fold_line;
            if (line == SIZE_MAX) {
                tuicon_document_offset_position(
                    &tab->editor.document, tab->editor.cursor, &line, NULL);
            }
            tab->editor.pending_fold_line = SIZE_MAX;
            if (!tuicon_editor_toggle_fold(&tab->editor, line)) {
                tuicon_editor_set_status(
                    &tab->editor, "The current line has no foldable block.");
            }
        }
        break;
    case ACTION_EDITOR_SYNTAX_SELECT:
        if (tab->kind != TUICON_TAB_TEXT_EDITOR) {
            tuicon_editor_set_status(
                &tab->editor,
                "Syntax highlighting is available for text tabs.");
            break;
        }
        tuicon_app_editor_open_modal(
            &tab->editor, TUICON_EDITOR_MODAL_SYNTAX,
            tab->editor.syntax_plugin != NULL ?
            tab->editor.syntax_plugin->id :
            tab->editor.syntax_enabled &&
            tab->editor.syntax.id[0] != '\0' ?
            tab->editor.syntax.id : "none");
        break;
    case ACTION_EDITOR_APPLY_SYNTAX:
        if (tuicon_app_set_syntax(
                app, tab, tab->editor.input)) {
            char syntax_name[TUICON_SYNTAX_ID_CAPACITY];
            (void)snprintf(syntax_name, sizeof(syntax_name),
                           "%.31s", tab->editor.input);
            tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
            (void)snprintf(
                tab->editor.status, sizeof(tab->editor.status),
                "Syntax mode: %s.", syntax_name);
        } else {
            tuicon_editor_set_status(
                &tab->editor,
                "Unknown syntax mode or extension ID.");
        }
        break;
    case ACTION_EDITOR_LOAD_SYNTAX_DEFINITION:
        if (tab->kind != TUICON_TAB_TEXT_EDITOR) {
            tuicon_editor_set_status(
                &tab->editor,
                "Syntax definitions can be loaded from text tabs.");
            break;
        }
        error[0] = '\0';
        (void)tuicon_app_show_file_browser(
            app, tab, TUICON_FILE_BROWSER_OPEN,
            TUICON_FILE_BROWSER_SYNTAX_DEFINITION,
            error, sizeof(error));
        break;
    case ACTION_EDITOR_LOAD_SYNTAX_PLUGIN:
        if (tab->kind != TUICON_TAB_TEXT_EDITOR) {
            tuicon_editor_set_status(
                &tab->editor,
                "Syntax plugins can be loaded from text tabs.");
            break;
        }
        error[0] = '\0';
        (void)tuicon_app_show_file_browser(
            app, tab, TUICON_FILE_BROWSER_OPEN,
            TUICON_FILE_BROWSER_SYNTAX_PLUGIN,
            error, sizeof(error));
        break;
    case ACTION_EDITOR_APPLY_SYNTAX_DEFINITION:
        error[0] = '\0';
        tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
        if (!tuicon_app_load_syntax_definition(
                app, tab, tab->editor.input,
                error, sizeof(error))) {
            tuicon_editor_set_status(
                &tab->editor,
                error[0] != '\0' ? error :
                "Cannot load syntax definition.");
        }
        break;
    case ACTION_EDITOR_APPLY_SYNTAX_PLUGIN:
        error[0] = '\0';
        tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
        if (!tuicon_app_prepare_syntax_plugin(
                app, tab, tab->editor.input,
                error, sizeof(error))) {
            tuicon_editor_set_status(
                &tab->editor,
                error[0] != '\0' ? error :
                "Cannot inspect native syntax plugin.");
        }
        break;
    case ACTION_EDITOR_PLUGIN_TRUST_ONCE:
    case ACTION_EDITOR_PLUGIN_TRUST_ALWAYS:
        error[0] = '\0';
        if (!tuicon_app_finish_syntax_plugin(
                app,
                action == ACTION_EDITOR_PLUGIN_TRUST_ALWAYS,
                error, sizeof(error))) {
            tuicon_editor_set_status(
                &tab->editor,
                error[0] != '\0' ? error :
                "Cannot load native syntax plugin.");
        }
        break;
    case ACTION_EDITOR_PLUGIN_CANCEL:
        app->pending_plugin_active = false;
        tab->editor.pending_path[0] = '\0';
        tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
        tuicon_editor_set_status(
            &tab->editor, "Native plugin loading cancelled.");
        break;
    case ACTION_EDITOR_TOGGLE_LINES:
        tab->editor.line_numbers = !tab->editor.line_numbers;
        tuicon_editor_set_status(&tab->editor,
                                 tab->editor.line_numbers ? "Line numbers enabled." :
                                 "Line numbers disabled.");
        break;
    case ACTION_EDITOR_TOGGLE_HEX_COLUMN: (void)tuicon_editor_hex_toggle_column(&tab->editor); break;
    case ACTION_EDITOR_TAB: (void)tuicon_editor_tab(&tab->editor, false); break;
    case ACTION_EDITOR_REVERSE_TAB: (void)tuicon_editor_tab(&tab->editor, true); break;
    case ACTION_EDITOR_SET_CURSOR:
        if (tab->editor.pending_mouse_selection == 1U) {
            tuicon_editor_select_word_at(&tab->editor, tab->editor.pending_target);
        } else if (tab->editor.pending_mouse_selection == 2U) {
            tuicon_editor_select_line_at(&tab->editor, tab->editor.pending_target_end);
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
        if (tab->editor.kind != TUICON_EDITOR_TEXT) {
            tuicon_editor_set_status(&tab->editor, "Lint is available for text documents.");
        } else {
            TuiconSyntaxFlavor flavor = tab->editor.syntax_enabled &&
                                         tab->editor.syntax_plugin == NULL ?
                                         tab->editor.syntax.flavor :
                                         TUICON_SYNTAX_GENERIC;
            error[0] = '\0';
            if (!tuicon_lint_start(&tab->editor.lint, &tab->editor.document,
                                   flavor, error, sizeof(error))) {
                tuicon_editor_set_status(&tab->editor,
                                         error[0] != '\0' ? error :
                                         "Cannot start lint.");
            } else {
                tuicon_app_lint_status(tab);
            }
        }
        break;
    case ACTION_EDITOR_LINT_NEXT:
        tuicon_lint_select(&tab->editor.lint, 1);
        tuicon_app_open_selected_diagnostic(tab);
        break;
    case ACTION_EDITOR_LINT_PREVIOUS:
        tuicon_lint_select(&tab->editor.lint, -1);
        tuicon_app_open_selected_diagnostic(tab);
        break;
    case ACTION_EDITOR_LINT_SELECT:
        if (tab->editor.pending_target < tab->editor.lint.diagnostic_count) {
            tab->editor.lint.selected_diagnostic = tab->editor.pending_target;
            tuicon_app_open_selected_diagnostic(tab);
        }
        break;
    case ACTION_EDITOR_DISCARD_CLOSE:
        tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
        if (app->quit_after_dirty) {
            tuicon_document_mark_clean(&tab->editor.document);
            tuicon_app_continue_quit(app);
        } else {
            tuicon_app_close_tab(app, app->active_tab);
        }
        break;
    case ACTION_EDITOR_SAVE_CLOSE:
        if (!tab->editor.file.has_path) {
            tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
            error[0] = '\0';
            (void)tuicon_app_show_file_browser(
                app, tab, TUICON_FILE_BROWSER_SAVE_AS,
                TUICON_FILE_BROWSER_SAVE_DOCUMENT,
                error, sizeof(error));
        } else if (tuicon_app_save_editor(
                       &tab->editor, false, error, sizeof(error))) {
            tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
            if (app->quit_after_dirty) tuicon_app_continue_quit(app);
            else if (tab->editor.close_after_save) tuicon_app_close_tab(app, app->active_tab);
        }
        break;
    case ACTION_EDITOR_OVERWRITE:
        if (tab->editor.has_pending_file) {
            tab->editor.file = tab->editor.pending_file;
            tab->editor.has_pending_file = false;
            tab->editor.pending_encoding[0] = '\0';
            (void)snprintf(tab->title, sizeof(tab->title), "%.48s",
                           tuicon_app_basename(tab->editor.file.display_path));
            tuicon_app_apply_syntax(app, tab);
        }
        if (tuicon_app_save_editor(&tab->editor, true, error, sizeof(error))) {
            bool close_after = tab->editor.close_after_save;
            tab->editor.modal = TUICON_EDITOR_MODAL_NONE;
            if (app->quit_after_dirty) tuicon_app_continue_quit(app);
            else if (close_after) tuicon_app_close_tab(app, app->active_tab);
        }
        break;
    case ACTION_FILE_BROWSER_CANCEL:
        {
            TuiconTab *owner = tuicon_app_find_tab_id(
                app, app->file_browser.owner_tab_id);
            tuicon_file_browser_close(&app->file_browser);
            if (owner != NULL && owner->kind != TUICON_TAB_SERIAL) {
                owner->editor.modal = TUICON_EDITOR_MODAL_NONE;
                owner->editor.pending_encoding[0] = '\0';
                owner->editor.has_pending_file = false;
                tuicon_editor_set_status(&owner->editor,
                                         "File operation cancelled.");
            }
        }
        break;
    case ACTION_FILE_BROWSER_MOVE:
        tuicon_file_browser_move(&app->file_browser,
                                 app->file_browser.pending_move);
        app->file_browser.pending_move = 0;
        break;
    case ACTION_FILE_BROWSER_HOME:
        tuicon_file_browser_select_home(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_END:
        tuicon_file_browser_select_end(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_PARENT:
        error[0] = '\0';
        if (!tuicon_file_browser_parent(
                &app->file_browser, error, sizeof(error))) {
            (void)snprintf(app->file_browser.status,
                           sizeof(app->file_browser.status), "%s",
                           error[0] != '\0' ? error :
                           "Cannot open the parent directory.");
        }
        break;
    case ACTION_FILE_BROWSER_ACTIVATE:
        {
            char path[TUICON_FILE_PATH_CAPACITY];
            TuiconFileBrowserResult browser_result;
            TuiconFileBrowserMode browser_mode =
                app->file_browser.mode;
            TuiconFileBrowserPurpose browser_purpose =
                app->file_browser.purpose;
            unsigned owner_id = app->file_browser.owner_tab_id;
            error[0] = '\0';
            browser_result = tuicon_file_browser_activate(
                &app->file_browser, path, error, sizeof(error));
            if (browser_result == TUICON_FILE_BROWSER_RESULT_ERROR) {
                (void)snprintf(app->file_browser.status,
                               sizeof(app->file_browser.status), "%s",
                               error[0] != '\0' ? error :
                               "Cannot use the selected item.");
            } else if (browser_result ==
                       TUICON_FILE_BROWSER_RESULT_SELECTED) {
                TuiconTab *owner =
                    tuicon_app_find_tab_id(app, owner_id);
                if (owner == NULL ||
                    owner->kind == TUICON_TAB_SERIAL) {
                    tuicon_file_browser_close(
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
                        TUICON_FILE_BROWSER_OPEN_DOCUMENT) {
                        owner->editor.modal =
                            TUICON_EDITOR_MODAL_OPEN;
                    } else if (browser_purpose ==
                               TUICON_FILE_BROWSER_SAVE_DOCUMENT) {
                        owner->editor.modal =
                            TUICON_EDITOR_MODAL_SAVE_AS;
                    } else {
                        owner->editor.modal =
                            TUICON_EDITOR_MODAL_NONE;
                    }
                    tuicon_file_browser_close(
                        &app->file_browser);
                    if (browser_purpose ==
                        TUICON_FILE_BROWSER_SYNTAX_DEFINITION) {
                        tuicon_app_action(
                            app,
                            ACTION_EDITOR_APPLY_SYNTAX_DEFINITION);
                    } else if (browser_purpose ==
                               TUICON_FILE_BROWSER_SYNTAX_PLUGIN) {
                        tuicon_app_action(
                            app,
                            ACTION_EDITOR_APPLY_SYNTAX_PLUGIN);
                    } else {
                        tuicon_app_action(
                            app,
                            browser_mode ==
                            TUICON_FILE_BROWSER_OPEN ?
                            ACTION_EDITOR_APPLY_OPEN :
                            ACTION_EDITOR_APPLY_SAVE_AS);
                    }
                }
            }
        }
        break;
    case ACTION_FILE_BROWSER_TOGGLE_HIDDEN:
        error[0] = '\0';
        if (!tuicon_file_browser_toggle_hidden(
                &app->file_browser, error, sizeof(error))) {
            (void)snprintf(app->file_browser.status,
                           sizeof(app->file_browser.status), "%s",
                           error[0] != '\0' ? error :
                           "Cannot refresh hidden files.");
        }
        break;
    case ACTION_FILE_BROWSER_INPUT:
        if (!tuicon_file_browser_insert(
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
        tuicon_file_browser_backspace(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_DELETE:
        tuicon_file_browser_delete(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_CURSOR_LEFT:
        tuicon_file_browser_cursor_left(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_CURSOR_RIGHT:
        tuicon_file_browser_cursor_right(&app->file_browser);
        break;
    case ACTION_FILE_BROWSER_CURSOR_HOME:
        app->file_browser.filename_cursor = 0U;
        break;
    case ACTION_FILE_BROWSER_CURSOR_END:
        app->file_browser.filename_cursor =
            app->file_browser.filename_length;
        break;
    case ACTION_FILE_BROWSER_SELECT:
        tuicon_file_browser_select(
            &app->file_browser,
            app->file_browser.pending_selection);
        break;
    case ACTION_FILE_BROWSER_FOCUS_LIST:
        app->file_browser.focus =
            TUICON_FILE_BROWSER_FOCUS_LIST;
        break;
    case ACTION_FILE_BROWSER_FOCUS_NAME:
        if (app->file_browser.mode ==
            TUICON_FILE_BROWSER_SAVE_AS) {
            app->file_browser.focus =
                TUICON_FILE_BROWSER_FOCUS_NAME;
        }
        break;
    case ACTION_NONE: case ACTION_COUNT: break;
    default: break;
    }
    app->needs_redraw = true;
}

static void tuicon_app_process_input(TuiconApp *app) {
    TuiconInputEvent event;
    while (tuicon_input_next(&app->input, &event)) {
        TuiconTab *tab = tuicon_app_active_tab(app);
        if (tab != NULL) {
            TuiconAction action =
                app->file_browser.active ?
                tuicon_file_browser_input_action(
                    &app->file_browser, &event) :
                tab->kind == TUICON_TAB_SERIAL ?
                tuicon_ui_input_action_for_terminal(
                    &tab->ui, &tab->emulator, &event) :
                tuicon_editor_ui_input_action(
                    &tab->ui, &tab->editor, &event);
            tuicon_app_action(app, action);
        }
    }
}

static void tuicon_app_redraw(TuiconApp *app) {
    TuiconTabLabel labels[TUICON_TAB_CAPACITY];
    TuiconTab *tab;
    size_t index;
    if (!app->needs_redraw) return;
    tab = tuicon_app_active_tab(app); if (tab == NULL) return;
    for (index = 0U; index < app->tab_count; index++) {
        TuiconTab *label_tab = &app->tabs[index];
        labels[index] = (TuiconTabLabel){
            .title = label_tab->title,
            .connected = label_tab->kind == TUICON_TAB_SERIAL && label_tab->serial.fd >= 0,
            .dirty = label_tab->kind != TUICON_TAB_SERIAL &&
                     tuicon_document_is_dirty(&label_tab->editor.document),
            .kind_marker = label_tab->kind == TUICON_TAB_SERIAL ? 'S' :
                           label_tab->kind == TUICON_TAB_HEX_EDITOR ? 'H' : 'T'
        };
    }
    tab->ui.suppress_cursor = app->file_browser.active;
    if (tab->kind == TUICON_TAB_SERIAL) {
        if (!tab->ui.hex_open) {
            tab->ui.scroll_offset = tab->emulator.view_offset;
            tab->ui.follow = tab->emulator.follow;
        }
        tuicon_ui_render(&tab->ui, &app->renderer, &tab->serial, &tab->emulator,
                         labels, app->tab_count, app->active_tab);
    } else {
        tuicon_editor_ui_render(&tab->ui, &tab->editor, &app->renderer,
                                labels, app->tab_count, app->active_tab);
    }
    tab->ui.suppress_cursor = false;
    if (app->file_browser.active) {
        tuicon_file_browser_render(
            &app->file_browser, &app->renderer,
            tab->ui.cursor_style);
    }
    if (tuicon_renderer_present(&app->renderer, app->terminal.output_fd)) app->needs_redraw = false;
    else app->should_quit = true;
}

static void tuicon_app_process_serial_event(TuiconApp *app, size_t tab_index, short revents) {
    TuiconTab *tab = &app->tabs[tab_index];
    char error[160];
    if (tab->kind != TUICON_TAB_SERIAL) return;
    if ((revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
        tuicon_serial_close(&tab->serial); tuicon_ui_set_status(&tab->ui, "Serial device disconnected."); app->needs_redraw = true; return;
    }
    if ((revents & POLLIN) != 0) {
        if (!tuicon_serial_read_available(&tab->serial, tuicon_app_receive_serial, tab, error, sizeof(error))) {
            tuicon_serial_close(&tab->serial); tuicon_ui_set_status(&tab->ui, error);
        }
        app->needs_redraw = true;
    }
    if ((revents & POLLOUT) != 0 && !tuicon_serial_flush(&tab->serial, error, sizeof(error))) {
        tuicon_serial_close(&tab->serial); tuicon_ui_set_status(&tab->ui, error); app->needs_redraw = true;
    }
}

static int tuicon_app_run_allocated(TuiconApp *app_state,
                                    const TuiconAppOptions *options) {
/*
 * TuiconApp contains the state for up to TUICON_TAB_CAPACITY editor tabs.
 * In particular, every editor owns a bounded diagnostics buffer.  Keeping
 * the aggregate on the main thread's stack can exceed the common 8 MiB
 * process stack limit before terminal setup even begins.  The public entry
 * point therefore owns this state on the heap; this alias keeps the
 * established field access readable inside the event loop.
 */
#define app (*app_state)
    char error[160];
    size_t startup_count, startup_index;
    size_t startup_sources[TUICON_TAB_CAPACITY] = { 0U };
    memset(&app, 0, sizeof(app));
    app.next_tab_id = 1U;
    tuicon_input_init(&app.input);
    tuicon_file_browser_init(&app.file_browser);
    app.osc52_enabled = options != NULL && options->osc52_enabled;
    tuicon_system_clipboard_init(&app.system_clipboard,
                                 TUICON_CLIPBOARD_MAX_BYTES);
    error[0] = '\0';
    if (options != NULL) {
        for (startup_index = 0U; startup_index < options->syntax_definition_count;
             startup_index++) {
            if (!tuicon_syntax_definition_load(options->syntax_definitions[startup_index],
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
            TuiconSyntaxPluginIdentity approved_identity;
            bool approved;
            if (!tuicon_syntax_plugin_inspect(options->syntax_plugins[startup_index],
                                              &approved_identity, error,
                                              sizeof(error)) ||
                !tuicon_app_plugin_confirmation(&approved_identity, &approved,
                                                error, sizeof(error))) {
                (void)fprintf(stderr, "%s: %s\n",
                              options->syntax_plugins[startup_index],
                              error[0] != '\0' ? error :
                              "native plugin approval failed");
                tuicon_app_unload_plugins(&app);
                return 1;
            }
            if (!approved) continue;
            if (!tuicon_syntax_plugin_load(
                    options->syntax_plugins[startup_index],
                    &app.syntax_plugins[app.syntax_plugin_count],
                    error, sizeof(error)) ||
                !tuicon_app_plugin_identity_same(
                    &approved_identity,
                    &app.syntax_plugins[app.syntax_plugin_count].identity)) {
                if (app.syntax_plugins[app.syntax_plugin_count].loaded) {
                    tuicon_syntax_plugin_unload(
                        &app.syntax_plugins[app.syntax_plugin_count]);
                }
                (void)fprintf(stderr, "%s: %s\n",
                              options->syntax_plugins[startup_index],
                              error[0] != '\0' ? error :
                              "plugin changed after approval");
                tuicon_app_unload_plugins(&app);
                return 1;
            }
            app.syntax_plugin_count++;
        }
    }
    tuicon_app_load_persistent_plugins(&app);
    app.port_count = tuicon_serial_discover(app.ports, TUICON_SERIAL_PORT_CAPACITY);
    startup_count = options != NULL ? options->startup_count : 0U;
    if (startup_count == 0U) {
        if (!tuicon_app_editor_tab_init(
                &app.tabs[0], app.next_tab_id++,
                TUICON_EDITOR_TEXT, NULL, 0U, false)) {
            tuicon_app_unload_plugins(&app);
            return 1;
        }
        app.tab_count = 1U;
        if (options != NULL) {
            app.tabs[0].ui.cursor_style = options->cursor_style;
        }
    } else {
        for (startup_index = 0U; startup_index < startup_count; startup_index++) {
            const TuiconStartupItem *item = &options->startup[startup_index];
            TuiconTab *startup_tab = &app.tabs[app.tab_count];
            bool initialized = false;
            if (item->kind == TUICON_STARTUP_DEVICE) {
                initialized = tuicon_app_tab_init(&app, startup_tab, app.next_tab_id++);
                if (initialized) startup_tab->serial.config = options->serial_config;
            } else if (item->kind == TUICON_STARTUP_TEXT) {
                initialized = tuicon_app_editor_tab_init(startup_tab, app.next_tab_id++,
                                                         TUICON_EDITOR_TEXT,
                                                         (const uint8_t *)item->value,
                                                         strlen(item->value), true);
            } else {
                const char *encoding = strcmp(options->encoding, "auto") == 0 ?
                                       NULL : options->encoding;
                TuiconFileResult load_result;
                size_t existing;
                if (tuicon_app_find_open_file(
                        &app, item->value, &existing)) {
                    tuicon_editor_set_status(
                        &app.tabs[existing].editor,
                        "File is already open in this tab.");
                    app.active_tab = existing;
                    continue;
                }
                initialized = tuicon_app_file_tab_init(startup_tab, app.next_tab_id++,
                                                       item->value, encoding, error,
                                                       sizeof(error), &load_result);
                (void)load_result;
            }
            if (!initialized) {
                size_t destroy_index;
                for (destroy_index = 0U; destroy_index < app.tab_count; destroy_index++) {
                    tuicon_app_tab_destroy(&app.tabs[destroy_index]);
                }
                (void)fprintf(stderr, "%s\n", error[0] != '\0' ? error :
                              "cannot initialize startup tab");
                tuicon_app_unload_plugins(&app);
                return 1;
            }
            if (startup_tab->kind != TUICON_TAB_SERIAL) {
                tuicon_app_apply_syntax(&app, startup_tab);
                if (startup_tab->editor.file.has_path) {
                    size_t existing;
                    if (tuicon_app_find_open_file(
                            &app, startup_tab->editor.file.real_path,
                            &existing)) {
                        tuicon_app_tab_destroy(startup_tab);
                        tuicon_editor_set_status(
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
    tuicon_terminal_install_signal_handlers();
    if (!tuicon_terminal_start(&app.terminal, STDIN_FILENO, STDOUT_FILENO, error, sizeof(error))) {
        (void)fprintf(stderr, "%s\n", error);
        for (startup_index = 0U; startup_index < app.tab_count; startup_index++) {
            tuicon_app_tab_destroy(&app.tabs[startup_index]);
        }
        tuicon_app_unload_plugins(&app);
        return 1;
    }
    if (!tuicon_renderer_resize(&app.renderer, app.terminal.columns, app.terminal.rows) || !tuicon_app_resize_emulators(&app)) {
        tuicon_terminal_restore(&app.terminal);
        for (startup_index = 0U; startup_index < app.tab_count; startup_index++) {
            tuicon_app_tab_destroy(&app.tabs[startup_index]);
        }
        tuicon_app_unload_plugins(&app);
        (void)fprintf(stderr, "cannot allocate terminal screen\n"); return 1;
    }
    if (options != NULL && options->startup_count > 0U) {
        for (startup_index = 0U; startup_index < app.tab_count; startup_index++) {
            TuiconTab *startup_tab = &app.tabs[startup_index];
            const TuiconStartupItem *item =
                &options->startup[startup_sources[startup_index]];
            if (startup_tab->kind == TUICON_TAB_SERIAL &&
                item->kind == TUICON_STARTUP_DEVICE) {
                if (!tuicon_serial_open(&startup_tab->serial, item->value,
                                        &startup_tab->serial.config, error, sizeof(error))) {
                    tuicon_ui_set_status(&startup_tab->ui, error);
                } else {
                    startup_tab->ui.focus = TUICON_FOCUS_TERMINAL;
                    (void)snprintf(startup_tab->ui.status, sizeof(startup_tab->ui.status),
                                   "Connected to %.140s.", item->value);
                }
            }
        }
    } else if (options != NULL && options->connect_on_start && app.tabs[0].kind == TUICON_TAB_SERIAL) {
        if (!tuicon_serial_open(&app.tabs[0].serial, options->device,
                                &app.tabs[0].serial.config, error, sizeof(error))) {
            tuicon_ui_set_status(&app.tabs[0].ui, error);
        }
    }
    app.active_tab = 0U;
    app.needs_redraw = true;
    while (!app.should_quit) {
        struct pollfd fds[2U + TUICON_TAB_CAPACITY];
        size_t tab_map[TUICON_TAB_CAPACITY];
        size_t clipboard_poll_index = SIZE_MAX;
        nfds_t count = 1U;
        int signals, result; uint8_t input[TUICON_INPUT_READ_CAPACITY]; size_t index;
        fds[0] = (struct pollfd){ .fd = app.terminal.input_fd, .events = POLLIN, .revents = 0 };
        for (index = 0U; index < app.tab_count; index++) {
            if (app.tabs[index].kind == TUICON_TAB_SERIAL && app.tabs[index].serial.fd >= 0) {
                tab_map[count - 1U] = index;
                fds[count++] = (struct pollfd){ .fd = app.tabs[index].serial.fd,
                    .events = (short)(POLLIN | (app.tabs[index].serial.tx.length > 0U ? POLLOUT : 0)), .revents = 0 };
            } else if (app.tabs[index].kind != TUICON_TAB_SERIAL &&
                       app.tabs[index].editor.lint.state == TUICON_LINT_RUNNING &&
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
                tuicon_system_clipboard_events(&app.system_clipboard);
            if (clipboard_events != 0) {
                clipboard_poll_index = (size_t)count;
                fds[count++] = (struct pollfd){
                    .fd = app.system_clipboard.fd,
                    .events = clipboard_events, .revents = 0
                };
            }
        }
        tuicon_app_redraw(&app); result = poll(fds, count, TUICON_POLL_TIMEOUT_MS);
        if (result < 0 && errno != EINTR) { tuicon_ui_set_status(&tuicon_app_active_tab(&app)->ui, "poll failed; exiting."); app.should_quit = true; }
        signals = tuicon_terminal_take_signals();
        if ((signals & 2) != 0) app.should_quit = true;
        if ((signals & 1) != 0 && tuicon_terminal_refresh_size(&app.terminal) &&
            tuicon_renderer_resize(&app.renderer, app.terminal.columns, app.terminal.rows)) {
            if (tuicon_app_resize_emulators(&app)) app.needs_redraw = true;
            else tuicon_ui_set_status(&tuicon_app_active_tab(&app)->ui, "Terminal screen resize failed.");
        }
        if (result > 0 && (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) app.should_quit = true;
        if (result > 0 && (fds[0].revents & POLLIN) != 0) {
            ssize_t read_count = tuicon_terminal_read_input(&app.terminal, input, sizeof(input));
            if (read_count > 0) tuicon_input_feed(&app.input, input, (size_t)read_count);
            else if (read_count < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
                app.should_quit = true;
            }
        }
        if (result > 0) {
            for (index = 1U; index < (size_t)count; index++) {
                TuiconTab *event_tab;
                if (index == clipboard_poll_index) continue;
                event_tab = &app.tabs[tab_map[index - 1U]];
                if (fds[index].revents == 0) continue;
                if (event_tab->kind == TUICON_TAB_SERIAL) {
                    tuicon_app_process_serial_event(&app, tab_map[index - 1U],
                                                    fds[index].revents);
                } else if (tuicon_lint_process(&event_tab->editor.lint,
                                               fds[index].revents)) {
                    tuicon_app_lint_status(event_tab);
                    app.needs_redraw = true;
                }
            }
        }
        for (index = 0U; index < app.tab_count; index++) {
            if (app.tabs[index].kind != TUICON_TAB_SERIAL &&
                tuicon_lint_process(&app.tabs[index].editor.lint, 0)) {
                tuicon_app_lint_status(&app.tabs[index]);
                app.needs_redraw = true;
            }
        }
        tuicon_app_system_clipboard_result(
            &app, tuicon_system_clipboard_process(
                      &app.system_clipboard,
                      clipboard_poll_index != SIZE_MAX ?
                      fds[clipboard_poll_index].revents : 0));
        /*
         * Terminal emulators are allowed to deliver an escape sequence in
         * more than one read.  Only turn a pending ESC into a standalone
         * Escape key after a real idle poll interval; flushing it after every
         * serial event splits F-keys and cursor keys into unrelated bytes.
         */
        if (result == 0) tuicon_input_timeout(&app.input);
        tuicon_app_process_input(&app);
    }
    for (size_t index = 0U; index < app.tab_count; index++) tuicon_app_tab_destroy(&app.tabs[index]);
    free(app.clipboard.data);
    tuicon_system_clipboard_destroy(&app.system_clipboard);
    tuicon_file_browser_destroy(&app.file_browser);
    tuicon_renderer_destroy(&app.renderer); tuicon_terminal_restore(&app.terminal);
    tuicon_app_unload_plugins(&app);
#undef app
    return 0;
}

int tuicon_app_run(const TuiconAppOptions *options) {
    TuiconApp *app;
    int result;

    app = malloc(sizeof(*app));
    if (app == NULL) {
        (void)fprintf(stderr, "cannot allocate application state\n");
        return 1;
    }
    result = tuicon_app_run_allocated(app, options);
    free(app);
    return result;
}
