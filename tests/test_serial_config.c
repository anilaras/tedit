#include "tedit/serial.h"

#include <stdbool.h>
#include <stdint.h>

bool test_serial_config(void);

bool test_serial_config(void) {
    TeditSerialConfig config; tedit_serial_config_default(&config);
    if (!tedit_serial_config_valid(&config)) return false;
    config.baud_rate = 12345U;
#if defined(__linux__)
    if (!tedit_serial_config_valid(&config)) return false;
#else
    if (tedit_serial_config_valid(&config)) return false;
#endif
    config.baud_rate = 4000001U; if (tedit_serial_config_valid(&config)) return false;
    tedit_serial_config_default(&config); config.data_bits = 4U; if (tedit_serial_config_valid(&config)) return false;
    tedit_serial_config_default(&config); config.stop_bits = 3U; if (tedit_serial_config_valid(&config)) return false;
    tedit_serial_config_default(&config); config.parity = (TeditParity)99; if (tedit_serial_config_valid(&config)) return false;
    tedit_serial_config_default(&config); config.flow_control = (TeditFlowControl)99;
    if (tedit_serial_config_valid(&config)) return false;
    {
        TeditSerial serial;
        static const uint8_t fill[TEDIT_SERIAL_BUFFER_CAPACITY] = { 0U };
        tedit_serial_init(&serial);
        if (!tedit_serial_queue(&serial, fill, TEDIT_SERIAL_BUFFER_CAPACITY - 1U) ||
            tedit_serial_queue(&serial, fill, 2U) || serial.tx.length != TEDIT_SERIAL_BUFFER_CAPACITY - 1U) {
            tedit_serial_destroy(&serial); return false;
        }
        tedit_serial_destroy(&serial);
    }
    return true;
}
