#include "tuicon/poll.h"
#include "windows_internal.h"
#include <errno.h>

int tuicon_windows_poll(struct pollfd *fds, nfds_t count, int timeout) {
    ULONGLONG deadline;
    if (fds == NULL || count == 0U || timeout < 0) { errno = EINVAL; return -1; }
    deadline = GetTickCount64() + (ULONGLONG)(unsigned)timeout;
    for (;;) {
        HANDLE handles[MAXIMUM_WAIT_OBJECTS];
        DWORD handle_count = 1U;
        int ready = 0;
        size_t index;
        ULONGLONG now;
        DWORD interval, waited;
        handles[0] = GetStdHandle(STD_INPUT_HANDLE);
        for (index = 0U; index < count; index++) {
            fds[index].revents = 0;
            if (fds[index].fd < 0) continue;
            if (index == 0U) {
                if (tuicon_windows_input_ready()) fds[index].revents = POLLIN;
            } else {
                fds[index].revents = tuicon_windows_serial_events(fds[index].fd, fds[index].events);
                handle_count += (DWORD)tuicon_windows_serial_handles(
                    fds[index].fd, fds[index].events, handles + handle_count, MAXIMUM_WAIT_OBJECTS - handle_count);
            }
            if (fds[index].revents != 0) ready++;
        }
        now = GetTickCount64();
        if (ready > 0 || now >= deadline) return ready;
        /* Check idle serial queues at bounded intervals, sleeping between checks. */
        interval = (DWORD)(deadline - now);
        if (count > 1U && interval > 10U) interval = 10U;
        waited = WaitForMultipleObjects(handle_count, handles, FALSE, interval);
        if (waited == WAIT_FAILED) { tuicon_win_errno(GetLastError()); return -1; }
    }
}
