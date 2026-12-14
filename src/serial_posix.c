#include "tedit/serial.h"
#include "tedit/util.h"

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#if defined(__linux__)
/* Linux termios2 enables arbitrary baud rates without an external dependency. */
struct tedit_termios2 {
    tcflag_t c_iflag, c_oflag, c_cflag, c_lflag;
    cc_t c_line;
    cc_t c_cc[19];
    speed_t c_ispeed, c_ospeed;
};
#define TEDIT_TCGETS2 _IOR('T', 0x2A, struct tedit_termios2)
#define TEDIT_TCSETS2 _IOW('T', 0x2B, struct tedit_termios2)
#define TEDIT_CBAUD 0010017U
#define TEDIT_BOTHER 0010000U
#endif

static bool tedit_serial_speed(unsigned baud, speed_t *speed) {
    switch (baud) {
    case 50U: *speed = B50; return true;
    case 75U: *speed = B75; return true;
    case 110U: *speed = B110; return true;
    case 134U: *speed = B134; return true;
    case 150U: *speed = B150; return true;
    case 200U: *speed = B200; return true;
    case 300U: *speed = B300; return true;
    case 600U: *speed = B600; return true;
    case 1200U: *speed = B1200; return true;
    case 1800U: *speed = B1800; return true;
    case 2400U: *speed = B2400; return true;
    case 4800U: *speed = B4800; return true;
    case 9600U: *speed = B9600; return true;
    case 19200U: *speed = B19200; return true;
    case 38400U: *speed = B38400; return true;
    case 57600U: *speed = B57600; return true;
    case 115200U: *speed = B115200; return true;
#ifdef B230400
    case 230400U: *speed = B230400; return true;
#endif
#ifdef B460800
    case 460800U: *speed = B460800; return true;
#endif
#ifdef B921600
    case 921600U: *speed = B921600; return true;
#endif
    default: return false;
    }
}

static bool tedit_serial_baud_valid(unsigned baud) {
    speed_t speed;
    if (tedit_serial_speed(baud, &speed)) return true;
#if defined(__linux__)
    return baud > 0U && baud <= 4000000U;
#else
    return false;
#endif
}

void tedit_serial_config_default(TeditSerialConfig *config) {
    if (config == NULL) return;
    config->baud_rate = 115200U; config->data_bits = 8U; config->stop_bits = 1U;
    config->parity = TEDIT_PARITY_NONE; config->flow_control = TEDIT_FLOW_NONE; config->dtr = false; config->rts = false;
}

bool tedit_serial_config_valid(const TeditSerialConfig *config) {
    return config != NULL && tedit_serial_baud_valid(config->baud_rate) && config->data_bits >= 5U && config->data_bits <= 8U &&
           (config->stop_bits == 1U || config->stop_bits == 2U) && config->parity <= TEDIT_PARITY_ODD && config->flow_control <= TEDIT_FLOW_HARDWARE;
}

void tedit_serial_init(TeditSerial *serial) {
    if (serial == NULL) return;
    memset(serial, 0, sizeof(*serial));
    serial->fd = -1;
    tedit_serial_config_default(&serial->config);
    (void)tedit_buffer_init(&serial->rx, TEDIT_SERIAL_BUFFER_CAPACITY); (void)tedit_buffer_init(&serial->tx, TEDIT_SERIAL_BUFFER_CAPACITY);
}

void tedit_serial_close(TeditSerial *serial) { if (serial != NULL && serial->fd >= 0) { (void)close(serial->fd); serial->fd = -1; serial->path[0] = '\0'; } }
void tedit_serial_destroy(TeditSerial *serial) {
    if (serial == NULL) return;
    /* Discard output stalled by flow control: otherwise close() can block
     * for the driver's closing_wait (up to 30 s) while TEDIT shuts down. */
    if (serial->fd >= 0) (void)tcflush(serial->fd, TCOFLUSH);
    tedit_serial_close(serial); tedit_buffer_destroy(&serial->rx); tedit_buffer_destroy(&serial->tx);
}

