#include "tuicon/app.h"

#include <stdbool.h>
#include <string.h>

bool test_cli(void);

bool test_cli(void) {
    TuiconAppOptions options;
    char error[TUICON_APP_ERROR_CAPACITY];
    const char *const valid[] = { "tuicon", "--device", "/dev/ttyUSB0", "--baud", "230400", "--data-bits", "7",
                                  "--stop-bits", "2", "--parity", "even", "--flow", "hardware", "--dtr", "on",
                                  "--rts", "off", "--cursor", "underline" };
    const char *const positional[] = { "tuicon", "/dev/ttyACM0", "-b", "9600" };
    const char *const invalid[] = { "tuicon", "--parity", "mark" };
    if (!tuicon_app_parse_options((int)(sizeof(valid) / sizeof(valid[0])), valid, &options, error, sizeof(error)) ||
        !options.connect_on_start || strcmp(options.device, "/dev/ttyUSB0") != 0 || options.serial_config.baud_rate != 230400U ||
        options.serial_config.data_bits != 7U || options.serial_config.stop_bits != 2U ||
        options.serial_config.parity != TUICON_PARITY_EVEN || options.serial_config.flow_control != TUICON_FLOW_HARDWARE ||
        !options.serial_config.dtr || options.serial_config.rts || options.cursor_style != TUICON_CURSOR_UNDERLINE) return false;
    if (!tuicon_app_parse_options((int)(sizeof(positional) / sizeof(positional[0])), positional, &options, error, sizeof(error)) ||
        !options.connect_on_start || strcmp(options.device, "/dev/ttyACM0") != 0 || options.serial_config.baud_rate != 9600U) return false;
    if (tuicon_app_parse_options((int)(sizeof(invalid) / sizeof(invalid[0])), invalid, &options, error, sizeof(error))) return false;
    return true;
}
