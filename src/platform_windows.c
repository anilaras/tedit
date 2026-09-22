#include "tuicon/windows_compat.h"
#include "windows_internal.h"
#include <bcrypt.h>
#include <aclapi.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <string.h>

void tuicon_win_errno(unsigned long code) {
    switch (code) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: errno = ENOENT; break;
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: errno = EACCES; break;
    case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: errno = EEXIST; break;
    case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: errno = ENOMEM; break;
    case ERROR_INVALID_PARAMETER: case ERROR_INVALID_NAME: errno = EINVAL; break;
    case ERROR_FILENAME_EXCED_RANGE: errno = ENAMETOOLONG; break;
    case ERROR_DISK_FULL: errno = ENOSPC; break;
    default: errno = EIO; break;
    }
}

wchar_t *tuicon_windows_wide(const char *text) {
    int count;
    wchar_t *wide;
    if (text == NULL) { errno = EINVAL; return NULL; }
    count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (count == 0) { errno = EILSEQ; return NULL; }
    wide = malloc((size_t)count * sizeof(*wide));
    if (wide == NULL) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, count) == 0) {
        free(wide); errno = EILSEQ; return NULL;
    }
    return wide;
}

char *tuicon_windows_utf8(const wchar_t *text) {
    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, NULL, 0, NULL, NULL);
    char *utf8;
    if (count == 0) { errno = EILSEQ; return NULL; }
    utf8 = malloc((size_t)count);
    if (utf8 == NULL) return NULL;
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, utf8, count, NULL, NULL) == 0) {
        free(utf8); errno = EILSEQ; return NULL;
    }
    return utf8;
}

static char *tuicon_windows_path_result(const wchar_t *wide, char *output, size_t capacity) {
    char *utf8 = tuicon_windows_utf8(wide);
    size_t index, length;
    if (utf8 == NULL) return NULL;
    length = strlen(utf8);
    for (index = 0U; index < length; index++) if (utf8[index] == '\\') utf8[index] = '/';
    if (length >= capacity) { free(utf8); errno = ENAMETOOLONG; return NULL; }
    if (output == NULL) return utf8;
    memcpy(output, utf8, length + 1U);
    free(utf8);
    return output;
}

char *tuicon_win_fullpath(const char *path, char *resolved, size_t capacity) {
    wchar_t *wide = tuicon_windows_wide(path);
    wchar_t absolute[4096];
    DWORD count;
    if (wide == NULL) return NULL;
    count = GetFullPathNameW(wide, 4096U, absolute, NULL);
    free(wide);
    if (count == 0U || count >= 4096U) { errno = ENAMETOOLONG; return NULL; }
    return tuicon_windows_path_result(absolute, resolved, capacity);
}

char *tuicon_win_getcwd(char *path, size_t capacity) {
    wchar_t current[4096];
    DWORD count = GetCurrentDirectoryW(4096U, current);
    if (count == 0U || count >= 4096U) { errno = ENAMETOOLONG; return NULL; }
    return tuicon_windows_path_result(current, path, capacity);
}