static bool tedit_serial_apply(int fd, const TeditSerialConfig *config) {
    struct termios termios_state; speed_t speed; tcflag_t data_flag;
    if (!tedit_serial_config_valid(config) || tcgetattr(fd, &termios_state) != 0) return false;
    termios_state.c_iflag = config->flow_control == TEDIT_FLOW_SOFTWARE ? (tcflag_t)(IXON | IXOFF) : 0;
    termios_state.c_oflag = 0; termios_state.c_lflag = 0; termios_state.c_cflag &= (tcflag_t)~(CSIZE | PARENB | PARODD | CSTOPB);
#ifdef CRTSCTS
    termios_state.c_cflag &= (tcflag_t)~CRTSCTS;
#endif
    data_flag = config->data_bits == 5U ? CS5 : config->data_bits == 6U ? CS6 : config->data_bits == 7U ? CS7 : CS8;
    termios_state.c_cflag |= (tcflag_t)(CLOCAL | CREAD | data_flag);
    if (config->stop_bits == 2U) termios_state.c_cflag |= CSTOPB;
    if (config->parity != TEDIT_PARITY_NONE) { termios_state.c_cflag |= PARENB; if (config->parity == TEDIT_PARITY_ODD) termios_state.c_cflag |= PARODD; }
#ifdef CRTSCTS
    if (config->flow_control == TEDIT_FLOW_HARDWARE) termios_state.c_cflag |= CRTSCTS;
#else
    if (config->flow_control == TEDIT_FLOW_HARDWARE) { errno = ENOTSUP; return false; }
#endif
    termios_state.c_cc[VMIN] = 0; termios_state.c_cc[VTIME] = 0;
    if (tedit_serial_speed(config->baud_rate, &speed)) {
        return cfsetispeed(&termios_state, speed) == 0 && cfsetospeed(&termios_state, speed) == 0 && tcsetattr(fd, TCSANOW, &termios_state) == 0;
    }
#if defined(__linux__)
    {
        struct tedit_termios2 termios2_state;
        if (ioctl(fd, TEDIT_TCGETS2, &termios2_state) != 0) return false;
        termios2_state.c_iflag = termios_state.c_iflag;
        termios2_state.c_oflag = termios_state.c_oflag;
        termios2_state.c_lflag = termios_state.c_lflag;
        termios2_state.c_cflag = (termios_state.c_cflag & (tcflag_t)~TEDIT_CBAUD) | (tcflag_t)TEDIT_BOTHER;
        memcpy(termios2_state.c_cc, termios_state.c_cc, sizeof(termios2_state.c_cc));
        termios2_state.c_ispeed = (speed_t)config->baud_rate;
        termios2_state.c_ospeed = (speed_t)config->baud_rate;
        return ioctl(fd, TEDIT_TCSETS2, &termios2_state) == 0;
    }
#else
    errno = ENOTSUP;
    return false;
#endif
}

/* Ports without modem-control lines (pseudo-terminals, some adapters) have
 * nothing to deassert, so only an explicit request to assert is an error. */
static bool tedit_serial_modem_lines_absent(const TeditSerialConfig *config) {
    return !config->dtr && !config->rts &&
           (errno == ENOTTY || errno == EINVAL || errno == ENOTSUP || errno == EOPNOTSUPP);
}

/* Always applied: Linux asserts DTR/RTS on open(), so the configured
 * (default: deasserted) state must be written explicitly every time. */
static bool tedit_serial_apply_modem_lines(int fd, const TeditSerialConfig *config) {
#if defined(TIOCMGET) && defined(TIOCMSET) && defined(TIOCM_DTR) && defined(TIOCM_RTS)
    int modem_bits;
    if (ioctl(fd, TIOCMGET, &modem_bits) != 0) return tedit_serial_modem_lines_absent(config);
    if (config->dtr) modem_bits |= TIOCM_DTR;
    else modem_bits &= ~TIOCM_DTR;
    if (config->rts) modem_bits |= TIOCM_RTS;
    else modem_bits &= ~TIOCM_RTS;
    return ioctl(fd, TIOCMSET, &modem_bits) == 0 || tedit_serial_modem_lines_absent(config);
#else
    (void)fd;
    errno = ENOTSUP;
    return tedit_serial_modem_lines_absent(config);
#endif
}

