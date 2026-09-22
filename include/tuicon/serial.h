#ifndef TUICON_SERIAL_H
#define TUICON_SERIAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tuicon/buffer.h"

enum { TUICON_SERIAL_PATH_CAPACITY = 256, TUICON_SERIAL_PORT_CAPACITY = 64, TUICON_SERIAL_BUFFER_CAPACITY = 65536 };
typedef enum TuiconParity { TUICON_PARITY_NONE, TUICON_PARITY_EVEN, TUICON_PARITY_ODD } TuiconParity;
typedef enum TuiconFlowControl { TUICON_FLOW_NONE, TUICON_FLOW_SOFTWARE, TUICON_FLOW_HARDWARE } TuiconFlowControl;
typedef struct TuiconSerialConfig {
    unsigned baud_rate;
    unsigned data_bits;
    unsigned stop_bits;
    TuiconParity parity;
    TuiconFlowControl flow_control;
    bool dtr;
    bool rts;
} TuiconSerialConfig;
typedef struct TuiconSerial {
    int fd;
#ifdef _WIN32
    void *platform;
#endif
    char path[TUICON_SERIAL_PATH_CAPACITY];
    TuiconSerialConfig config;
    TuiconBuffer rx;
    TuiconBuffer tx;
    size_t rx_total;
    size_t tx_total;
} TuiconSerial;

typedef void (*TuiconSerialReceiveCallback)(void *context, const uint8_t *data, size_t length);

void tuicon_serial_config_default(TuiconSerialConfig *config);
bool tuicon_serial_config_valid(const TuiconSerialConfig *config);
void tuicon_serial_init(TuiconSerial *serial);
void tuicon_serial_destroy(TuiconSerial *serial);
bool tuicon_serial_open(TuiconSerial *serial, const char *path, const TuiconSerialConfig *config,
                        char *error, size_t error_capacity);
/* Applies validated settings to an already-open port without closing its descriptor. */
bool tuicon_serial_reconfigure(TuiconSerial *serial, const TuiconSerialConfig *config,
                               char *error, size_t error_capacity);
void tuicon_serial_close(TuiconSerial *serial);
bool tuicon_serial_read_available(TuiconSerial *serial, TuiconSerialReceiveCallback received, void *context,
                                  char *error, size_t error_capacity);
bool tuicon_serial_queue(TuiconSerial *serial, const uint8_t *data, size_t length);
bool tuicon_serial_flush(TuiconSerial *serial, char *error, size_t error_capacity);
size_t tuicon_serial_discover(char paths[][TUICON_SERIAL_PATH_CAPACITY], size_t capacity);

#endif
