#include "tuicon/serial.h"

#include <stdbool.h>

bool test_serial_config(void);

bool test_serial_config(void) {
    TuiconSerialConfig config; tuicon_serial_config_default(&config);
    if (!tuicon_serial_config_valid(&config)) return false;
    config.baud_rate = 12345U;
#if defined(__linux__)
    if (!tuicon_serial_config_valid(&config)) return false;
#else
    if (tuicon_serial_config_valid(&config)) return false;
#endif
    config.baud_rate = 4000001U; if (tuicon_serial_config_valid(&config)) return false;
    tuicon_serial_config_default(&config); config.data_bits = 4U; if (tuicon_serial_config_valid(&config)) return false;
    tuicon_serial_config_default(&config); config.stop_bits = 3U; if (tuicon_serial_config_valid(&config)) return false;
    tuicon_serial_config_default(&config); config.parity = (TuiconParity)99; if (tuicon_serial_config_valid(&config)) return false;
    tuicon_serial_config_default(&config); config.flow_control = (TuiconFlowControl)99; return !tuicon_serial_config_valid(&config);
}
