#include <errno.h>
#include "tuicon/serial.h"

#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool test_serial_pty(void);

typedef struct TestReceive {
    uint8_t data[32];
    size_t length;
} TestReceive;

static void test_serial_pty_receive(void *context, const uint8_t *data, size_t length) {
    TestReceive *received = context;
    if (received == NULL || data == NULL || length > sizeof(received->data) - received->length) return;
    memcpy(received->data + received->length, data, length);
    received->length += length;
}

static bool test_serial_pty_open(int *master, char path[TUICON_SERIAL_PATH_CAPACITY]) {
    char *slave_name;
    *master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (*master < 0 || grantpt(*master) != 0 || unlockpt(*master) != 0 || (slave_name = ptsname(*master)) == NULL) return false;
    return snprintf(path, TUICON_SERIAL_PATH_CAPACITY, "%s", slave_name) > 0;
}

bool test_serial_pty(void) {
    int first_master = -1, second_master = -1;
    char first_path[TUICON_SERIAL_PATH_CAPACITY], second_path[TUICON_SERIAL_PATH_CAPACITY];
    TuiconSerial first, second;
    TuiconSerialConfig first_config, second_config;
    uint8_t first_bytes[] = { 0U, 0x1bU, 0xffU, '\r', '\n' };
    uint8_t second_bytes[] = { 't', 'w', 'o' };
    uint8_t received[sizeof(first_bytes)];
    TestReceive first_received = { 0 };
    struct pollfd serial_fds[2];
    bool ok = false;
    memset(&first, 0, sizeof(first)); memset(&second, 0, sizeof(second));
    if (!test_serial_pty_open(&first_master, first_path) || !test_serial_pty_open(&second_master, second_path)) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; }
    tuicon_serial_init(&first); tuicon_serial_init(&second);
    tuicon_serial_config_default(&first_config); tuicon_serial_config_default(&second_config);
    second_config.baud_rate = 9600U; second_config.parity = TUICON_PARITY_EVEN;
    if (!tuicon_serial_open(&first, first_path, &first_config, NULL, 0U) || !tuicon_serial_open(&second, second_path, &second_config, NULL, 0U)) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; }
    if (tuicon_buffer_write(&first.rx, first_bytes, sizeof(first_bytes)) != sizeof(first_bytes) ||
        !tuicon_serial_queue(&first, first_bytes, sizeof(first_bytes)) ||
        !tuicon_serial_open(&first, first_path, &first_config, NULL, 0U) || first.rx.length != 0U ||
        first.tx.length != 0U || first.rx_total != 0U || first.tx_total != 0U) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; }
    if (second.config.baud_rate != 9600U || second.config.parity != TUICON_PARITY_EVEN) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; }
    if (write(first_master, first_bytes, sizeof(first_bytes)) != (ssize_t)sizeof(first_bytes) || write(second_master, second_bytes, sizeof(second_bytes)) != (ssize_t)sizeof(second_bytes)) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; }
    serial_fds[0] = (struct pollfd){ .fd = first.fd, .events = POLLIN, .revents = 0 };
    serial_fds[1] = (struct pollfd){ .fd = second.fd, .events = POLLIN, .revents = 0 };
    if (poll(serial_fds, 2U, 1000) != 2 || !tuicon_serial_read_available(&first, test_serial_pty_receive, &first_received, NULL, 0U) || !tuicon_serial_read_available(&second, NULL, NULL, NULL, 0U)) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; }
    if (first.rx.length != sizeof(first_bytes) || second.rx.length != sizeof(second_bytes)) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; }
    if (first_received.length != sizeof(first_bytes) || memcmp(first_received.data, first_bytes, sizeof(first_bytes)) != 0) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; }
    if (!tuicon_serial_queue(&first, first_bytes, sizeof(first_bytes)) || !tuicon_serial_queue(&second, second_bytes, sizeof(second_bytes)) || !tuicon_serial_flush(&first, NULL, 0U) || !tuicon_serial_flush(&second, NULL, 0U)) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; }
    { struct pollfd master_fd = { .fd = first_master, .events = POLLIN, .revents = 0 };
      if (poll(&master_fd, 1U, 1000) != 1 || read(first_master, received, sizeof(received)) != (ssize_t)sizeof(first_bytes) || memcmp(first_bytes, received, sizeof(first_bytes)) != 0) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; } }
    (void)close(first_master); first_master = -1;
    { struct pollfd serial_fd = { .fd = first.fd, .events = POLLIN, .revents = 0 };
      if (poll(&serial_fd, 1U, 1000) <= 0 || (serial_fd.revents & (POLLHUP | POLLERR)) == 0) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; } }
    if (write(second_master, second_bytes, sizeof(second_bytes)) != (ssize_t)sizeof(second_bytes)) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; }
    { struct pollfd serial_fd = { .fd = second.fd, .events = POLLIN, .revents = 0 };
      if (poll(&serial_fd, 1U, 1000) != 1 || !tuicon_serial_read_available(&second, NULL, NULL, NULL, 0U)) { fprintf(stderr, "PTY failure line %d errno=%d\n", __LINE__, errno); goto cleanup; } }
    ok = true;
cleanup:
    if (first_master >= 0) (void)close(first_master);
    if (second_master >= 0) (void)close(second_master);
    tuicon_serial_destroy(&first); tuicon_serial_destroy(&second);
    return ok;
}
