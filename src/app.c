#include "tuicon/app.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { TUICON_POLL_TIMEOUT_MS = 50, TUICON_INPUT_READ_CAPACITY = 4096, TUICON_SCROLL_STEP_BYTES = 32 };

static TuiconTab *tuicon_app_active_tab(TuiconApp *app) {
    return app != NULL && app->active_tab < app->tab_count ? &app->tabs[app->active_tab] : NULL;
}

static bool tuicon_app_resize_emulators(TuiconApp *app) {
    int columns, rows;
    size_t index;
    if (app == NULL) return false;
    columns = app->terminal.columns - 6;
    rows = app->terminal.rows - 7;
    if (columns <= 0 || rows <= 0) return false;
    for (index = 0U; index < app->tab_count; index++) {
        if (!tuicon_terminal_emulator_resize(&app->tabs[index].emulator, columns, rows)) return false;
    }
    return true;
}

static void tuicon_app_copy_ports_to_tab(const TuiconApp *app, TuiconTab *tab) {
    char selected[TUICON_SERIAL_PATH_CAPACITY];
    size_t index;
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
    tab->id = id; tab->log_fd = -1;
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

static void tuicon_app_tab_destroy(TuiconTab *tab) {
    if (tab == NULL) return;
    if (tab->log_fd >= 0) (void)close(tab->log_fd);
    tab->log_fd = -1; tab->ui.logging_enabled = false;
    tuicon_serial_destroy(&tab->serial);
    tuicon_terminal_emulator_destroy(&tab->emulator);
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
    tuicon_terminal_emulator_feed(&tab->emulator, data, length);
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
    for (index = 0U; index < app->tab_count; index++) tuicon_app_copy_ports_to_tab(app, &app->tabs[index]);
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
    tuicon_ui_set_status(&tuicon_app_active_tab(app)->ui, "Terminal tab closed.");
}

static bool tuicon_app_update_selection(TuiconTab *tab, bool begin) {
    size_t start, end;
    if (tab == NULL || !tuicon_ui_terminal_selection_range(&tab->ui, &tab->serial.rx,
                                                            tab->ui.selection_mouse_x, tab->ui.selection_mouse_y,
                                                            &start, &end)) {
        if (begin) tab->ui.selection_active = false;
        return false;
    }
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

static void tuicon_app_copy_selection(TuiconApp *app, TuiconTab *tab) {
    size_t length, copied;
    bool terminal_copied;
    if (app == NULL || tab == NULL) return;
    if (!tab->ui.selection_active || tab->ui.selection_end <= tab->ui.selection_start ||
        tab->ui.selection_end > tab->serial.rx.length) {
        tuicon_ui_set_status(&tab->ui, "Select terminal text before copying.");
        return;
    }
    length = tab->ui.selection_end - tab->ui.selection_start;
    if (length > sizeof(tab->ui.clipboard)) length = sizeof(tab->ui.clipboard);
    copied = tuicon_buffer_peek(&tab->serial.rx, tab->ui.selection_start, tab->ui.clipboard, length);
    tab->ui.clipboard_length = copied;
    if (copied == 0U) { tuicon_ui_set_status(&tab->ui, "Selected text is no longer available."); return; }
    terminal_copied = tuicon_terminal_copy_to_clipboard(&app->terminal, tab->ui.clipboard, copied);
    if (copied < tab->ui.selection_end - tab->ui.selection_start) {
        tuicon_ui_set_status(&tab->ui, "Selection truncated to 4096 bytes and copied.");
    } else if (terminal_copied) {
        tuicon_ui_set_status(&tab->ui, "Selection copied to this tab and the terminal clipboard.");
    } else {
        tuicon_ui_set_status(&tab->ui, "Selection copied to this tab.");
    }
}

static void tuicon_app_action(TuiconApp *app, TuiconAction action) {
    TuiconTab *tab = tuicon_app_active_tab(app);
    char error[160];
    if (tab == NULL) return;
    switch (action) {
    case ACTION_QUIT: app->should_quit = true; break;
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
    case ACTION_COPY_SELECTION: tuicon_app_copy_selection(app, tab); break;
    case ACTION_PASTE_SELECTION:
        if (tab->serial.fd < 0) tuicon_ui_set_status(&tab->ui, "Cannot paste: no serial port connected.");
        else if (tab->ui.clipboard_length == 0U) tuicon_ui_set_status(&tab->ui, "No copied selection in this tab.");
        else if (!tuicon_serial_queue(&tab->serial, tab->ui.clipboard, tab->ui.clipboard_length)) tuicon_ui_set_status(&tab->ui, "Transmit queue is full.");
        else { tuicon_app_log_bytes(tab, "TX", tab->ui.clipboard, tab->ui.clipboard_length); tuicon_ui_set_status(&tab->ui, "Copied selection queued for transmission."); }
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
        tab->ui.scroll_offset = 0U;
        tab->ui.follow = true;
        tab->ui.selection_active = false;
        tab->ui.selection_dragging = false;
        tuicon_ui_set_status(&tab->ui, "Terminal view cleared.");
        break;
    case ACTION_SCROLL_UP:
        if (tab->serial.rx.length > tab->ui.scroll_offset) { size_t remaining = tab->serial.rx.length - tab->ui.scroll_offset; tab->ui.scroll_offset += remaining < TUICON_SCROLL_STEP_BYTES ? remaining : TUICON_SCROLL_STEP_BYTES; }
        tab->ui.follow = false; break;
    case ACTION_SCROLL_DOWN: tab->ui.scroll_offset = tab->ui.scroll_offset < TUICON_SCROLL_STEP_BYTES ? 0U : tab->ui.scroll_offset - TUICON_SCROLL_STEP_BYTES; if (tab->ui.scroll_offset == 0U) tab->ui.follow = true; break;
    case ACTION_SCROLL_HOME: tab->ui.scroll_offset = tab->serial.rx.length; tab->ui.follow = false; break;
    case ACTION_SCROLL_END: tab->ui.scroll_offset = 0U; tab->ui.follow = true; break;
    case ACTION_TOGGLE_FOLLOW: tab->ui.follow = !tab->ui.follow; break;
    case ACTION_TOGGLE_VIEW_MODE: tab->ui.view_mode = (TuiconViewMode)((tab->ui.view_mode + 1) % 3); break;
    case ACTION_FORCE_REDRAW: app->renderer.force_full = true; break;
    case ACTION_NEW_TAB:
        if (app->tab_count == TUICON_TAB_CAPACITY) tuicon_ui_set_status(&tab->ui, "Maximum of 8 terminal tabs reached.");
        else if (tuicon_app_tab_init(app, &app->tabs[app->tab_count], app->next_tab_id++)) { app->active_tab = app->tab_count++; tuicon_ui_set_status(&tuicon_app_active_tab(app)->ui, "New terminal tab ready. Press F2 to select a port."); }
        else tuicon_ui_set_status(&tab->ui, "Cannot create terminal tab.");
        break;
    case ACTION_SWITCH_TAB_PREVIOUS: app->active_tab = app->active_tab == 0U ? app->tab_count - 1U : app->active_tab - 1U; break;
    case ACTION_SWITCH_TAB_NEXT: app->active_tab = (app->active_tab + 1U) % app->tab_count; break;
    case ACTION_SELECT_TAB: if (tab->ui.tab_target < app->tab_count) app->active_tab = tab->ui.tab_target; break;
    case ACTION_CLOSE_TAB_REQUEST:
        if (tab->ui.tab_target < app->tab_count) app->active_tab = tab->ui.tab_target;
        tab = tuicon_app_active_tab(app);
        if (app->tab_count <= 1U) tuicon_ui_set_status(&tab->ui, "The last terminal tab cannot be closed.");
        else if (tab->serial.fd >= 0) tab->ui.close_confirm_open = true;
        else tuicon_app_close_tab(app, app->active_tab);
        break;
    case ACTION_CLOSE_TAB_CONFIRM: tuicon_app_close_tab(app, app->active_tab); break;
    case ACTION_CLOSE_TAB_CANCEL: tab->ui.close_confirm_open = false; tab->ui.rename_open = false; break;
    case ACTION_RENAME_TAB:
        tab->ui.rename_open = true; tab->ui.close_confirm_open = false; tab->ui.hex_open = false; tab->ui.batch_send_open = false;
        tab->ui.ports_open = false; tab->ui.settings_open = false; tab->ui.settings_choice_open = false;
        tab->ui.custom_baud_open = false; tab->ui.log_open = false;
        memcpy(tab->ui.rename, tab->title, sizeof(tab->title)); tab->ui.rename_length = strlen(tab->ui.rename); break;
    case ACTION_APPLY_TAB_RENAME:
        if (tab->ui.rename_length == 0U) tuicon_ui_set_status(&tab->ui, "Terminal name cannot be empty.");
        else { memcpy(tab->title, tab->ui.rename, tab->ui.rename_length + 1U); tab->ui.rename_open = false; tuicon_ui_set_status(&tab->ui, "Terminal tab renamed."); }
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
        if (tab != NULL) tuicon_app_action(app, tuicon_ui_input_action_for_terminal(&tab->ui, &tab->emulator, &event));
    }
}

static void tuicon_app_redraw(TuiconApp *app) {
    TuiconTabLabel labels[TUICON_TAB_CAPACITY];
    TuiconTab *tab;
    size_t index;
    if (!app->needs_redraw) return;
    tab = tuicon_app_active_tab(app); if (tab == NULL) return;
    for (index = 0U; index < app->tab_count; index++) {
        labels[index] = (TuiconTabLabel){ .title = app->tabs[index].title, .connected = app->tabs[index].serial.fd >= 0 };
    }
    tuicon_ui_render(&tab->ui, &app->renderer, &tab->serial, &tab->emulator, labels, app->tab_count, app->active_tab);
    if (tuicon_renderer_present(&app->renderer, app->terminal.output_fd)) app->needs_redraw = false;
    else app->should_quit = true;
}

static void tuicon_app_process_serial_event(TuiconApp *app, size_t tab_index, short revents) {
    TuiconTab *tab = &app->tabs[tab_index];
    char error[160];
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

int tuicon_app_run(const TuiconAppOptions *options) {
    TuiconApp app;
    char error[160];
    memset(&app, 0, sizeof(app)); app.next_tab_id = 1U; tuicon_input_init(&app.input);
    app.port_count = tuicon_serial_discover(app.ports, TUICON_SERIAL_PORT_CAPACITY);
    if (!tuicon_app_tab_init(&app, &app.tabs[0], app.next_tab_id++)) return 1;
    app.tab_count = 1U;
    if (options != NULL) {
        app.tabs[0].serial.config = options->serial_config;
        app.tabs[0].ui.cursor_style = options->cursor_style;
    }
    tuicon_terminal_install_signal_handlers();
    if (!tuicon_terminal_start(&app.terminal, STDIN_FILENO, STDOUT_FILENO, error, sizeof(error))) { (void)fprintf(stderr, "%s\n", error); tuicon_app_tab_destroy(&app.tabs[0]); return 1; }
    if (!tuicon_renderer_resize(&app.renderer, app.terminal.columns, app.terminal.rows) || !tuicon_app_resize_emulators(&app)) {
        tuicon_terminal_restore(&app.terminal); tuicon_app_tab_destroy(&app.tabs[0]);
        (void)fprintf(stderr, "cannot allocate terminal screen\n"); return 1;
    }
    if (options != NULL && options->connect_on_start) {
        if (!tuicon_serial_open(&app.tabs[0].serial, options->device, &app.tabs[0].serial.config, error, sizeof(error))) {
            tuicon_renderer_destroy(&app.renderer); tuicon_terminal_restore(&app.terminal); tuicon_app_tab_destroy(&app.tabs[0]);
            (void)fprintf(stderr, "%s\n", error); return 1;
        }
        app.tabs[0].ui.focus = TUICON_FOCUS_TERMINAL;
        (void)snprintf(app.tabs[0].ui.status, sizeof(app.tabs[0].ui.status), "Connected to %.140s.", options->device);
    }
    app.needs_redraw = true;
    while (!app.should_quit) {
        struct pollfd fds[1U + TUICON_TAB_CAPACITY]; size_t tab_map[TUICON_TAB_CAPACITY]; nfds_t count = 1U;
        int signals, result; uint8_t input[TUICON_INPUT_READ_CAPACITY]; size_t index;
        fds[0] = (struct pollfd){ .fd = app.terminal.input_fd, .events = POLLIN, .revents = 0 };
        for (index = 0U; index < app.tab_count; index++) {
            if (app.tabs[index].serial.fd >= 0) {
                tab_map[count - 1U] = index;
                fds[count++] = (struct pollfd){ .fd = app.tabs[index].serial.fd,
                    .events = (short)(POLLIN | (app.tabs[index].serial.tx.length > 0U ? POLLOUT : 0)), .revents = 0 };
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
        if (result > 0 && (fds[0].revents & POLLIN) != 0) { ssize_t read_count = read(app.terminal.input_fd, input, sizeof(input)); if (read_count > 0) tuicon_input_feed(&app.input, input, (size_t)read_count); }
        if (result > 0) {
            for (index = 1U; index < (size_t)count; index++) if (fds[index].revents != 0) tuicon_app_process_serial_event(&app, tab_map[index - 1U], fds[index].revents);
        }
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
    tuicon_renderer_destroy(&app.renderer); tuicon_terminal_restore(&app.terminal); return 0;
}
