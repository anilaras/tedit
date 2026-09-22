#ifndef TUICON_POLL_H
#define TUICON_POLL_H
#ifdef _WIN32
#include <stddef.h>
typedef size_t nfds_t;
struct pollfd { int fd; short events; short revents; };
enum { POLLIN = 1, POLLOUT = 4, POLLERR = 8, POLLHUP = 16, POLLNVAL = 32 };
int tuicon_windows_poll(struct pollfd *fds, nfds_t count, int timeout);
#define poll tuicon_windows_poll
#else
#include <poll.h>
#endif
#endif
