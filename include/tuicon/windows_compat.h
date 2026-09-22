#ifndef TUICON_WINDOWS_COMPAT_H
#define TUICON_WINDOWS_COMPAT_H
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
struct tuicon_win_stat {
    uint64_t st_dev, st_ino;
    int64_t st_size;
    mode_t st_mode;
    struct timespec st_mtim;
};
struct tuicon_win_dirent { char d_name[4096]; };
typedef struct TuiconWinDirectory TuiconWinDirectory;
int tuicon_win_stat(const char *path, struct tuicon_win_stat *status);
int tuicon_win_lstat(const char *path, struct tuicon_win_stat *status);
int tuicon_win_fstat(int fd, struct tuicon_win_stat *status);
int tuicon_win_open(const char *path, int flags, ...);
ssize_t tuicon_win_read(int fd, void *data, size_t length);
ssize_t tuicon_win_write(int fd, const void *data, size_t length);
char *tuicon_win_realpath(const char *path, char *resolved);
char *tuicon_win_fullpath(const char *path, char *resolved, size_t capacity);
char *tuicon_win_getcwd(char *path, size_t capacity);
int tuicon_win_mkstemp(char *path);
int tuicon_win_fchmod(int fd, mode_t mode);
int tuicon_win_rename(const char *source, const char *destination);
int tuicon_win_unlink(const char *path);
int tuicon_win_access(const char *path, int mode);
TuiconWinDirectory *tuicon_win_opendir(const char *path);
struct tuicon_win_dirent *tuicon_win_readdir(TuiconWinDirectory *directory);
int tuicon_win_closedir(TuiconWinDirectory *directory);
int tuicon_win_clock_gettime(int clock_id, struct timespec *value);
bool tuicon_win_com_name(const char *path, unsigned *number);
void tuicon_win_errno(unsigned long code);
#define O_CLOEXEC _O_NOINHERIT
#define O_NOFOLLOW 0x10000000
#define O_NONBLOCK 0x20000000
#define O_NOCTTY 0
#define S_ISLNK(mode) (((mode) & 0170000U) == 0120000U)
#define stat tuicon_win_stat
#define fstat tuicon_win_fstat
#define lstat tuicon_win_lstat
#define open tuicon_win_open
#define read tuicon_win_read
#define write tuicon_win_write
#define realpath tuicon_win_realpath
#define getcwd tuicon_win_getcwd
#define mkstemp tuicon_win_mkstemp
#define fchmod tuicon_win_fchmod
#define fsync _commit
#define pipe(fds) _pipe((fds), 65536, _O_BINARY | _O_NOINHERIT)
#define rename tuicon_win_rename
#define unlink tuicon_win_unlink
#define access tuicon_win_access
#define DIR TuiconWinDirectory
#define dirent tuicon_win_dirent
#define opendir tuicon_win_opendir
#define readdir tuicon_win_readdir
#define closedir tuicon_win_closedir
#define clock_gettime tuicon_win_clock_gettime
#endif
#endif
