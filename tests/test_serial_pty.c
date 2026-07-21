#include "tuicon/serial.h"

#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool test_serial_pty(void);

bool test_serial_pty(void) {
    int master; char *slave_name; TuiconSerial serial; TuiconSerialConfig config; uint8_t sent[] = { 0U, 0x1bU, 0xffU, '\r', '\n' }; uint8_t received[sizeof(sent)];
    master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK); if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0 || (slave_name = ptsname(master)) == NULL) return false;
    tuicon_serial_init(&serial); tuicon_serial_config_default(&config); if (!tuicon_serial_open(&serial, slave_name, &config, NULL, 0U)) return false;
    config.baud_rate = 9600U; config.parity = TUICON_PARITY_EVEN;
    if (!tuicon_serial_reconfigure(&serial, &config, NULL, 0U) || serial.config.baud_rate != 9600U || serial.config.parity != TUICON_PARITY_EVEN) return false;
    if (write(master, sent, sizeof(sent)) != (ssize_t)sizeof(sent)) return false;
    { struct pollfd poll_fd = { .fd = serial.fd, .events = POLLIN, .revents = 0 }; if (poll(&poll_fd, 1U, 1000) != 1 || !tuicon_serial_read_available(&serial, NULL, 0U) || serial.rx.length != sizeof(sent)) return false; }
    if (!tuicon_serial_queue(&serial, sent, sizeof(sent)) || !tuicon_serial_flush(&serial, NULL, 0U)) return false;
    { struct pollfd poll_fd = { .fd = master, .events = POLLIN, .revents = 0 }; if (poll(&poll_fd, 1U, 1000) != 1 || read(master, received, sizeof(received)) != (ssize_t)sizeof(received) || memcmp(sent, received, sizeof(sent)) != 0) return false; }
    (void)close(master);
    { struct pollfd poll_fd = { .fd = serial.fd, .events = POLLIN, .revents = 0 }; if (poll(&poll_fd, 1U, 1000) <= 0 || (poll_fd.revents & (POLLHUP | POLLERR)) == 0) return false; }
    tuicon_serial_destroy(&serial); return true;
}
