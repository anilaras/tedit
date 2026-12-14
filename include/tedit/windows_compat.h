#ifndef TEDIT_WINDOWS_COMPAT_H
#define TEDIT_WINDOWS_COMPAT_H
/* Build-only adapter for the small POSIX file API used by shared modules.
 * Paths are UTF-8; handles are non-inheritable; file streams are binary. */
#ifdef _WIN32
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <io.h>
#include <dirent.h>
struct tedit_win_stat {
    uint64_t st_dev, st_ino;
    int64_t st_size;
    mode_t st_mode;
    struct timespec st_mtim;
};
struct tedit_win_dirent { char d_name[4096]; };
typedef struct TeditWinDirectory TeditWinDirectory;
int tedit_win_stat(const char *path, struct tedit_win_stat *status);
int tedit_win_lstat(const char *path, struct tedit_win_stat *status);
int tedit_win_fstat(int fd, struct tedit_win_stat *status);
int tedit_win_open(const char *path, int flags, ...);
ssize_t tedit_win_read(int fd, void *data, size_t length);
ssize_t tedit_win_write(int fd, const void *data, size_t length);
char *tedit_win_realpath(const char *path, char *resolved);
char *tedit_win_fullpath(const char *path, char *resolved, size_t capacity);
char *tedit_win_getcwd(char *path, size_t capacity);
int tedit_win_mkstemp(char *path);
int tedit_win_fchmod(int fd, mode_t mode);
int tedit_win_rename(const char *source, const char *destination);
int tedit_win_unlink(const char *path);
int tedit_win_access(const char *path, int mode);
TeditWinDirectory *tedit_win_opendir(const char *path);
struct tedit_win_dirent *tedit_win_readdir(TeditWinDirectory *directory);
int tedit_win_closedir(TeditWinDirectory *directory);
int tedit_win_clock_gettime(int clock_id, struct timespec *value);
bool tedit_win_com_name(const char *path, unsigned *number);
void tedit_win_errno(unsigned long code);
/* As on POSIX, rename() replaces and unlink() removes a read-only (mode without 0200) file
 * in a writable directory; rename() keeps the destination's DACL, hidden/system attributes,
 * creation time and alternate data streams. Paths longer than MAX_PATH are accepted.
 * access(W_OK) reports effective write access (attributes, ACLs, read-only volumes). */
/* Maps a console control event to tedit_terminal_take_signals() bits (0 if unhandled). */
int tedit_win_console_control_flags(unsigned long event);
struct _DCB;
struct TeditSerialConfig;
/* Fills the line, flow-control and DTR/RTS fields of a DCB from a validated configuration. */
void tedit_win_serial_dcb(const struct TeditSerialConfig *config, struct _DCB *dcb);
#define O_CLOEXEC _O_NOINHERIT
#define O_NOFOLLOW 0x10000000
#define O_NONBLOCK 0x20000000
#define O_NOCTTY 0
#define S_ISLNK(mode) (((mode) & 0170000U) == 0120000U)
#define stat tedit_win_stat
#define fstat tedit_win_fstat
#define lstat tedit_win_lstat
#define open tedit_win_open
#define read tedit_win_read
#define write tedit_win_write
#define realpath tedit_win_realpath
#define getcwd tedit_win_getcwd
#define mkstemp tedit_win_mkstemp
#define fchmod tedit_win_fchmod
#define fsync _commit
#define pipe(fds) _pipe((fds), 65536, _O_BINARY | _O_NOINHERIT)
#define rename tedit_win_rename
#define unlink tedit_win_unlink
#define access tedit_win_access
#define DIR TeditWinDirectory
#define dirent tedit_win_dirent
#define opendir tedit_win_opendir
#define readdir tedit_win_readdir
#define closedir tedit_win_closedir
#define clock_gettime tedit_win_clock_gettime
#endif
#endif