char *tuicon_win_realpath(const char *path, char *resolved) {
    wchar_t *wide = tuicon_windows_wide(path), canonical[4096];
    const wchar_t *result;
    HANDLE handle;
    DWORD count, saved;
    if (wide == NULL) return NULL;
    handle = CreateFileW(wide, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(wide);
    if (handle == INVALID_HANDLE_VALUE) { tuicon_win_errno(GetLastError()); return NULL; }
    count = GetFinalPathNameByHandleW(handle, canonical, 4096U, FILE_NAME_NORMALIZED);
    saved = GetLastError();
    CloseHandle(handle);
    if (count == 0U || count >= 4096U) { tuicon_win_errno(saved); return NULL; }
    result = canonical;
    if (wcsncmp(canonical, L"\\\\?\\UNC\\", 8U) == 0) {
        canonical[6] = L'\\'; result = canonical + 6;
    } else if (wcsncmp(canonical, L"\\\\?\\", 4U) == 0) {
        result = canonical + 4;
    }
    return tuicon_windows_path_result(result, resolved, 4096U);
}

static int tuicon_windows_stat_handle(HANDLE handle, struct tuicon_win_stat *status, bool link) {
    BY_HANDLE_FILE_INFORMATION info;
    uint64_t ticks;
    if (status == NULL || !GetFileInformationByHandle(handle, &info)) {
        tuicon_win_errno(GetLastError()); return -1;
    }
    memset(status, 0, sizeof(*status));
    status->st_dev = info.dwVolumeSerialNumber;
    status->st_ino = ((uint64_t)info.nFileIndexHigh << 32U) | info.nFileIndexLow;
    status->st_size = (int64_t)(((uint64_t)info.nFileSizeHigh << 32U) | info.nFileSizeLow);
    status->st_mode = (mode_t)((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0U ? S_IFDIR : S_IFREG);
    if (link && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U) status->st_mode = 0120000U;
    status->st_mode |= (mode_t)((info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0U ? 0400 : 0600);
    ticks = ((uint64_t)info.ftLastWriteTime.dwHighDateTime << 32U) | info.ftLastWriteTime.dwLowDateTime;
    status->st_mtim.tv_sec = (time_t)(ticks / 10000000U) - (time_t)11644473600LL;
    status->st_mtim.tv_nsec = (long)((ticks % 10000000U) * 100U);
    return 0;
}

static int tuicon_windows_stat_path(const char *path, struct tuicon_win_stat *status, bool link) {
    wchar_t *wide = tuicon_windows_wide(path);
    HANDLE handle;
    int result;
    if (wide == NULL) return -1;
    handle = CreateFileW(wide, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS |
                         (link ? FILE_FLAG_OPEN_REPARSE_POINT : 0U), NULL);
    free(wide);
    if (handle == INVALID_HANDLE_VALUE) { tuicon_win_errno(GetLastError()); return -1; }
    result = tuicon_windows_stat_handle(handle, status, link);
    CloseHandle(handle);
    return result;
}
int tuicon_win_stat(const char *path, struct tuicon_win_stat *status) {
    return tuicon_windows_stat_path(path, status, false);
}
int tuicon_win_lstat(const char *path, struct tuicon_win_stat *status) {
    return tuicon_windows_stat_path(path, status, true);
}
int tuicon_win_fstat(int fd, struct tuicon_win_stat *status) {
    return tuicon_windows_stat_handle((HANDLE)_get_osfhandle(fd), status, false);
}

int tuicon_win_open(const char *path, int flags, ...) {
    wchar_t *wide = tuicon_windows_wide(path);
    HANDLE handle;
    BY_HANDLE_FILE_INFORMATION info;
    DWORD desired = (flags & O_RDWR) != 0 ? GENERIC_READ | GENERIC_WRITE :
                    (flags & O_WRONLY) != 0 ? GENERIC_WRITE : GENERIC_READ;
    DWORD disposition = (flags & O_CREAT) != 0 ?
                        ((flags & O_EXCL) != 0 ? CREATE_NEW : OPEN_ALWAYS) : OPEN_EXISTING;
    int fd;
    if (wide == NULL) return -1;
    handle = CreateFileW(wide, desired, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                         disposition, FILE_ATTRIBUTE_NORMAL |
                         ((flags & O_NOFOLLOW) != 0 ? FILE_FLAG_OPEN_REPARSE_POINT : 0U), NULL);
    free(wide);
    if (handle == INVALID_HANDLE_VALUE) { tuicon_win_errno(GetLastError()); return -1; }
    if (!GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0U ||
        ((flags & O_NOFOLLOW) != 0 && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U)) {
        CloseHandle(handle); errno = EACCES; return -1;
    }
    if ((flags & O_TRUNC) != 0 && !SetEndOfFile(handle)) {
        DWORD saved = GetLastError(); CloseHandle(handle); tuicon_win_errno(saved); return -1;
    }
    fd = _open_osfhandle((intptr_t)handle, _O_BINARY | _O_NOINHERIT |
                        (flags & (O_RDONLY | O_WRONLY | O_RDWR | O_APPEND)));
    if (fd < 0) CloseHandle(handle);
    return fd;
}
ssize_t tuicon_win_read(int fd, void *data, size_t length) {
    return (ssize_t)_read(fd, data, (unsigned)(length > INT_MAX ? INT_MAX : length));
}
ssize_t tuicon_win_write(int fd, const void *data, size_t length) {
    return (ssize_t)_write(fd, data, (unsigned)(length > INT_MAX ? INT_MAX : length));
}
int tuicon_win_mkstemp(char *path) {
    static const char alphabet[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    size_t length = strlen(path), attempt, index;
    if (length < 6U || strcmp(path + length - 6U, "XXXXXX") != 0) { errno = EINVAL; return -1; }
    for (attempt = 0U; attempt < 128U; attempt++) {
        unsigned char random[6];
        int fd;
        if (BCryptGenRandom(NULL, random, sizeof(random), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
            errno = EIO; return -1;
        }
        for (index = 0U; index < 6U; index++) path[length - 6U + index] = alphabet[random[index] % 36U];
        fd = tuicon_win_open(path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0 || errno != EEXIST) return fd;
    }
    errno = EEXIST; return -1;
}
int tuicon_win_fchmod(int fd, mode_t mode) {
    FILE_BASIC_INFO info;
    HANDLE handle = (HANDLE)_get_osfhandle(fd);
    if (!GetFileInformationByHandleEx(handle, FileBasicInfo, &info, sizeof(info))) {
        tuicon_win_errno(GetLastError()); return -1;
    }
    if ((mode & 0200U) != 0U) info.FileAttributes &= ~(DWORD)FILE_ATTRIBUTE_READONLY;
    else info.FileAttributes |= FILE_ATTRIBUTE_READONLY;
    if (info.FileAttributes == 0U) info.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    if (!SetFileInformationByHandle(handle, FileBasicInfo, &info, sizeof(info))) {
        tuicon_win_errno(GetLastError()); return -1;
    }
    return 0;
}
int tuicon_win_rename(const char *source, const char *destination) {
    wchar_t *from = tuicon_windows_wide(source), *to = tuicon_windows_wide(destination);
    BOOL ok = FALSE;
    DWORD code = ERROR_INVALID_PARAMETER;
    DWORD attributes;
    if (from == NULL || to == NULL) { free(from); free(to); return -1; }
    attributes = GetFileAttributesW(to);
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        PSECURITY_DESCRIPTOR descriptor = NULL;
        PACL dacl = NULL;
        SECURITY_DESCRIPTOR_CONTROL control;
        DWORD revision;
        code = GetNamedSecurityInfoW(to, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                      NULL, NULL, &dacl, NULL, &descriptor);
        if (code != ERROR_SUCCESS) goto cleanup;
        if (!GetSecurityDescriptorControl(descriptor, &control, &revision)) {
            code = GetLastError(); LocalFree(descriptor); goto cleanup;
        }
        code = SetNamedSecurityInfoW(from, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION |
                                      ((control & SE_DACL_PROTECTED) != 0U ?
                                       PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION),
                                      NULL, NULL, dacl, NULL);
        LocalFree(descriptor);
        if (code != ERROR_SUCCESS) goto cleanup;
    } else if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND) {
        code = GetLastError(); goto cleanup;
    }
    /* Same-volume rename replaces the name without first unlinking the original.
     * Preserve the destination DACL on the temporary file before publication. */
    for (unsigned attempt = 0U; attempt < 5U; attempt++) {
        ok = MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        code = GetLastError();
        if (ok || code != ERROR_SHARING_VIOLATION || attempt == 4U) break;
        Sleep(25U);
    }
cleanup:
    free(from); free(to);
    if (!ok) { tuicon_win_errno(code); return -1; }
    return 0;
}
int tuicon_win_unlink(const char *path) {
    wchar_t *wide = tuicon_windows_wide(path);
    BOOL ok;
    DWORD code;
    if (wide == NULL) return -1;
    ok = DeleteFileW(wide); code = GetLastError(); free(wide);
    if (!ok) { tuicon_win_errno(code); return -1; }
    return 0;
}
int tuicon_win_access(const char *path, int mode) {
    wchar_t *wide = tuicon_windows_wide(path);
    int result;
    if (wide == NULL) return -1;
    result = _waccess(wide, mode);
    free(wide); return result;
}

struct TuiconWinDirectory {
    HANDLE handle;
    WIN32_FIND_DATAW found;
    struct tuicon_win_dirent entry;
    bool first;
};
TuiconWinDirectory *tuicon_win_opendir(const char *path) {
    char pattern[4096];
    wchar_t *wide;
    TuiconWinDirectory *directory;
    int length = snprintf(pattern, sizeof(pattern), "%s/*", path);
    if (length < 0 || (size_t)length >= sizeof(pattern)) { errno = ENAMETOOLONG; return NULL; }
    wide = tuicon_windows_wide(pattern);
    if (wide == NULL) return NULL;
    directory = calloc(1U, sizeof(*directory));
    if (directory == NULL) { free(wide); return NULL; }
    directory->handle = FindFirstFileW(wide, &directory->found);
    free(wide);
    if (directory->handle == INVALID_HANDLE_VALUE) {
        tuicon_win_errno(GetLastError()); free(directory); return NULL;
    }
    directory->first = true;
    return directory;
}
struct tuicon_win_dirent *tuicon_win_readdir(TuiconWinDirectory *directory) {
    char *name;
    if (directory == NULL) { errno = EINVAL; return NULL; }
    if (!directory->first && !FindNextFileW(directory->handle, &directory->found)) {
        if (GetLastError() == ERROR_NO_MORE_FILES) errno = 0;
        else tuicon_win_errno(GetLastError());
        return NULL;
    }
    directory->first = false;
    name = tuicon_windows_utf8(directory->found.cFileName);
    if (name == NULL) return NULL;
    if (strlen(name) >= sizeof(directory->entry.d_name)) { free(name); errno = ENAMETOOLONG; return NULL; }
    memcpy(directory->entry.d_name, name, strlen(name) + 1U);
    free(name);
    return &directory->entry;
}
int tuicon_win_closedir(TuiconWinDirectory *directory) {
    BOOL ok;
    if (directory == NULL) { errno = EINVAL; return -1; }
    ok = FindClose(directory->handle);
    free(directory);
    return ok ? 0 : -1;
}
int tuicon_win_clock_gettime(int clock_id, struct timespec *value) {
    ULONGLONG milliseconds;
    (void)clock_id;
    if (value == NULL) { errno = EINVAL; return -1; }
    milliseconds = GetTickCount64();
    value->tv_sec = (time_t)(milliseconds / 1000U);
    value->tv_nsec = (long)((milliseconds % 1000U) * 1000000U);
    return 0;
}
bool tuicon_win_com_name(const char *path, unsigned *number) {
    unsigned value = 0U;
    size_t index = 3U;
    if (path == NULL) return false;
    if (strncmp(path, "\\\\.\\", 4U) == 0) path += 4;
    if (_strnicmp(path, "COM", 3U) != 0 || path[3] < '1' || path[3] > '9') return false;
    while (path[index] >= '0' && path[index] <= '9') {
        unsigned digit = (unsigned)(path[index++] - '0');
        if (value > (65535U - digit) / 10U) return false;
        value = value * 10U + digit;
    }
    if (path[index] != '\0') return false;
    if (number != NULL) *number = value;
    return true;
}
