#include "tuicon/serial.h"

#include <stdbool.h>
#include <stdint.h>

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
    tuicon_serial_config_default(&config); config.flow_control = (TuiconFlowControl)99;
    if (tuicon_serial_config_valid(&config)) return false;
    {
        TuiconSerial serial;
        static const uint8_t fill[TUICON_SERIAL_BUFFER_CAPACITY] = { 0U };
        tuicon_serial_init(&serial);
        if (!tuicon_serial_queue(&serial, fill, TUICON_SERIAL_BUFFER_CAPACITY - 1U) ||
            tuicon_serial_queue(&serial, fill, 2U) || serial.tx.length != TUICON_SERIAL_BUFFER_CAPACITY - 1U) {
            tuicon_serial_destroy(&serial); return false;
        }
        tuicon_serial_destroy(&serial);
    }
    return true;
}
