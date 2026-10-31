#ifndef TEDIT_SERIAL_H
#define TEDIT_SERIAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tedit/buffer.h"

enum { TEDIT_SERIAL_PATH_CAPACITY = 256, TEDIT_SERIAL_PORT_CAPACITY = 64, TEDIT_SERIAL_BUFFER_CAPACITY = 65536 };
typedef enum TeditParity { TEDIT_PARITY_NONE, TEDIT_PARITY_EVEN, TEDIT_PARITY_ODD } TeditParity;
typedef enum TeditFlowControl { TEDIT_FLOW_NONE, TEDIT_FLOW_SOFTWARE, TEDIT_FLOW_HARDWARE } TeditFlowControl;
typedef struct TeditSerialConfig {
    unsigned baud_rate;
    unsigned data_bits;
    unsigned stop_bits;
    TeditParity parity;
    TeditFlowControl flow_control;
    bool dtr;
    bool rts;
} TeditSerialConfig;
typedef struct TeditSerial {
    int fd;
#ifdef _WIN32
    void *platform;
#endif
    char path[TEDIT_SERIAL_PATH_CAPACITY];
    TeditSerialConfig config;
    TeditBuffer rx;
    TeditBuffer tx;
    size_t rx_total;
    size_t tx_total;
} TeditSerial;

typedef void (*TeditSerialReceiveCallback)(void *context, const uint8_t *data, size_t length);

void tedit_serial_config_default(TeditSerialConfig *config);
bool tedit_serial_config_valid(const TeditSerialConfig *config);
void tedit_serial_init(TeditSerial *serial);
void tedit_serial_destroy(TeditSerial *serial);
bool tedit_serial_open(TeditSerial *serial, const char *path, const TeditSerialConfig *config,
                        char *error, size_t error_capacity);
/* Applies validated settings to an already-open port without closing its descriptor. */
bool tedit_serial_reconfigure(TeditSerial *serial, const TeditSerialConfig *config,
                               char *error, size_t error_capacity);
void tedit_serial_close(TeditSerial *serial);
bool tedit_serial_read_available(TeditSerial *serial, TeditSerialReceiveCallback received, void *context,
                                  char *error, size_t error_capacity);
bool tedit_serial_queue(TeditSerial *serial, const uint8_t *data, size_t length);
bool tedit_serial_flush(TeditSerial *serial, char *error, size_t error_capacity);
size_t tedit_serial_discover(char paths[][TEDIT_SERIAL_PATH_CAPACITY], size_t capacity);

#endif
