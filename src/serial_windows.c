#include "tuicon/serial.h"
#include "tuicon/poll.h"
#include "windows_internal.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TUICON_WINDOWS_SERIAL_SLOTS = 64, TUICON_WINDOWS_SERIAL_ID = 10000 };
typedef struct TuiconWindowsSerial {
    HANDLE handle;
    OVERLAPPED read_op, write_op;
    uint8_t read_buffer[4096], write_buffer[4096];
    bool read_pending, write_pending, saved;
    DCB original;
    COMMTIMEOUTS original_timeouts;
} TuiconWindowsSerial;
/* The single event-loop thread owns this bounded descriptor table.
 * Entries point to allocations, so moving a workspace tab cannot invalidate I/O. */
static TuiconWindowsSerial *ports[TUICON_WINDOWS_SERIAL_SLOTS];

static TuiconWindowsSerial *tuicon_windows_port(int fd) {
    return fd >= TUICON_WINDOWS_SERIAL_ID && fd < TUICON_WINDOWS_SERIAL_ID + TUICON_WINDOWS_SERIAL_SLOTS ?
           ports[fd - TUICON_WINDOWS_SERIAL_ID] : NULL;
}
static bool tuicon_windows_serial_error(char *error, size_t capacity, const char *operation) {
    DWORD code = GetLastError();
    tuicon_win_errno(code);
    if (error != NULL && capacity > 0U) {
        (void)snprintf(error, capacity, "%s (Windows error %lu). Check port name, driver and other applications.",
                       operation, code);
    }
    return false;
}
void tuicon_serial_config_default(TuiconSerialConfig *config) {
    if (config == NULL) return;
    *config = (TuiconSerialConfig){ .baud_rate = 115200U, .data_bits = 8U, .stop_bits = 1U,
                                    .parity = TUICON_PARITY_NONE, .flow_control = TUICON_FLOW_NONE };
}
bool tuicon_serial_config_valid(const TuiconSerialConfig *config) {
    return config != NULL && config->baud_rate > 0U && config->baud_rate <= 4000000U &&
           config->data_bits >= 5U && config->data_bits <= 8U &&
           (config->stop_bits == 1U || config->stop_bits == 2U) &&
           (config->parity == TUICON_PARITY_NONE || config->parity == TUICON_PARITY_EVEN ||
            config->parity == TUICON_PARITY_ODD) &&
           (config->flow_control == TUICON_FLOW_NONE || config->flow_control == TUICON_FLOW_SOFTWARE ||
            config->flow_control == TUICON_FLOW_HARDWARE);
}
void tuicon_serial_init(TuiconSerial *serial) {
    if (serial == NULL) return;
    memset(serial, 0, sizeof(*serial));
    serial->fd = -1;
    tuicon_serial_config_default(&serial->config);
    (void)tuicon_buffer_init(&serial->rx, TUICON_SERIAL_BUFFER_CAPACITY);
    (void)tuicon_buffer_init(&serial->tx, TUICON_SERIAL_BUFFER_CAPACITY);
}
static void tuicon_windows_serial_destroy(TuiconWindowsSerial *port) {
    DWORD ignored;
    if (port == NULL) return;
    if (port->handle != INVALID_HANDLE_VALUE) {
        /* Cancellation is asynchronous: drain completion before freeing its buffers. */
        (void)CancelIoEx(port->handle, NULL);
        if (port->read_pending) (void)GetOverlappedResult(port->handle, &port->read_op, &ignored, TRUE);
        if (port->write_pending) (void)GetOverlappedResult(port->handle, &port->write_op, &ignored, TRUE);
        if (port->saved) {
            (void)SetCommState(port->handle, &port->original);
            (void)SetCommTimeouts(port->handle, &port->original_timeouts);
        }
        CloseHandle(port->handle);
    }
    if (port->read_op.hEvent != NULL) CloseHandle(port->read_op.hEvent);
    if (port->write_op.hEvent != NULL) CloseHandle(port->write_op.hEvent);
    free(port);
}
void tuicon_serial_close(TuiconSerial *serial) {
    if (serial == NULL) return;
    if (tuicon_windows_port(serial->fd) != NULL) ports[serial->fd - TUICON_WINDOWS_SERIAL_ID] = NULL;
    tuicon_windows_serial_destroy(serial->platform);
    serial->platform = NULL; serial->fd = -1; serial->path[0] = '\0';
}
void tuicon_serial_destroy(TuiconSerial *serial) {
    if (serial == NULL) return;
    tuicon_serial_close(serial);
    tuicon_buffer_destroy(&serial->rx); tuicon_buffer_destroy(&serial->tx);
}
static bool tuicon_windows_serial_apply(TuiconWindowsSerial *port, const TuiconSerialConfig *config) {
    DCB dcb = { .DCBlength = sizeof(DCB) };
    if (!GetCommState(port->handle, &dcb)) return false;
    dcb.BaudRate = config->baud_rate;
    dcb.ByteSize = (BYTE)config->data_bits;
    dcb.StopBits = config->stop_bits == 2U ? TWOSTOPBITS : ONESTOPBIT;
    dcb.Parity = config->parity == TUICON_PARITY_EVEN ? EVENPARITY :
                 config->parity == TUICON_PARITY_ODD ? ODDPARITY : NOPARITY;
    dcb.fBinary = TRUE;
    dcb.fParity = config->parity != TUICON_PARITY_NONE;
    dcb.fOutxCtsFlow = config->flow_control == TUICON_FLOW_HARDWARE;
    dcb.fOutxDsrFlow = FALSE; dcb.fDsrSensitivity = FALSE;
    dcb.fDtrControl = config->dtr ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
    dcb.fRtsControl = config->flow_control == TUICON_FLOW_HARDWARE ? RTS_CONTROL_HANDSHAKE :
                      config->rts ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;
    dcb.fOutX = config->flow_control == TUICON_FLOW_SOFTWARE;
    dcb.fInX = config->flow_control == TUICON_FLOW_SOFTWARE;
    dcb.fTXContinueOnXoff = FALSE;
    dcb.fErrorChar = FALSE; dcb.fNull = FALSE; dcb.fAbortOnError = FALSE;
    dcb.XonChar = 0x11; dcb.XoffChar = 0x13;
    dcb.XonLim = 128U; dcb.XoffLim = 128U;
    return SetCommState(port->handle, &dcb) != 0;
}
bool tuicon_serial_open(TuiconSerial *serial, const char *path, const TuiconSerialConfig *config,
                        char *error, size_t capacity) {
    unsigned number;
    int slot;
    wchar_t device[32];
    TuiconWindowsSerial *port;
    COMMTIMEOUTS timeouts = { .ReadIntervalTimeout = MAXDWORD, .WriteTotalTimeoutConstant = 1000U };
    if (serial == NULL || !tuicon_win_com_name(path, &number) || !tuicon_serial_config_valid(config)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return tuicon_windows_serial_error(error, capacity, "Invalid COM port or serial settings");
    }
    if (serial->rx.data == NULL || serial->tx.data == NULL) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return tuicon_windows_serial_error(error, capacity, "Serial buffer allocation failed");
    }
    for (slot = 0; slot < TUICON_WINDOWS_SERIAL_SLOTS && ports[slot] != NULL; slot++) {}
    if (slot == TUICON_WINDOWS_SERIAL_SLOTS) {
        SetLastError(ERROR_TOO_MANY_OPEN_FILES);
        return tuicon_windows_serial_error(error, capacity, "Too many serial ports");
    }
    port = calloc(1U, sizeof(*port));
    if (port == NULL) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return tuicon_windows_serial_error(error, capacity, "Cannot allocate serial state");
    }
    (void)swprintf(device, sizeof(device) / sizeof(device[0]), L"\\\\.\\COM%u", number);
    port->handle = CreateFileW(device, GENERIC_READ | GENERIC_WRITE, 0U, NULL, OPEN_EXISTING,
                               FILE_FLAG_OVERLAPPED, NULL);
    if (port->handle == INVALID_HANDLE_VALUE) goto failure;
    port->original.DCBlength = sizeof(DCB);
    if (!GetCommState(port->handle, &port->original) ||
        !GetCommTimeouts(port->handle, &port->original_timeouts)) goto failure;
    port->saved = true;
    port->read_op.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    port->write_op.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (port->read_op.hEvent == NULL || port->write_op.hEvent == NULL ||
        !SetupComm(port->handle, TUICON_SERIAL_BUFFER_CAPACITY, TUICON_SERIAL_BUFFER_CAPACITY) ||
        !tuicon_windows_serial_apply(port, config) || !SetCommTimeouts(port->handle, &timeouts)) goto failure;
    tuicon_serial_close(serial);
    serial->platform = port; serial->fd = TUICON_WINDOWS_SERIAL_ID + slot;
    ports[slot] = port;
    (void)snprintf(serial->path, sizeof(serial->path), "COM%u", number);
    serial->config = *config;
    tuicon_buffer_clear(&serial->rx); tuicon_buffer_clear(&serial->tx);
    serial->rx_total = 0U; serial->tx_total = 0U;
    return true;
