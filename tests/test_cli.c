#include "tuicon/app.h"

#include <stdbool.h>
#include <string.h>

bool test_cli(void);

bool test_cli(void) {
    TuiconAppOptions options;
    char error[TUICON_APP_ERROR_CAPACITY];
    const char *const valid[] = { "tuicon", "--device", "/dev/ttyUSB0", "--baud", "230400", "--data-bits", "7",
                                  "--stop-bits", "2", "--parity", "even", "--flow", "hardware", "--dtr", "on",
                                  "--rts", "off", "--cursor", "underline",
                                  "--osc52", "on" };
    const char *const positional[] = { "tuicon", "/dev/ttyACM0", "-b", "9600" };
    const char *const editor[] = { "tuicon", "--file", "source.c", "--text", "hello",
                                   "--encoding", "WINDOWS-1254", "--syntax-definition", "c.syntax",
                                   "--syntax-plugin", "native.so" };
    const char *const automatic[] = { "tuicon", "hello", "world", "new-file.txt" };
    const char *const invalid[] = { "tuicon", "--parity", "mark" };
    if (!tuicon_app_parse_options((int)(sizeof(valid) / sizeof(valid[0])), valid, &options, error, sizeof(error)) ||
        !options.connect_on_start || strcmp(options.device, "/dev/ttyUSB0") != 0 || options.serial_config.baud_rate != 230400U ||
        options.serial_config.data_bits != 7U || options.serial_config.stop_bits != 2U ||
        options.serial_config.parity != TUICON_PARITY_EVEN || options.serial_config.flow_control != TUICON_FLOW_HARDWARE ||
        !options.serial_config.dtr || options.serial_config.rts ||
        options.cursor_style != TUICON_CURSOR_UNDERLINE ||
        !options.osc52_enabled) return false;
    if (!tuicon_app_parse_options((int)(sizeof(positional) / sizeof(positional[0])), positional, &options, error, sizeof(error)) ||
        !options.connect_on_start || strcmp(options.device, "/dev/ttyACM0") != 0 || options.serial_config.baud_rate != 9600U ||
        options.startup_count != 1U || options.startup[0].kind != TUICON_STARTUP_DEVICE) return false;
    if (!tuicon_app_parse_options((int)(sizeof(editor) / sizeof(editor[0])), editor, &options, error, sizeof(error)) ||
        options.startup_count != 2U || options.startup[0].kind != TUICON_STARTUP_FILE ||
        options.startup[1].kind != TUICON_STARTUP_TEXT || strcmp(options.encoding, "WINDOWS-1254") != 0 ||
        options.syntax_definition_count != 1U || options.syntax_plugin_count != 1U) return false;
    if (!tuicon_app_parse_options((int)(sizeof(automatic) / sizeof(automatic[0])), automatic, &options, error, sizeof(error)) ||
        options.startup_count != 2U || options.startup[0].kind != TUICON_STARTUP_FILE ||
        options.startup[1].kind != TUICON_STARTUP_TEXT || strcmp(options.startup[1].value, "hello world") != 0) return false;
    if (tuicon_app_parse_options((int)(sizeof(invalid) / sizeof(invalid[0])), invalid, &options, error, sizeof(error))) return false;
    return true;
}
