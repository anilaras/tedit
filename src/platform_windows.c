#include "tedit/windows_compat.h"
#include "windows_internal.h"
#include <bcrypt.h>
#include <aclapi.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>

void tedit_win_errno(unsigned long code) {
    switch (code) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: errno = ENOENT; break;
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: errno = EACCES; break;
    case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: errno = EEXIST; break;
    case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: errno = ENOMEM; break;
    case ERROR_INVALID_PARAMETER: case ERROR_INVALID_NAME: errno = EINVAL; break;
    case ERROR_FILENAME_EXCED_RANGE: errno = ENAMETOOLONG; break;
    case ERROR_DISK_FULL: errno = ENOSPC; break;
    case ERROR_WRITE_PROTECT: errno = EROFS; break;
    case ERROR_NOT_SAME_DEVICE: errno = EXDEV; break;
    default: errno = EIO; break;
    }
}

wchar_t *tedit_windows_wide(const char *text) {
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

char *tedit_windows_utf8(const wchar_t *text) {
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

enum { TEDIT_WINDOWS_PATH_LIMIT = MAX_PATH - 12 };
static const DWORD tedit_windows_settable_attributes =
    FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED |
    FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_TEMPORARY;

/* Win32 path parsing stops at MAX_PATH unless the process is long-path aware and the system
 * policy allows it. Long paths are normalized by Win32 first and then use the \\?\ form, so
 * they work without that policy. Short paths pass unchanged; display paths never get a prefix. */
static wchar_t *tedit_windows_path(const char *path) {
    static const wchar_t local_prefix[] = L"\\\\?\\", unc_prefix[] = L"\\\\?\\UNC\\";
    wchar_t *wide = tedit_windows_wide(path), *full, *result;
    const wchar_t *prefix;
    size_t skip, prefix_length, rest_length;
    DWORD needed, count;
    if (wide == NULL) return NULL;
    if (wcsncmp(wide, L"\\\\?\\", 4U) == 0 || wcsncmp(wide, L"\\\\.\\", 4U) == 0) return wide;
    needed = GetFullPathNameW(wide, 0U, NULL, NULL);
    if (needed == 0U || needed < (DWORD)TEDIT_WINDOWS_PATH_LIMIT) return wide;
    full = malloc((size_t)needed * sizeof(*full));
    if (full == NULL) { free(wide); errno = ENOMEM; return NULL; }
    count = GetFullPathNameW(wide, needed, full, NULL);
    free(wide);
    if (count == 0U || count >= needed) { free(full); errno = ENAMETOOLONG; return NULL; }
    if (full[0] == L'\\' && full[1] == L'\\') {
        if (full[2] == L'?' || full[2] == L'.') return full;
        prefix = unc_prefix; skip = 2U;
    } else if (full[0] != L'\0' && full[1] == L':' && full[2] == L'\\') {
        prefix = local_prefix; skip = 0U;
    } else {
        return full;
    }
    prefix_length = wcslen(prefix); rest_length = wcslen(full + skip);
    result = malloc((prefix_length + rest_length + 1U) * sizeof(*result));
    if (result == NULL) { free(full); errno = ENOMEM; return NULL; }
    wmemcpy(result, prefix, prefix_length);
    wmemcpy(result + prefix_length, full + skip, rest_length + 1U);
    free(full);
    return result;
}

static char *tedit_windows_path_result(const wchar_t *wide, char *output, size_t capacity) {
    char *utf8 = tedit_windows_utf8(wide);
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

char *tedit_win_fullpath(const char *path, char *resolved, size_t capacity) {
    wchar_t *wide = tedit_windows_wide(path);
    wchar_t absolute[4096];
    DWORD count;
    if (wide == NULL) return NULL;
    count = GetFullPathNameW(wide, 4096U, absolute, NULL);
    free(wide);
    if (count == 0U || count >= 4096U) { errno = ENAMETOOLONG; return NULL; }
    return tedit_windows_path_result(absolute, resolved, capacity);
}

char *tedit_win_getcwd(char *path, size_t capacity) {
    wchar_t current[4096];
    DWORD count = GetCurrentDirectoryW(4096U, current);
    if (count == 0U || count >= 4096U) { errno = ENAMETOOLONG; return NULL; }
    return tedit_windows_path_result(current, path, capacity);
}

char *tedit_win_realpath(const char *path, char *resolved) {
    wchar_t *wide = tedit_windows_path(path), canonical[4096];
    const wchar_t *result;
    HANDLE handle;
    DWORD count, saved;
    if (wide == NULL) return NULL;
    handle = CreateFileW(wide, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(wide);
    if (handle == INVALID_HANDLE_VALUE) { tedit_win_errno(GetLastError()); return NULL; }
    count = GetFinalPathNameByHandleW(handle, canonical, 4096U, FILE_NAME_NORMALIZED);
    saved = GetLastError();
    CloseHandle(handle);
    if (count == 0U || count >= 4096U) { tedit_win_errno(saved); return NULL; }
    /* Return the display form; the other shims add \\?\ again when a path needs it. */
    result = canonical;
    if (wcsncmp(canonical, L"\\\\?\\UNC\\", 8U) == 0) {
        canonical[6] = L'\\'; result = canonical + 6;
    } else if (wcsncmp(canonical, L"\\\\?\\", 4U) == 0) {
        result = canonical + 4;
    }
    return tedit_windows_path_result(result, resolved, 4096U);
}

/* Symlinks, junctions and similar name surrogates redirect a name. Other reparse points
 * (deduplication, cloud placeholders, container overlays) store a regular file's data. */
static bool tedit_windows_name_surrogate(HANDLE handle) {
    FILE_ATTRIBUTE_TAG_INFO tag;
    if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag))) return true;
    return (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U && (tag.ReparseTag & 0x20000000UL) != 0U;
}

static int tedit_windows_stat_handle(HANDLE handle, struct tedit_win_stat *status, bool link) {
    BY_HANDLE_FILE_INFORMATION info;
    uint64_t ticks;
    if (status == NULL || !GetFileInformationByHandle(handle, &info)) {
        tedit_win_errno(GetLastError()); return -1;
    }
    memset(status, 0, sizeof(*status));
    status->st_dev = info.dwVolumeSerialNumber;
    status->st_ino = ((uint64_t)info.nFileIndexHigh << 32U) | info.nFileIndexLow;
    status->st_size = (int64_t)(((uint64_t)info.nFileSizeHigh << 32U) | info.nFileSizeLow);
    status->st_mode = (mode_t)((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0U ? S_IFDIR : S_IFREG);
    if (link && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U &&
        tedit_windows_name_surrogate(handle)) status->st_mode = 0120000U;
    status->st_mode |= (mode_t)((info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0U ? 0400 : 0600);
    ticks = ((uint64_t)info.ftLastWriteTime.dwHighDateTime << 32U) | info.ftLastWriteTime.dwLowDateTime;
    status->st_mtim.tv_sec = (time_t)(ticks / 10000000U) - (time_t)11644473600LL;
    status->st_mtim.tv_nsec = (long)((ticks % 10000000U) * 100U);
    return 0;
}

static int tedit_windows_stat_path(const char *path, struct tedit_win_stat *status, bool link) {
    wchar_t *wide = tedit_windows_path(path);
    HANDLE handle;
    int result;
    if (wide == NULL) return -1;
    handle = CreateFileW(wide, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS |
                         (link ? FILE_FLAG_OPEN_REPARSE_POINT : 0U), NULL);
    free(wide);
    if (handle == INVALID_HANDLE_VALUE) { tedit_win_errno(GetLastError()); return -1; }
    result = tedit_windows_stat_handle(handle, status, link);
    CloseHandle(handle);
    return result;
}
int tedit_win_stat(const char *path, struct tedit_win_stat *status) {
    return tedit_windows_stat_path(path, status, false);
}
int tedit_win_lstat(const char *path, struct tedit_win_stat *status) {
    return tedit_windows_stat_path(path, status, true);
}
int tedit_win_fstat(int fd, struct tedit_win_stat *status) {
    return tedit_windows_stat_handle((HANDLE)_get_osfhandle(fd), status, false);
}

int tedit_win_open(const char *path, int flags, ...) {
    wchar_t *wide = tedit_windows_path(path);
    HANDLE handle;
    BY_HANDLE_FILE_INFORMATION info;
    DWORD desired = (flags & O_RDWR) != 0 ? GENERIC_READ | GENERIC_WRITE :
                    (flags & O_WRONLY) != 0 ? GENERIC_WRITE : GENERIC_READ;
    DWORD disposition = (flags & O_CREAT) != 0 ?
                        ((flags & O_EXCL) != 0 ? CREATE_NEW : OPEN_ALWAYS) : OPEN_EXISTING;
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    int fd;
    if (wide == NULL) return -1;
    handle = CreateFileW(wide, desired, share, NULL, disposition, FILE_ATTRIBUTE_NORMAL |
                         ((flags & O_NOFOLLOW) != 0 ? FILE_FLAG_OPEN_REPARSE_POINT : 0U), NULL);
    if (handle == INVALID_HANDLE_VALUE) { tedit_win_errno(GetLastError()); free(wide); return -1; }
    if (!GetFileInformationByHandle(handle, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0U) {
        CloseHandle(handle); free(wide); errno = EACCES; return -1;
    }
    if ((flags & O_NOFOLLOW) != 0 && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U) {
        BY_HANDLE_FILE_INFORMATION again;
        HANDLE data;
        if (tedit_windows_name_surrogate(handle)) {
            CloseHandle(handle); free(wide); errno = EACCES; return -1;
        }
        /* A data reparse point must be read through its filter. Reopen without
         * FILE_FLAG_OPEN_REPARSE_POINT and require the same file identity. */
        data = CreateFileW(wide, desired, share, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (data == INVALID_HANDLE_VALUE) {
            DWORD saved = GetLastError(); CloseHandle(handle); free(wide); tedit_win_errno(saved); return -1;
        }
        if (!GetFileInformationByHandle(data, &again) || again.dwVolumeSerialNumber != info.dwVolumeSerialNumber ||
            again.nFileIndexHigh != info.nFileIndexHigh || again.nFileIndexLow != info.nFileIndexLow) {
            CloseHandle(data); CloseHandle(handle); free(wide); errno = EACCES; return -1;
        }
        CloseHandle(handle);
        handle = data;
    }
    free(wide);
    if ((flags & O_TRUNC) != 0 && !SetEndOfFile(handle)) {
        DWORD saved = GetLastError(); CloseHandle(handle); tedit_win_errno(saved); return -1;
    }
    fd = _open_osfhandle((intptr_t)handle, _O_BINARY | _O_NOINHERIT |
                        (flags & (O_RDONLY | O_WRONLY | O_RDWR | O_APPEND)));
    if (fd < 0) CloseHandle(handle);
    return fd;
}
ssize_t tedit_win_read(int fd, void *data, size_t length) {
    return (ssize_t)_read(fd, data, (unsigned)(length > INT_MAX ? INT_MAX : length));
}
ssize_t tedit_win_write(int fd, const void *data, size_t length) {
    return (ssize_t)_write(fd, data, (unsigned)(length > INT_MAX ? INT_MAX : length));
}
int tedit_win_mkstemp(char *path) {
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
        fd = tedit_win_open(path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0 || errno != EEXIST) return fd;
    }
    errno = EEXIST; return -1;
}
/* Windows has no owner write bit; a mode without 0200 maps to FILE_ATTRIBUTE_READONLY.
 * Like POSIX, rename() and unlink() below still replace or remove such a file. */
int tedit_win_fchmod(int fd, mode_t mode) {
    FILE_BASIC_INFO info;
    HANDLE handle = (HANDLE)_get_osfhandle(fd);
    if (!GetFileInformationByHandleEx(handle, FileBasicInfo, &info, sizeof(info))) {
        tedit_win_errno(GetLastError()); return -1;
    }
    if ((mode & 0200U) != 0U) info.FileAttributes &= ~(DWORD)FILE_ATTRIBUTE_READONLY;
    else info.FileAttributes |= FILE_ATTRIBUTE_READONLY;
    if (info.FileAttributes == 0U) info.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    if (!SetFileInformationByHandle(handle, FileBasicInfo, &info, sizeof(info))) {
        tedit_win_errno(GetLastError()); return -1;
    }
    return 0;
}

static bool tedit_windows_set_attributes(const wchar_t *path, DWORD attributes) {
    attributes &= tedit_windows_settable_attributes;
    return SetFileAttributesW(path, attributes == 0U ? FILE_ATTRIBUTE_NORMAL : attributes) != 0;
}
/* POSIX unlink() removes a file without write permission on the file itself. */
static DWORD tedit_windows_delete(const wchar_t *path) {
    DWORD attributes = GetFileAttributesW(path), code;
    if (DeleteFileW(path)) return ERROR_SUCCESS;
    code = GetLastError();
    if (code != ERROR_ACCESS_DENIED || attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)) != FILE_ATTRIBUTE_READONLY ||
        !tedit_windows_set_attributes(path, attributes & ~(DWORD)FILE_ATTRIBUTE_READONLY)) return code;
    if (DeleteFileW(path)) return ERROR_SUCCESS;
    code = GetLastError();
    (void)tedit_windows_set_attributes(path, attributes);
    return code;
}
static DWORD tedit_windows_move(const wchar_t *from, const wchar_t *to) {
    DWORD code = ERROR_SUCCESS;
    for (unsigned attempt = 0U; attempt < 5U; attempt++) {
        if (MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return ERROR_SUCCESS;
        code = GetLastError();
        if (code != ERROR_SHARING_VIOLATION) break;
        Sleep(25U);
    }
    return code;
}
static bool tedit_windows_persistent_acls(const wchar_t *path) {
    HANDLE handle = CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    DWORD flags = 0U;
    BOOL known;
    /* When the volume cannot be identified, assume ACLs so they are never dropped silently. */
    if (handle == INVALID_HANDLE_VALUE) return true;
    known = GetVolumeInformationByHandleW(handle, NULL, 0U, NULL, NULL, &flags, NULL, 0U);
    CloseHandle(handle);
    return !known || (flags & FILE_PERSISTENT_ACLS) != 0U;
}
static wchar_t *tedit_windows_backup_name(const wchar_t *target) {
    static const wchar_t alphabet[] = L"0123456789abcdefghijklmnopqrstuvwxyz", stem[] = L".tedit-backup-";
    size_t directory = 0U, index, stem_length = wcslen(stem), attempt;
    wchar_t *name;
    for (index = 0U; target[index] != L'\0'; index++) {
        if (target[index] == L'\\' || target[index] == L'/') directory = index + 1U;
    }
    name = malloc((directory + stem_length + 7U) * sizeof(*name));
    if (name == NULL) return NULL;
    wmemcpy(name, target, directory);
    wmemcpy(name + directory, stem, stem_length);
    name[directory + stem_length + 6U] = L'\0';
    for (attempt = 0U; attempt < 16U; attempt++) {
        unsigned char random[6];
        if (BCryptGenRandom(NULL, random, sizeof(random), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) break;
        for (index = 0U; index < 6U; index++) name[directory + stem_length + index] = alphabet[random[index] % 36U];
        if (GetFileAttributesW(name) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND) return name;
    }
    free(name);
    return NULL;
}
/* Copies the destination DACL to the replacement before a plain rename. */
static DWORD tedit_windows_copy_dacl(const wchar_t *from, const wchar_t *to) {
    PSECURITY_DESCRIPTOR descriptor = NULL;
    PACL dacl = NULL;
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD revision, code;
    code = GetNamedSecurityInfoW(to, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &descriptor);
    if (code != ERROR_SUCCESS) return code;
    if (!GetSecurityDescriptorControl(descriptor, &control, &revision)) {
        code = GetLastError(); LocalFree(descriptor); return code;
    }
    code = SetNamedSecurityInfoW((wchar_t *)(uintptr_t)from, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION |
                                 ((control & SE_DACL_PROTECTED) != 0U ?
                                  PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION),
                                 NULL, NULL, dacl, NULL);
    LocalFree(descriptor);
    return code;
}
/* Replaces an existing file. ReplaceFileW keeps the destination's DACL, hidden/system attributes,
 * creation time and alternate data streams. With a backup name, every failure leaves either the
 * original under its name or reports where it is; the backup is removed after success. */
static DWORD tedit_windows_replace(const wchar_t *from, const wchar_t *to, DWORD target_attributes) {
    static const DWORD kept = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED;
    bool acls = tedit_windows_persistent_acls(to);
    DWORD flags = REPLACEFILE_WRITE_THROUGH |
                  (acls ? 0U : (DWORD)(REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS));
    DWORD code = ERROR_NOT_ENOUGH_MEMORY, source_attributes;
    wchar_t *backup = tedit_windows_backup_name(to);
    if (backup != NULL) {
        for (unsigned attempt = 0U; attempt < 5U; attempt++) {
            if (ReplaceFileW(to, from, backup, flags, NULL, NULL)) { code = ERROR_SUCCESS; break; }
            code = GetLastError();
            if ((code != ERROR_SHARING_VIOLATION && code != ERROR_UNABLE_TO_REMOVE_REPLACED) || attempt == 4U) break;
            Sleep(25U);
        }
    }
    if (code == ERROR_SUCCESS) {
        for (unsigned attempt = 0U; attempt < 5U && tedit_windows_delete(backup) == ERROR_SHARING_VIOLATION;
             attempt++) Sleep(25U);
    } else if (code == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2) {
        /* The original was moved to the backup name; put it back. */
        if (!MoveFileExW(backup, to, MOVEFILE_WRITE_THROUGH)) code = GetLastError();
    } else if (backup != NULL && code != ERROR_UNABLE_TO_MOVE_REPLACEMENT &&
               code != ERROR_UNABLE_TO_REMOVE_REPLACED && code != ERROR_SHARING_VIOLATION) {
        /* ReplaceFileW is unsupported here or could not merge metadata; both files are unchanged.
         * Fall back to a plain rename, but never publish with a weaker DACL on an ACL volume. */
        code = acls ? tedit_windows_copy_dacl(from, to) : ERROR_SUCCESS;
        if (code == ERROR_SUCCESS) {
            source_attributes = GetFileAttributesW(from);
            if (source_attributes != INVALID_FILE_ATTRIBUTES) {
                (void)tedit_windows_set_attributes(from, (source_attributes & ~kept) | (target_attributes & kept));
            }
            code = tedit_windows_move(from, to);
        }
    }
    free(backup);
    return code;
}
int tedit_win_rename(const char *source, const char *destination) {
    wchar_t *from = tedit_windows_path(source), *to = tedit_windows_path(destination);
    DWORD code, source_attributes, target_attributes = INVALID_FILE_ATTRIBUTES;
    bool source_cleared = false, target_cleared = false;
    if (from == NULL || to == NULL) { int saved = errno; free(from); free(to); errno = saved; return -1; }
    source_attributes = GetFileAttributesW(from);
    if (source_attributes == INVALID_FILE_ATTRIBUTES) { code = GetLastError(); goto cleanup; }
    target_attributes = GetFileAttributesW(to);
    if (target_attributes == INVALID_FILE_ATTRIBUTES) {
        code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) code = tedit_windows_move(from, to);
        goto cleanup;
    }
    if ((target_attributes & FILE_ATTRIBUTE_DIRECTORY) != 0U) { code = ERROR_ACCESS_DENIED; goto cleanup; }
    /* POSIX rename() replaces a read-only file in a writable directory and keeps the
     * source mode. ReplaceFileW refuses read-only files, so clear the attribute for the
     * operation and restore it from the source afterwards (or on failure). */
    if ((source_attributes & FILE_ATTRIBUTE_READONLY) != 0U) {
        if (!tedit_windows_set_attributes(from, source_attributes & ~(DWORD)FILE_ATTRIBUTE_READONLY)) {
            code = GetLastError(); goto cleanup;
        }
        source_cleared = true;
    }
    if ((target_attributes & FILE_ATTRIBUTE_READONLY) != 0U) {
        if (!tedit_windows_set_attributes(to, target_attributes & ~(DWORD)FILE_ATTRIBUTE_READONLY)) {
            code = GetLastError(); goto cleanup;
        }
        target_cleared = true;
    }
    code = tedit_windows_replace(from, to, target_attributes);
    if (code == ERROR_SUCCESS) {
        DWORD result = GetFileAttributesW(to);
        target_cleared = false;
        if (source_cleared && result != INVALID_FILE_ATTRIBUTES) {
            (void)tedit_windows_set_attributes(to, result | FILE_ATTRIBUTE_READONLY);
        }
        source_cleared = false;
    }
cleanup:
    if (target_cleared) (void)tedit_windows_set_attributes(to, target_attributes);
    if (source_cleared) (void)tedit_windows_set_attributes(from, source_attributes);
    free(from); free(to);
    if (code != ERROR_SUCCESS) { tedit_win_errno(code); return -1; }
    return 0;
}
int tedit_win_unlink(const char *path) {
    wchar_t *wide = tedit_windows_path(path);
    DWORD code;
    if (wide == NULL) return -1;
    code = tedit_windows_delete(wide);
    free(wide);
    if (code != ERROR_SUCCESS) { tedit_win_errno(code); return -1; }
    return 0;
}
/* W_OK on a file asks the file system itself: opening for FILE_WRITE_DATA evaluates the
 * read-only attribute, ACLs, integrity labels, read-only volumes and network shares
 * without changing the file. A sharing violation means access itself was granted. */
int tedit_win_access(const char *path, int mode) {
    wchar_t *wide = tedit_windows_path(path);
    DWORD attributes;
    bool file;
    int result;
    if (wide == NULL) return -1;
    attributes = GetFileAttributesW(wide);
    if (attributes == INVALID_FILE_ATTRIBUTES) { tedit_win_errno(GetLastError()); free(wide); return -1; }
    file = (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0U;
    result = _waccess(wide, file ? mode & ~W_OK : mode);
    if (result == 0 && file && (mode & W_OK) != 0) {
        HANDLE handle = CreateFileW(wide, FILE_WRITE_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        else if (GetLastError() != ERROR_SHARING_VIOLATION) { tedit_win_errno(GetLastError()); result = -1; }
    }
    free(wide);
    return result;
}

struct TeditWinDirectory {
    HANDLE handle;
    WIN32_FIND_DATAW found;
    struct tedit_win_dirent entry;
    bool first;
};
TeditWinDirectory *tedit_win_opendir(const char *path) {
    char pattern[4096];
    wchar_t *wide;
    TeditWinDirectory *directory;
    int length = snprintf(pattern, sizeof(pattern), "%s/*", path);
    if (length < 0 || (size_t)length >= sizeof(pattern)) { errno = ENAMETOOLONG; return NULL; }
    wide = tedit_windows_path(pattern);
    if (wide == NULL) return NULL;
    directory = calloc(1U, sizeof(*directory));
    if (directory == NULL) { free(wide); return NULL; }
    directory->handle = FindFirstFileW(wide, &directory->found);
    free(wide);
    if (directory->handle == INVALID_HANDLE_VALUE) {
        tedit_win_errno(GetLastError()); free(directory); return NULL;
    }
    directory->first = true;
    return directory;
}
/* Names that are not valid UTF-16 (unpaired surrogates) cannot be represented as UTF-8
 * paths; skip them instead of ending the listing early. */
struct tedit_win_dirent *tedit_win_readdir(TeditWinDirectory *directory) {
    if (directory == NULL) { errno = EINVAL; return NULL; }
    for (;;) {
        char *name;
        size_t length;
        if (!directory->first && !FindNextFileW(directory->handle, &directory->found)) {
            if (GetLastError() == ERROR_NO_MORE_FILES) errno = 0;
            else tedit_win_errno(GetLastError());
            return NULL;
        }
        directory->first = false;
        name = tedit_windows_utf8(directory->found.cFileName);
        if (name == NULL) {
            if (errno == ENOMEM) return NULL;
            continue;
        }
        length = strlen(name);
        if (length < sizeof(directory->entry.d_name)) {
            memcpy(directory->entry.d_name, name, length + 1U);
            free(name);
            return &directory->entry;
        }
        free(name);
    }
}
int tedit_win_closedir(TeditWinDirectory *directory) {
    BOOL ok;
    if (directory == NULL) { errno = EINVAL; return -1; }
    ok = FindClose(directory->handle);
    free(directory);
    return ok ? 0 : -1;
}
int tedit_win_clock_gettime(int clock_id, struct timespec *value) {
    ULONGLONG milliseconds;
    (void)clock_id;
    if (value == NULL) { errno = EINVAL; return -1; }
    milliseconds = GetTickCount64();
    value->tv_sec = (time_t)(milliseconds / 1000U);
    value->tv_nsec = (long)((milliseconds % 1000U) * 1000000U);
    return 0;
}
bool tedit_win_com_name(const char *path, unsigned *number) {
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