failure:
    {
        DWORD saved = GetLastError();
        tuicon_windows_serial_destroy(port);
        SetLastError(saved);
        return tuicon_windows_serial_error(error, capacity, "Cannot open serial port");
    }
}
bool tuicon_serial_reconfigure(TuiconSerial *serial, const TuiconSerialConfig *config,
                               char *error, size_t capacity) {
    TuiconWindowsSerial *port = serial != NULL ? serial->platform : NULL;
    if (port == NULL || !tuicon_serial_config_valid(config)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return tuicon_windows_serial_error(error, capacity, "Invalid serial settings");
    }
    if (!tuicon_windows_serial_apply(port, config)) {
        DWORD saved = GetLastError();
        (void)tuicon_windows_serial_apply(port, &serial->config);
        SetLastError(saved);
        return tuicon_windows_serial_error(error, capacity, "Cannot apply serial settings");
    }
    serial->config = *config;
    return true;
}
static bool tuicon_windows_comm_status(TuiconWindowsSerial *port, COMSTAT *status) {
    DWORD errors;
    if (!ClearCommError(port->handle, &errors, status)) return false;
    if ((errors & (CE_OVERRUN | CE_RXOVER | CE_FRAME | CE_RXPARITY)) != 0U) {
        SetLastError(ERROR_IO_DEVICE); return false;
    }
    return true;
}
bool tuicon_serial_read_available(TuiconSerial *serial, TuiconSerialReceiveCallback received, void *context,
                                  char *error, size_t capacity) {
    TuiconWindowsSerial *port = serial != NULL ? serial->platform : NULL;
    size_t batch;
    if (port == NULL) return false;
    for (batch = 0U; batch < 16U; batch++) {
        DWORD count = 0U;
        if (port->read_pending) {
            if (!GetOverlappedResult(port->handle, &port->read_op, &count, FALSE)) {
                if (GetLastError() == ERROR_IO_INCOMPLETE) return true;
                return tuicon_windows_serial_error(error, capacity, "Serial read failed");
            }
            port->read_pending = false;
        } else {
            COMSTAT status;
            DWORD wanted;
            if (!tuicon_windows_comm_status(port, &status)) {
                return tuicon_windows_serial_error(error, capacity, "Serial receive error");
            }
            wanted = status.cbInQue < sizeof(port->read_buffer) ? status.cbInQue : sizeof(port->read_buffer);
            if (wanted == 0U) return true;
            ResetEvent(port->read_op.hEvent);
            if (!ReadFile(port->handle, port->read_buffer, wanted, &count, &port->read_op)) {
                if (GetLastError() == ERROR_IO_PENDING) { port->read_pending = true; return true; }
                return tuicon_windows_serial_error(error, capacity, "Serial read failed");
            }
        }
        if (count == 0U) return true;
        (void)tuicon_buffer_write(&serial->rx, port->read_buffer, (size_t)count);
        serial->rx_total += (size_t)count;
        if (received != NULL) received(context, port->read_buffer, (size_t)count);
    }
    return true;
}
bool tuicon_serial_queue(TuiconSerial *serial, const uint8_t *data, size_t length) {
    if (serial == NULL || data == NULL || serial->tx.length > serial->tx.capacity ||
        length > serial->tx.capacity - serial->tx.length) return false;
    return tuicon_buffer_write(&serial->tx, data, length) == length;
}
bool tuicon_serial_flush(TuiconSerial *serial, char *error, size_t capacity) {
    TuiconWindowsSerial *port = serial != NULL ? serial->platform : NULL;
    size_t batch;
    if (port == NULL) return false;
    for (batch = 0U; batch < 16U && serial->tx.length > 0U; batch++) {
        DWORD count = 0U;
        uint8_t consumed[4096];
        if (port->write_pending) {
            if (!GetOverlappedResult(port->handle, &port->write_op, &count, FALSE)) {
                if (GetLastError() == ERROR_IO_INCOMPLETE) return true;
                return tuicon_windows_serial_error(error, capacity, "Serial write failed");
            }
            port->write_pending = false;
        } else {
            size_t wanted = tuicon_buffer_peek(&serial->tx, 0U, port->write_buffer, sizeof(port->write_buffer));
            ResetEvent(port->write_op.hEvent);
            if (!WriteFile(port->handle, port->write_buffer, (DWORD)wanted, &count, &port->write_op)) {
                if (GetLastError() == ERROR_IO_PENDING) { port->write_pending = true; return true; }
                return tuicon_windows_serial_error(error, capacity, "Serial write failed");
            }
        }
        if (count == 0U) {
            SetLastError(ERROR_WRITE_FAULT);
            return tuicon_windows_serial_error(error, capacity, "Serial write made no progress");
        }
        (void)tuicon_buffer_read(&serial->tx, consumed, (size_t)count);
        serial->tx_total += (size_t)count;
    }
    return true;
}
short tuicon_windows_serial_events(int fd, short events) {
    TuiconWindowsSerial *port = tuicon_windows_port(fd);
    COMSTAT status;
    short ready = 0;
    if (port == NULL) return POLLNVAL;
    if (!tuicon_windows_comm_status(port, &status)) return POLLERR;
    if ((events & POLLIN) != 0 &&
        (port->read_pending ? WaitForSingleObject(port->read_op.hEvent, 0U) == WAIT_OBJECT_0 :
                             status.cbInQue > 0U)) ready |= POLLIN;
    if ((events & POLLOUT) != 0 &&
        (!port->write_pending || WaitForSingleObject(port->write_op.hEvent, 0U) == WAIT_OBJECT_0)) ready |= POLLOUT;
    return ready;
}
size_t tuicon_windows_serial_handles(int fd, short events, void **handles, size_t capacity) {
    TuiconWindowsSerial *port = tuicon_windows_port(fd);
    size_t count = 0U;
    if (port == NULL) return 0U;
    if (port->read_pending && (events & POLLIN) != 0 && count < capacity) handles[count++] = port->read_op.hEvent;
    if (port->write_pending && (events & POLLOUT) != 0 && count < capacity) handles[count++] = port->write_op.hEvent;
    return count;
}
size_t tuicon_serial_discover(char paths[][TUICON_SERIAL_PATH_CAPACITY], size_t capacity) {
    HKEY key;
    DWORD index = 0U;
    size_t count = 0U;
    if (paths == NULL || capacity == 0U ||
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM",
                       0U, KEY_READ, &key) != ERROR_SUCCESS) return 0U;
    while (count < capacity) {
        wchar_t name[512], data[256];
        DWORD name_length = 512U, bytes = sizeof(data), type;
        LSTATUS result = RegEnumValueW(key, index++, name, &name_length, NULL, &type, (BYTE *)data, &bytes);
        unsigned number;
        char *utf8;
        bool duplicate = false;
        if (result == ERROR_NO_MORE_ITEMS) break;
        if (result != ERROR_SUCCESS || type != REG_SZ || bytes < sizeof(wchar_t) || bytes > sizeof(data) ||
            data[bytes / sizeof(wchar_t) - 1U] != L'\0') continue;
        utf8 = tuicon_windows_utf8(data);
        if (utf8 == NULL) continue;
        if (tuicon_win_com_name(utf8, &number)) {
            char canonical[32];
            size_t previous;
            (void)snprintf(canonical, sizeof(canonical), "COM%u", number);
            for (previous = 0U; previous < count; previous++) {
                if (strcmp(paths[previous], canonical) == 0) duplicate = true;
            }
            if (!duplicate) {
                (void)snprintf(paths[count++], TUICON_SERIAL_PATH_CAPACITY, "%s", canonical);
            }
        }
        free(utf8);
    }
    RegCloseKey(key);
    return count;
}