bool tedit_serial_open(TeditSerial *serial, const char *path, const TeditSerialConfig *config, char *error, size_t error_capacity) {
    int fd;
    if (serial == NULL || path == NULL || config == NULL || strlen(path) >= TEDIT_SERIAL_PATH_CAPACITY || !tedit_serial_config_valid(config)) { errno = EINVAL; goto failure; }
    fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0 || !tedit_serial_apply(fd, config) ||
        !tedit_serial_apply_modem_lines(fd, config)) {
        int saved = errno; if (fd >= 0) (void)close(fd); errno = saved; goto failure;
    }
    tedit_serial_close(serial);
    tedit_buffer_clear(&serial->rx);
    tedit_buffer_clear(&serial->tx);
    serial->rx_total = 0U;
    serial->tx_total = 0U;
    serial->fd = fd;
    memcpy(serial->path, path, strlen(path) + 1U);
    serial->config = *config;
    return true;
failure:
    if (error != NULL && error_capacity > 0U) tedit_error_message(error, error_capacity, "cannot open serial port", errno);
    return false;
}

bool tedit_serial_reconfigure(TeditSerial *serial, const TeditSerialConfig *config,
                               char *error, size_t error_capacity) {
    if (serial == NULL || serial->fd < 0 || config == NULL || !tedit_serial_config_valid(config)) {
        errno = EINVAL;
        goto failure;
    }
    if (!tedit_serial_apply(serial->fd, config)) goto failure;
    if (!tedit_serial_apply_modem_lines(serial->fd, config)) goto failure;
    serial->config = *config;
    return true;
failure:
    if (error != NULL && error_capacity > 0U) {
        tedit_error_message(error, error_capacity, "cannot apply serial settings", errno);
    }
    return false;
}

bool tedit_serial_read_available(TeditSerial *serial, TeditSerialReceiveCallback received, void *context,
                                  char *error, size_t error_capacity) {
    uint8_t data[4096];
    if (serial == NULL || serial->fd < 0) return false;
    for (;;) { ssize_t count = read(serial->fd, data, sizeof(data)); if (count > 0) {
            (void)tedit_buffer_write(&serial->rx, data, (size_t)count);
            serial->rx_total += (size_t)count;
            if (received != NULL) received(context, data, (size_t)count);
            continue;
        }
        /* With VMIN=0 a POSIX tty may report an empty non-blocking read as zero. Poll HUP/ERR handles removal. */
        if (count == 0) return true;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return true;
        if (error != NULL && error_capacity > 0U) tedit_error_message(error, error_capacity, "serial read failed", errno);
        return false;
    }
}

bool tedit_serial_queue(TeditSerial *serial, const uint8_t *data, size_t length) {
    if (serial == NULL || data == NULL || serial->tx.length > serial->tx.capacity ||
        length > serial->tx.capacity - serial->tx.length) return false;
    return tedit_buffer_write(&serial->tx, data, length) == length;
}
bool tedit_serial_flush(TeditSerial *serial, char *error, size_t error_capacity) {
    uint8_t data[4096];
    if (serial == NULL || serial->fd < 0) return false;
    while (serial->tx.length > 0U) { size_t wanted = serial->tx.length < sizeof(data) ? serial->tx.length : sizeof(data); (void)tedit_buffer_peek(&serial->tx, 0U, data, wanted); ssize_t count = write(serial->fd, data, wanted);
        if (count > 0) { uint8_t consumed[4096]; (void)tedit_buffer_read(&serial->tx, consumed, (size_t)count); serial->tx_total += (size_t)count; continue; }
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
        if (error != NULL && error_capacity > 0U) tedit_error_message(error, error_capacity, "serial write failed", errno);
        return false;
    }
    return true;
}

size_t tedit_serial_discover(char paths[][TEDIT_SERIAL_PATH_CAPACITY], size_t capacity) {
    static const char *const patterns[] = { "/dev/ttyUSB*", "/dev/ttyACM*", "/dev/ttyS*" };
    size_t result = 0U, pattern_index;
    for (pattern_index = 0U; pattern_index < sizeof(patterns) / sizeof(patterns[0]); pattern_index++) {
        glob_t matches; size_t index;
        memset(&matches, 0, sizeof(matches));
        if (glob(patterns[pattern_index], 0, NULL, &matches) == 0) {
            for (index = 0U; index < matches.gl_pathc && result < capacity; index++) {
                size_t length = strlen(matches.gl_pathv[index]);
                if (length < TEDIT_SERIAL_PATH_CAPACITY) { memcpy(paths[result], matches.gl_pathv[index], length + 1U); result++; }
            }
        }
        globfree(&matches);
    }
    return result;
}
