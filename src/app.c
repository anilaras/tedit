#include "tuicon/app.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { TUICON_POLL_TIMEOUT_MS = 50, TUICON_INPUT_READ_CAPACITY = 4096 };
enum { TUICON_SCROLL_STEP_BYTES = 32 };

static TuiconFocus tuicon_app_focus_step(const TuiconApp *app, int direction) {
    TuiconFocus focus = app->ui.focus;
    unsigned attempts;
    for (attempts = 0U; attempts < TUICON_FOCUS_COUNT; attempts++) {
        focus = direction > 0 ? (TuiconFocus)((focus + 1) % TUICON_FOCUS_COUNT)
                              : (focus == TUICON_FOCUS_PORTS ? TUICON_FOCUS_COUNT - 1 : (TuiconFocus)(focus - 1));
        if (focus != TUICON_FOCUS_SEND || app->ui.ports_open) return focus;
    }
    return app->ui.focus;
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

static void tuicon_app_log_bytes(TuiconApp *app, const char *direction, const uint8_t *data, size_t length) {
    char line[2048];
    size_t index, used = 0U;
    if (app->log_fd < 0 || data == NULL || length == 0U) return;
    if (app->ui.log_raw) {
        uint8_t header[5];
        uint32_t record_length = length > UINT32_MAX ? UINT32_MAX : (uint32_t)length;
        header[0] = direction[0] == 'R' ? (uint8_t)'R' : (uint8_t)'T';
        header[1] = (uint8_t)(record_length >> 24U); header[2] = (uint8_t)(record_length >> 16U);
        header[3] = (uint8_t)(record_length >> 8U); header[4] = (uint8_t)record_length;
        (void)tuicon_app_log_write_all(app->log_fd, header, sizeof(header));
        (void)tuicon_app_log_write_all(app->log_fd, data, length);
        return;
    }
    (void)snprintf(line, sizeof(line), "%s ", direction);
    used = strlen(line);
    for (index = 0U; index < length && used + 4U < sizeof(line); index++) {
        int result = snprintf(line + used, sizeof(line) - used, "%02X ", data[index]);
        if (result < 0) return;
        used += (size_t)result;
    }
    if (used + 1U < sizeof(line)) line[used++] = '\n';
    (void)tuicon_app_log_write_all(app->log_fd, (const uint8_t *)line, used);
}

static bool tuicon_app_log_open(TuiconApp *app) {
    int fd = open("tuicon-capture.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    app->log_fd = fd;
    return true;
}

static void tuicon_app_apply_settings(TuiconApp *app, int direction) {
    static const unsigned baud_rates[] = { 50U, 75U, 110U, 134U, 150U, 200U, 300U, 600U, 1200U, 1800U,
                                           2400U, 4800U, 9600U, 19200U, 38400U, 57600U, 115200U, 230400U,
                                           460800U, 921600U };
    TuiconSerialConfig candidate = app->serial.config;
    char error[160];
    size_t index;
    if (app->ui.setting_index == 6U) {
        (void)direction;
        app->ui.wrap_text = !app->ui.wrap_text;
        tuicon_ui_set_status(&app->ui, app->ui.wrap_text ? "Text wrap enabled." : "Text wrap disabled.");
        return;
    }
    switch (app->ui.setting_index) {
    case 0U:
        for (index = 0U; index < sizeof(baud_rates) / sizeof(baud_rates[0]); index++) {
            if (baud_rates[index] == candidate.baud_rate) break;
        }
        if (index == sizeof(baud_rates) / sizeof(baud_rates[0])) index = 0U;
        else if (direction > 0) index = (index + 1U) % (sizeof(baud_rates) / sizeof(baud_rates[0]));
        else index = index == 0U ? sizeof(baud_rates) / sizeof(baud_rates[0]) - 1U : index - 1U;
        candidate.baud_rate = baud_rates[index];
        break;
    case 1U:
        candidate.data_bits = direction > 0 ? (candidate.data_bits == 8U ? 5U : candidate.data_bits + 1U)
                                            : (candidate.data_bits == 5U ? 8U : candidate.data_bits - 1U);
        break;
    case 2U:
        candidate.parity = direction > 0 ? (candidate.parity == TUICON_PARITY_ODD ? TUICON_PARITY_NONE : (TuiconParity)(candidate.parity + 1))
                                         : (candidate.parity == TUICON_PARITY_NONE ? TUICON_PARITY_ODD : (TuiconParity)(candidate.parity - 1));
        break;
    case 3U: candidate.stop_bits = candidate.stop_bits == 1U ? 2U : 1U; break;
    case 4U:
        candidate.flow_control = direction > 0 ? (candidate.flow_control == TUICON_FLOW_HARDWARE ? TUICON_FLOW_NONE : (TuiconFlowControl)(candidate.flow_control + 1))
                                               : (candidate.flow_control == TUICON_FLOW_NONE ? TUICON_FLOW_HARDWARE : (TuiconFlowControl)(candidate.flow_control - 1));
        break;
    case 5U: candidate.dtr = !candidate.dtr; candidate.rts = !candidate.rts; break;
    default: return;
    }
    if (app->serial.fd >= 0 && !tuicon_serial_reconfigure(&app->serial, &candidate, error, sizeof(error))) {
        tuicon_ui_set_status(&app->ui, error);
    } else {
        app->serial.config = candidate;
        tuicon_ui_set_status(&app->ui, app->serial.fd >= 0 ? "Serial settings applied." : "Settings will apply on connect.");
    }
}

static unsigned tuicon_app_current_setting_choice(const TuiconApp *app) {
    static const unsigned baud_rates[] = { 50U, 75U, 110U, 134U, 150U, 200U, 300U, 600U, 1200U, 1800U,
                                           2400U, 4800U, 9600U, 19200U, 38400U, 57600U, 115200U, 230400U,
                                           460800U, 921600U };
    size_t index;
    switch (app->ui.setting_index) {
    case 0U:
        for (index = 0U; index < sizeof(baud_rates) / sizeof(baud_rates[0]); index++) {
            if (baud_rates[index] == app->serial.config.baud_rate) return (unsigned)index;
        }
        return (unsigned)(sizeof(baud_rates) / sizeof(baud_rates[0]));
    case 1U: return app->serial.config.data_bits >= 5U && app->serial.config.data_bits <= 8U ? app->serial.config.data_bits - 5U : 3U;
    case 2U: return (unsigned)app->serial.config.parity;
    case 3U: return app->serial.config.stop_bits == 2U ? 1U : 0U;
    case 4U: return (unsigned)app->serial.config.flow_control;
    case 5U: return (app->serial.config.dtr ? 1U : 0U) | (app->serial.config.rts ? 2U : 0U);
    case 6U: return app->ui.wrap_text ? 0U : 1U;
    default: return 0U;
    }
}

static void tuicon_app_apply_setting_choice(TuiconApp *app) {
    static const unsigned baud_rates[] = { 50U, 75U, 110U, 134U, 150U, 200U, 300U, 600U, 1200U, 1800U,
                                           2400U, 4800U, 9600U, 19200U, 38400U, 57600U, 115200U, 230400U,
                                           460800U, 921600U };
    TuiconSerialConfig candidate = app->serial.config;
    char error[160];
    switch (app->ui.setting_index) {
    case 0U:
        if (app->ui.setting_choice >= sizeof(baud_rates) / sizeof(baud_rates[0])) {
            app->ui.settings_choice_open = false;
            app->ui.custom_baud_open = true;
            app->ui.custom_baud_length = (size_t)snprintf(app->ui.custom_baud, sizeof(app->ui.custom_baud), "%u", candidate.baud_rate);
            if (app->ui.custom_baud_length >= sizeof(app->ui.custom_baud)) app->ui.custom_baud_length = sizeof(app->ui.custom_baud) - 1U;
            return;
        }
        candidate.baud_rate = baud_rates[app->ui.setting_choice];
        break;
    case 1U: candidate.data_bits = 5U + app->ui.setting_choice % 4U; break;
    case 2U: candidate.parity = (TuiconParity)(app->ui.setting_choice % 3U); break;
    case 3U: candidate.stop_bits = 1U + app->ui.setting_choice % 2U; break;
    case 4U: candidate.flow_control = (TuiconFlowControl)(app->ui.setting_choice % 3U); break;
    case 5U:
        candidate.dtr = (app->ui.setting_choice & 1U) != 0U;
        candidate.rts = (app->ui.setting_choice & 2U) != 0U;
        break;
    case 6U:
        app->ui.wrap_text = app->ui.setting_choice == 0U;
        tuicon_ui_set_status(&app->ui, app->ui.wrap_text ? "Text wrap enabled." : "Text wrap disabled.");
        return;
    default: return;
    }
    if (app->serial.fd >= 0 && !tuicon_serial_reconfigure(&app->serial, &candidate, error, sizeof(error))) {
        tuicon_ui_set_status(&app->ui, error);
    } else {
        app->serial.config = candidate;
        tuicon_ui_set_status(&app->ui, app->serial.fd >= 0 ? "Serial settings applied." : "Settings will apply on connect.");
    }
}

static void tuicon_app_apply_custom_baud(TuiconApp *app) {
    TuiconSerialConfig candidate = app->serial.config;
    char error[160];
    size_t index;
    unsigned baud = 0U;
    if (app->ui.custom_baud_length == 0U) {
        tuicon_ui_set_status(&app->ui, "Enter a custom baud rate.");
        return;
    }
    for (index = 0U; index < app->ui.custom_baud_length; index++) {
        unsigned digit;
        if (app->ui.custom_baud[index] < '0' || app->ui.custom_baud[index] > '9') {
            tuicon_ui_set_status(&app->ui, "Custom baud must contain digits only.");
            return;
        }
        digit = (unsigned)(app->ui.custom_baud[index] - '0');
        if (baud > (4000000U - digit) / 10U) {
            tuicon_ui_set_status(&app->ui, "Custom baud must be between 1 and 4000000.");
            return;
        }
        baud = baud * 10U + digit;
    }
    candidate.baud_rate = baud;
    if (!tuicon_serial_config_valid(&candidate)) {
        tuicon_ui_set_status(&app->ui, "This platform does not support that baud rate.");
        return;
    }
    if (app->serial.fd >= 0 && !tuicon_serial_reconfigure(&app->serial, &candidate, error, sizeof(error))) {
        tuicon_ui_set_status(&app->ui, error);
        return;
    }
    app->serial.config = candidate;
    app->ui.custom_baud_open = false;
    tuicon_ui_set_status(&app->ui, app->serial.fd >= 0 ? "Custom baud rate applied." : "Custom baud will apply on connect.");
}

static int tuicon_app_hex_value(char character) {
    if (character >= '0' && character <= '9') return character - '0';
    if (character >= 'a' && character <= 'f') return character - 'a' + 10;
    if (character >= 'A' && character <= 'F') return character - 'A' + 10;
    return -1;
}

static bool tuicon_app_queue_hex(TuiconApp *app, char *error, size_t error_capacity) {
    uint8_t bytes[512];
    size_t byte_count = 0U, index = 0U;
    int high = -1;
    while (index < app->ui.hex_editor_length) {
        char character = app->ui.hex_editor[index++];
        int value;
        if (character == '0' && index < app->ui.hex_editor_length &&
            (app->ui.hex_editor[index] == 'x' || app->ui.hex_editor[index] == 'X') && high < 0) { index++; continue; }
        if (character == ' ' || character == '\t' || character == '\r' || character == '\n' || character == ',') continue;
        value = tuicon_app_hex_value(character);
        if (value < 0) { (void)snprintf(error, error_capacity, "Invalid HEX character: %c", character); return false; }
        if (high < 0) high = value;
        else {
            if (byte_count == sizeof(bytes)) { (void)snprintf(error, error_capacity, "HEX input exceeds %zu bytes.", sizeof(bytes)); return false; }
            bytes[byte_count++] = (uint8_t)((unsigned)high << 4U | (unsigned)value);
            high = -1;
        }
    }
    if (high >= 0) { (void)snprintf(error, error_capacity, "HEX input has an odd number of digits."); return false; }
    if (byte_count == 0U) { (void)snprintf(error, error_capacity, "No HEX bytes to send."); return false; }
    if (!tuicon_serial_queue(&app->serial, bytes, byte_count)) { (void)snprintf(error, error_capacity, "Transmit queue is full."); return false; }
    tuicon_app_log_bytes(app, "TX", bytes, byte_count);
    return true;
}

static void tuicon_app_action(TuiconApp *app, TuiconAction action) {
    char error[160];
    switch (action) {
    case ACTION_QUIT: app->should_quit = true; break;
    case ACTION_SHOW_HELP: app->ui.help_open = true; break;
    case ACTION_CLOSE_MODAL: app->ui.help_open = false; break;
    case ACTION_FOCUS_NEXT: app->ui.focus = tuicon_app_focus_step(app, 1); break;
    case ACTION_FOCUS_PREVIOUS: app->ui.focus = tuicon_app_focus_step(app, -1); break;
    case ACTION_PORT_SELECT_NEXT: if (app->ui.port_count > 0U) app->ui.selected_port = (app->ui.selected_port + 1U) % app->ui.port_count; break;
    case ACTION_PORT_SELECT_PREVIOUS: if (app->ui.port_count > 0U) app->ui.selected_port = app->ui.selected_port == 0U ? app->ui.port_count - 1U : app->ui.selected_port - 1U; break;
    case ACTION_CONNECT_TOGGLE:
        if (app->serial.fd >= 0) { tuicon_serial_close(&app->serial); tuicon_ui_set_status(&app->ui, "Disconnected."); }
        else if (app->ui.port_count == 0U) tuicon_ui_set_status(&app->ui, "No serial ports found.");
        else if (tuicon_serial_open(&app->serial, app->ui.ports[app->ui.selected_port], &app->serial.config, error, sizeof(error))) tuicon_ui_set_status(&app->ui, "Connected.");
        else tuicon_ui_set_status(&app->ui, error);
        break;
    case ACTION_SEND:
        if (app->serial.fd < 0) tuicon_ui_set_status(&app->ui, "Cannot send: no serial port connected.");
        else if (app->ui.editor_length == 0U) tuicon_ui_set_status(&app->ui, "Nothing to send.");
        else if (!tuicon_serial_queue(&app->serial, (const uint8_t *)app->ui.editor, app->ui.editor_length)) tuicon_ui_set_status(&app->ui, "Transmit queue is full.");
        else { tuicon_app_log_bytes(app, "TX", (const uint8_t *)app->ui.editor, app->ui.editor_length); app->ui.editor_length = 0U; app->ui.editor_cursor = 0U; app->ui.editor[0] = '\0'; tuicon_ui_set_status(&app->ui, "Queued for transmission."); }
        break;
    case ACTION_TERMINAL_INPUT:
        if (app->serial.fd < 0) tuicon_ui_set_status(&app->ui, "Connect a serial port before typing to terminal.");
        else if (app->ui.terminal_input_length == 0U || !tuicon_serial_queue(&app->serial, app->ui.terminal_input, app->ui.terminal_input_length)) tuicon_ui_set_status(&app->ui, "Transmit queue is full.");
        else tuicon_app_log_bytes(app, "TX", app->ui.terminal_input, app->ui.terminal_input_length);
        app->ui.terminal_input_length = 0U;
        break;
    case ACTION_TOGGLE_BATCH_SEND:
        app->ui.batch_send_open = !app->ui.batch_send_open;
        if (app->ui.batch_send_open) app->ui.hex_open = false;
        if (app->ui.batch_send_open) tuicon_ui_set_status(&app->ui, "Batch Send open: paste commands, then press Enter.");
        else tuicon_ui_set_status(&app->ui, "Batch Send closed.");
        break;
    case ACTION_TOGGLE_PORTS:
        app->ui.ports_open = !app->ui.ports_open;
        app->ui.settings_open = false;
        app->ui.settings_choice_open = false;
        app->ui.custom_baud_open = false;
        if (!app->ui.ports_open && app->ui.focus == TUICON_FOCUS_SEND) app->ui.focus = TUICON_FOCUS_PORTS;
        if (app->ui.ports_open) app->ui.focus = TUICON_FOCUS_PORTS;
        break;
    case ACTION_TOGGLE_SETTINGS:
        app->ui.settings_open = !app->ui.settings_open;
        app->ui.ports_open = false;
        app->ui.settings_choice_open = false;
        app->ui.custom_baud_open = false;
        if (app->ui.settings_open) app->ui.focus = TUICON_FOCUS_CONNECTION;
        break;
    case ACTION_REFRESH_PORTS: {
        char selected_path[TUICON_SERIAL_PATH_CAPACITY];
        size_t index;
        selected_path[0] = '\0';
        if (app->ui.selected_port < app->ui.port_count) {
            (void)snprintf(selected_path, sizeof(selected_path), "%s", app->ui.ports[app->ui.selected_port]);
        }
        app->ui.port_count = tuicon_serial_discover(app->ui.ports, TUICON_SERIAL_PORT_CAPACITY);
        app->ui.selected_port = 0U;
        for (index = 0U; index < app->ui.port_count; index++) {
            if (strcmp(selected_path, app->ui.ports[index]) == 0) { app->ui.selected_port = index; break; }
        }
        (void)snprintf(error, sizeof(error), "Port list refreshed: %zu port%s found.", app->ui.port_count,
                       app->ui.port_count == 1U ? "" : "s");
        tuicon_ui_set_status(&app->ui, error);
        break;
    }
    case ACTION_TOGGLE_HEX:
        app->ui.hex_open = !app->ui.hex_open;
        app->ui.ports_open = false;
        app->ui.settings_open = false;
        app->ui.settings_choice_open = false;
        app->ui.custom_baud_open = false;
        if (app->ui.hex_open) app->ui.batch_send_open = false;
        app->ui.scroll_offset = 0U;
        tuicon_ui_set_status(&app->ui, app->ui.hex_open ? "HEX mode: edit bytes, then press Enter to send." : "HEX mode closed.");
        break;
    case ACTION_SEND_HEX:
        if (app->serial.fd < 0) tuicon_ui_set_status(&app->ui, "Cannot send HEX: no serial port connected.");
        else if (tuicon_app_queue_hex(app, error, sizeof(error))) {
            app->ui.hex_editor_length = 0U;
            app->ui.hex_editor[0] = '\0';
            tuicon_ui_set_status(&app->ui, "HEX bytes queued for transmission.");
        } else tuicon_ui_set_status(&app->ui, error);
        break;
    case ACTION_TOGGLE_LOG_MENU:
        app->ui.log_open = !app->ui.log_open;
        app->ui.ports_open = false; app->ui.settings_open = false; app->ui.hex_open = false;
        app->ui.settings_choice_open = false;
        app->ui.custom_baud_open = false;
        break;
    case ACTION_TOGGLE_LOGGING:
        if (app->log_fd >= 0) { (void)close(app->log_fd); app->log_fd = -1; app->ui.logging_enabled = false; tuicon_ui_set_status(&app->ui, "Capture logging stopped."); }
        else if (tuicon_app_log_open(app)) { app->ui.logging_enabled = true; tuicon_ui_set_status(&app->ui, "Capture logging to tuicon-capture.log."); }
        else tuicon_ui_set_status(&app->ui, "Cannot open tuicon-capture.log.");
        break;
    case ACTION_TOGGLE_LOG_FORMAT:
        app->ui.log_raw = !app->ui.log_raw;
        tuicon_ui_set_status(&app->ui, app->ui.log_raw ? "Log format: raw marker+bytes." : "Log format: text HEX records.");
        break;
    case ACTION_SETTING_SELECT_PREVIOUS:
        app->ui.setting_index = app->ui.setting_index == 0U ? 6U : app->ui.setting_index - 1U;
        break;
    case ACTION_SETTING_SELECT_NEXT:
        app->ui.setting_index = (app->ui.setting_index + 1U) % 7U;
        break;
    case ACTION_SETTING_DECREASE: tuicon_app_apply_settings(app, -1); break;
    case ACTION_SETTING_INCREASE: tuicon_app_apply_settings(app, 1); break;
    case ACTION_OPEN_SETTING_CHOICES:
        if (app->ui.settings_choice_open) app->ui.settings_choice_open = false;
        else {
            app->ui.setting_choice = tuicon_app_current_setting_choice(app);
            app->ui.setting_choice_scroll = 0U;
            app->ui.settings_choice_open = true;
        }
        break;
    case ACTION_APPLY_SETTING_CHOICE:
        tuicon_app_apply_setting_choice(app);
        if (!app->ui.custom_baud_open) app->ui.settings_choice_open = false;
        break;
    case ACTION_OPEN_CUSTOM_BAUD:
        app->ui.custom_baud_open = !app->ui.custom_baud_open;
        if (!app->ui.custom_baud_open) tuicon_ui_set_status(&app->ui, "Custom baud entry cancelled.");
        break;
    case ACTION_APPLY_CUSTOM_BAUD:
        tuicon_app_apply_custom_baud(app);
        break;
    case ACTION_CLEAR_VIEW: tuicon_buffer_clear(&app->serial.rx); tuicon_ui_set_status(&app->ui, "Terminal view cleared."); break;
    case ACTION_SCROLL_UP:
        if (app->serial.rx.length > app->ui.scroll_offset) {
            size_t remaining = app->serial.rx.length - app->ui.scroll_offset;
            app->ui.scroll_offset += remaining < TUICON_SCROLL_STEP_BYTES ? remaining : TUICON_SCROLL_STEP_BYTES;
        }
        app->ui.follow = false;
        break;
    case ACTION_SCROLL_DOWN:
        app->ui.scroll_offset = app->ui.scroll_offset < TUICON_SCROLL_STEP_BYTES ? 0U : app->ui.scroll_offset - TUICON_SCROLL_STEP_BYTES;
        if (app->ui.scroll_offset == 0U) app->ui.follow = true;
        break;
    case ACTION_SCROLL_HOME: app->ui.scroll_offset = app->serial.rx.length; app->ui.follow = false; break;
    case ACTION_SCROLL_END: app->ui.scroll_offset = 0U; app->ui.follow = true; break;
    case ACTION_TOGGLE_FOLLOW: app->ui.follow = !app->ui.follow; break;
    case ACTION_TOGGLE_VIEW_MODE: app->ui.view_mode = (TuiconViewMode)((app->ui.view_mode + 1) % 3); break;
    case ACTION_FORCE_REDRAW: app->renderer.force_full = true; break;
    case ACTION_NONE: case ACTION_COUNT: break;
    default: break;
    }
    app->needs_redraw = true;
}

static void tuicon_app_process_input(TuiconApp *app) {
    TuiconInputEvent event;
    while (tuicon_input_next(&app->input, &event)) tuicon_app_action(app, tuicon_ui_input_action(&app->ui, &event));
}

static void tuicon_app_redraw(TuiconApp *app) {
    if (!app->needs_redraw) return;
    tuicon_ui_render(&app->ui, &app->renderer, &app->serial);
    if (tuicon_renderer_present(&app->renderer, app->terminal.output_fd)) app->needs_redraw = false;
    else app->should_quit = true;
}

int tuicon_app_run(void) {
    TuiconApp app;
    char error[160];
    memset(&app, 0, sizeof(app)); app.log_fd = -1; tuicon_input_init(&app.input); tuicon_ui_init(&app.ui); tuicon_serial_init(&app.serial);
    app.ui.port_count = tuicon_serial_discover(app.ui.ports, TUICON_SERIAL_PORT_CAPACITY);
    tuicon_terminal_install_signal_handlers();
    if (!tuicon_terminal_start(&app.terminal, STDIN_FILENO, STDOUT_FILENO, error, sizeof(error))) { (void)fprintf(stderr, "%s\n", error); tuicon_serial_destroy(&app.serial); return 1; }
    if (!tuicon_renderer_resize(&app.renderer, app.terminal.columns, app.terminal.rows)) { tuicon_terminal_restore(&app.terminal); tuicon_serial_destroy(&app.serial); (void)fprintf(stderr, "cannot allocate renderer\n"); return 1; }
    app.needs_redraw = true;
    while (!app.should_quit) {
        struct pollfd fds[2]; nfds_t count = 1U; int signals, result; uint8_t input[TUICON_INPUT_READ_CAPACITY];
        fds[0] = (struct pollfd){ .fd = app.terminal.input_fd, .events = POLLIN, .revents = 0 };
        if (app.serial.fd >= 0) { fds[1] = (struct pollfd){ .fd = app.serial.fd, .events = (short)(POLLIN | (app.serial.tx.length > 0U ? POLLOUT : 0)), .revents = 0 }; count = 2U; }
        tuicon_app_redraw(&app); result = poll(fds, count, TUICON_POLL_TIMEOUT_MS);
        if (result < 0 && errno != EINTR) { tuicon_ui_set_status(&app.ui, "poll failed; exiting."); app.should_quit = true; }
        signals = tuicon_terminal_take_signals();
        if ((signals & 2) != 0) app.should_quit = true;
        if ((signals & 1) != 0 && tuicon_terminal_refresh_size(&app.terminal)) { if (tuicon_renderer_resize(&app.renderer, app.terminal.columns, app.terminal.rows)) app.needs_redraw = true; }
        if (result > 0 && (fds[0].revents & POLLIN) != 0) { ssize_t read_count = read(app.terminal.input_fd, input, sizeof(input)); if (read_count > 0) tuicon_input_feed(&app.input, input, (size_t)read_count); }
        if (result > 0 && count == 2U && (fds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) { tuicon_serial_close(&app.serial); tuicon_ui_set_status(&app.ui, "Serial device disconnected."); app.needs_redraw = true; }
        else if (result > 0 && count == 2U && (fds[1].revents & POLLIN) != 0) {
            size_t before = app.serial.rx.length;
            if (!tuicon_serial_read_available(&app.serial, error, sizeof(error))) { tuicon_serial_close(&app.serial); tuicon_ui_set_status(&app.ui, error); }
            else if (app.serial.rx.length > before) {
                uint8_t received[4096];
                size_t accepted = app.serial.rx.length - before;
                if (accepted > sizeof(received)) accepted = sizeof(received);
                (void)tuicon_buffer_peek(&app.serial.rx, app.serial.rx.length - accepted, received, accepted);
                tuicon_app_log_bytes(&app, "RX", received, accepted);
            }
            app.needs_redraw = true;
        }
        if (result > 0 && count == 2U && (fds[1].revents & POLLOUT) != 0 && !tuicon_serial_flush(&app.serial, error, sizeof(error))) { tuicon_serial_close(&app.serial); tuicon_ui_set_status(&app.ui, error); app.needs_redraw = true; }
        tuicon_input_timeout(&app.input); tuicon_app_process_input(&app);
    }
    if (app.log_fd >= 0) (void)close(app.log_fd);
    tuicon_renderer_destroy(&app.renderer); tuicon_terminal_restore(&app.terminal); tuicon_serial_destroy(&app.serial); return 0;
}
