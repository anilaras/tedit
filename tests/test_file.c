#include "tedit/file.h"

#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool test_file(void);

static bool write_all(int fd, const uint8_t *data, size_t length) {
    size_t offset = 0U;
    while (offset < length) {
        ssize_t count = write(fd, data + offset, length - offset);
        if (count > 0) offset += (size_t)count;
        else if (count < 0 && errno == EINTR) continue;
        else return false;
    }
    return true;
}

static bool create_file(const char *path, const uint8_t *data, size_t length) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool ok;
    if (fd < 0) return false;
    ok = write_all(fd, data, length) && close(fd) == 0;
    if (!ok) (void)close(fd);
    return ok;
}

static bool document_equals(const TeditDocument *document, const uint8_t *data, size_t length) {
    uint8_t copy[128];
    return length <= sizeof(copy) && document->length == length &&
           tedit_document_copy(document, 0U, copy, length) == length &&
           memcmp(copy, data, length) == 0;
}

static bool file_equals(const char *path, const uint8_t *data, size_t length) {
    uint8_t copy[256];
    ssize_t count;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    count = read(fd, copy, sizeof(copy));
    (void)close(fd);
    return count >= 0 && (size_t)count == length && memcmp(copy, data, length) == 0;
}

static size_t directory_entries(const char *path) {
    DIR *listing = opendir(path);
    struct dirent *entry;
    size_t count = 0U;
    if (listing == NULL) return 0U;
    while ((entry = readdir(listing)) != NULL) {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) count++;
    }
    (void)closedir(listing);
    return count;
}

static int remove_entry(const char *path, const struct stat *status, int type, struct FTW *walk) {
    (void)status; (void)type; (void)walk;
    return remove(path);
}

/* Loads `path`, appends `mark`, and saves it again. */
static bool edit_and_save(const char *path, TeditDocument *document, TeditFileInfo *info) {
    char error[TEDIT_FILE_ERROR_CAPACITY];
    uint8_t mark = (uint8_t)'+';
    return tedit_file_load(path, NULL, document, info, error, sizeof(error)) == TEDIT_FILE_OK &&
           tedit_document_insert(document, document->length, &mark, 1U) &&
           tedit_file_save(document, info, false, error, sizeof(error)) == TEDIT_FILE_OK &&
           !tedit_document_is_dirty(document);
}

/* Hard links, read-only directories, and owner/group must survive a save. */
static bool test_file_save_strategies(const char *directory, const char *recovery) {
    char linked[256], alias[256], locked_dir[256], locked[256], grouped[256];
    struct stat before, after, alias_status;
    TeditDocument document;
    TeditFileInfo info;
    bool ok = false;
    (void)snprintf(linked, sizeof(linked), "%s/linked.txt", directory);
    (void)snprintf(alias, sizeof(alias), "%s/alias.txt", directory);
    (void)snprintf(locked_dir, sizeof(locked_dir), "%s/locked", directory);
    (void)snprintf(locked, sizeof(locked), "%s/locked/file.txt", directory);
    (void)snprintf(grouped, sizeof(grouped), "%s/grouped.txt", directory);
    tedit_document_init(&document, 4096U, 2048U);
    /* nlink > 1: saved in place, both names keep the same inode and bytes. */
    if (!create_file(linked, (const uint8_t *)"link", 4U) || link(linked, alias) != 0 ||
        stat(linked, &before) != 0 || !edit_and_save(linked, &document, &info) ||
        stat(linked, &after) != 0 || stat(alias, &alias_status) != 0 ||
        after.st_ino != before.st_ino || alias_status.st_ino != before.st_ino || after.st_nlink != 2U ||
        !file_equals(alias, (const uint8_t *)"link+", 5U) ||
        directory_entries(recovery) != 0U) goto done;
    /* Writable file in a read-only directory: in-place fallback. */
    if (mkdir(locked_dir, 0700) != 0 || !create_file(locked, (const uint8_t *)"lock", 4U) ||
        chmod(locked, 0640) != 0 || stat(locked, &before) != 0 || chmod(locked_dir, 0500) != 0) goto done;
    if (access(locked_dir, W_OK) == 0) {
        /* Running with privileges that ignore directory permissions. */
    } else if (!edit_and_save(locked, &document, &info) || stat(locked, &after) != 0 ||
               after.st_ino != before.st_ino || (after.st_mode & 07777U) != 0640U ||
               !file_equals(locked, (const uint8_t *)"lock+", 5U) ||
               directory_entries(recovery) != 0U) goto done;
    /* Replacement keeps a supplementary group (owner changes need root). */
    {
        gid_t groups[64];
        int count = getgroups((int)(sizeof(groups) / sizeof(groups[0])), groups), index;
        gid_t other = getegid();
        for (index = 0; index < count; index++) if (groups[index] != getegid()) { other = groups[index]; break; }
        if (!create_file(grouped, (const uint8_t *)"group", 5U) || chmod(grouped, 0640) != 0 ||
            (other != getegid() && chown(grouped, (uid_t)-1, other) != 0) ||
            stat(grouped, &before) != 0 || !edit_and_save(grouped, &document, &info) ||
            stat(grouped, &after) != 0 || after.st_gid != before.st_gid || after.st_uid != before.st_uid ||
            (after.st_mode & 07777U) != 0640U || !file_equals(grouped, (const uint8_t *)"group+", 6U)) goto done;
    }
    ok = true;
done:
    tedit_document_destroy(&document);
    (void)chmod(locked_dir, 0700);
    return ok;
}

/* Private directory, exclusive 0600 files, sanitized names, symlink refusal. */
static bool test_file_recovery(const char *directory) {
    char state[256], recovery[256], first[TEDIT_FILE_PATH_CAPACITY], second[TEDIT_FILE_PATH_CAPACITY];
    char hostile[256], hostile_tedit[256], hostile_link[256], target[256];
    char error[TEDIT_FILE_ERROR_CAPACITY];
    static const uint8_t bytes[] = "recover me\n";
    struct stat status;
    TeditDocument document;
    TeditFileInfo info;
    bool ok = false;
    (void)snprintf(state, sizeof(state), "%s/state", directory);
    (void)snprintf(recovery, sizeof(recovery), "%s/state/tedit/recovery", directory);
    (void)snprintf(hostile, sizeof(hostile), "%s/hostile", directory);
    (void)snprintf(hostile_tedit, sizeof(hostile_tedit), "%s/hostile/tedit", directory);
    (void)snprintf(hostile_link, sizeof(hostile_link), "%s/hostile/tedit/recovery", directory);
    (void)snprintf(target, sizeof(target), "%s/elsewhere", directory);
    tedit_document_init(&document, 4096U, 2048U);
    if (setenv("XDG_STATE_HOME", state, 1) != 0 ||
        !tedit_file_write_recovery(bytes, sizeof(bytes) - 1U, "/some/dir/my file?.c", first,
                                   error, sizeof(error)) ||
        !tedit_file_write_recovery(bytes, sizeof(bytes) - 1U, "/some/dir/my file?.c", second,
                                   error, sizeof(error)) ||
        strcmp(first, second) == 0 ||
        strncmp(first, recovery, strlen(recovery)) != 0 ||
        strstr(first, "/my_file_.c.") == NULL || strstr(first, ".tedit-recovery") == NULL ||
        lstat(recovery, &status) != 0 || !S_ISDIR(status.st_mode) || (status.st_mode & 0777U) != 0700U ||
        lstat(first, &status) != 0 || !S_ISREG(status.st_mode) || (status.st_mode & 0777U) != 0600U ||
        !file_equals(first, bytes, sizeof(bytes) - 1U) || unlink(first) != 0 || unlink(second) != 0) goto done;
    /* A widened directory is tightened again; untitled documents are named so. */
    tedit_file_info_init(&info);
    if (chmod(recovery, 0755) != 0 || !tedit_document_set(&document, bytes, sizeof(bytes) - 1U) ||
        !tedit_file_write_document_recovery(&document, &info, first, error, sizeof(error)) ||
        strstr(first, "/untitled.") == NULL || !file_equals(first, bytes, sizeof(bytes) - 1U) ||
        lstat(recovery, &status) != 0 || (status.st_mode & 0777U) != 0700U || unlink(first) != 0) goto done;
    /* A symlinked recovery directory is refused. */
    if (mkdir(target, 0700) != 0 || mkdir(hostile, 0700) != 0 || mkdir(hostile_tedit, 0700) != 0 ||
        symlink(target, hostile_link) != 0 || setenv("XDG_STATE_HOME", hostile, 1) != 0 ||
        tedit_file_write_recovery(bytes, sizeof(bytes) - 1U, NULL, first, error, sizeof(error)) ||
        directory_entries(target) != 0U) goto done;
    ok = true;
done:
    tedit_document_destroy(&document);
    (void)setenv("XDG_STATE_HOME", state, 1);
    return ok;
}

bool test_file(void) {
    char directory[] = "/tmp/tedit-file-test-XXXXXX";
    char utf8_path[256], utf16_path[256], binary_path[256], new_path[256];
    char symlink_path[256], legacy_path[256], mixed_path[256], bom_path[256];
    char error[256];
    static const uint8_t utf8[] = "hello \xc3\xa7\n";
    static const uint8_t utf16[] = { 0xffU, 0xfeU, 'A', 0U, '\n', 0U };
    static const uint8_t binary[] = { 0U, 1U, 2U, 0xffU };
    static const uint8_t legacy[] = { 0xe7U, '\n' };
    static const uint8_t mixed[] = "a\r\nb\rc\n";
    static const uint8_t utf8_bom[] = {
        0xefU, 0xbbU, 0xbfU, 'b', 'o', 'm', '\n'
    };
#if TEDIT_HAVE_ICONV
    static const uint8_t emoji[] = { 0xf0U, 0x9fU, 0x98U, 0x80U };
#endif
    TeditDocument document;
    TeditFileInfo info;
    uint8_t mark = (uint8_t)'!';
    bool ok = false;
    if (mkdtemp(directory) == NULL) return false;
    (void)snprintf(utf8_path, sizeof(utf8_path), "%s/text.txt", directory);
    (void)snprintf(utf16_path, sizeof(utf16_path), "%s/utf16.txt", directory);
    (void)snprintf(binary_path, sizeof(binary_path), "%s/data.bin", directory);
    (void)snprintf(new_path, sizeof(new_path), "%s/new.txt", directory);
    (void)snprintf(symlink_path, sizeof(symlink_path), "%s/text-link.txt", directory);
    (void)snprintf(legacy_path, sizeof(legacy_path), "%s/legacy.txt", directory);
    (void)snprintf(mixed_path, sizeof(mixed_path), "%s/mixed.txt", directory);
    (void)snprintf(bom_path, sizeof(bom_path), "%s/bom.txt", directory);
    if (!create_file(utf8_path, utf8, sizeof(utf8) - 1U) ||
        !create_file(utf16_path, utf16, sizeof(utf16)) ||
        !create_file(binary_path, binary, sizeof(binary)) ||
        !create_file(legacy_path, legacy, sizeof(legacy)) ||
        !create_file(mixed_path, mixed, sizeof(mixed) - 1U) ||
        !create_file(bom_path, utf8_bom, sizeof(utf8_bom)) ||
        symlink(utf8_path, symlink_path) != 0) goto cleanup;
    tedit_document_init(&document, 4096U, 2048U);
    if (tedit_file_load(utf8_path, NULL, &document, &info, error, sizeof(error)) != TEDIT_FILE_OK ||
        info.is_binary || strcmp(info.encoding, "UTF-8") != 0 ||
        !document_equals(&document, utf8, sizeof(utf8) - 1U)) goto destroy;
    if (!tedit_document_insert(&document, document.length, &mark, 1U) ||
        tedit_file_save(&document, &info, false, error, sizeof(error)) != TEDIT_FILE_OK ||
        tedit_document_is_dirty(&document)) goto destroy;
    if (!create_file(utf8_path, (const uint8_t *)"external\n", 9U) ||
        !tedit_document_insert(&document, document.length, &mark, 1U) ||
        tedit_file_save(&document, &info, false, error, sizeof(error)) !=
        TEDIT_FILE_CONFLICT ||
        tedit_file_save(&document, &info, true, error, sizeof(error)) !=
        TEDIT_FILE_OK) goto destroy;
    if (tedit_file_load(utf16_path, NULL, &document, &info, error, sizeof(error)) != TEDIT_FILE_OK ||
        info.encoding_kind != TEDIT_FILE_ENCODING_UTF16_LE || !info.has_bom ||
        !document_equals(&document, (const uint8_t *)"A\n", 2U)) goto destroy;
    if (!tedit_document_insert(&document, document.length, &mark, 1U) ||
        tedit_file_save(&document, &info, false, error, sizeof(error)) != TEDIT_FILE_OK) goto destroy;
    if (tedit_file_load(utf16_path, NULL, &document, &info, error,
                         sizeof(error)) != TEDIT_FILE_OK ||
        !document_equals(&document, (const uint8_t *)"A\n!", 3U)) goto destroy;
    if (tedit_file_load(binary_path, NULL, &document, &info, error, sizeof(error)) != TEDIT_FILE_OK ||
        !info.is_binary || !document_equals(&document, binary, sizeof(binary))) goto destroy;
    if (tedit_file_prepare_new(new_path, &info, error, sizeof(error)) != TEDIT_FILE_OK ||
        !tedit_document_set(&document, (const uint8_t *)"new\n", 4U) ||
        tedit_file_save(&document, &info, false, error, sizeof(error)) != TEDIT_FILE_OK) goto destroy;
    if (tedit_file_load(symlink_path, NULL, &document, &info, error,
                         sizeof(error)) != TEDIT_FILE_OK ||
        !tedit_document_insert(&document, document.length, &mark, 1U) ||
        tedit_file_save(&document, &info, false, error, sizeof(error)) !=
        TEDIT_FILE_OK) goto destroy;
    {
        struct stat link_status;
        if (lstat(symlink_path, &link_status) != 0 ||
            !S_ISLNK(link_status.st_mode)) goto destroy;
    }
    if (tedit_file_load(mixed_path, NULL, &document, &info,
                         error, sizeof(error)) != TEDIT_FILE_OK ||
        !document_equals(&document, mixed, sizeof(mixed) - 1U) ||
        tedit_file_save(&document, &info, false, error, sizeof(error)) !=
        TEDIT_FILE_OK ||
        tedit_file_load(mixed_path, NULL, &document, &info,
                         error, sizeof(error)) != TEDIT_FILE_OK ||
        !document_equals(&document, mixed, sizeof(mixed) - 1U)) goto destroy;
    if (tedit_file_load(bom_path, NULL, &document, &info,
                         error, sizeof(error)) != TEDIT_FILE_OK ||
        !info.has_bom ||
        !document_equals(&document, utf8_bom + 3U,
                         sizeof(utf8_bom) - 3U) ||
        tedit_file_save(&document, &info, false, error, sizeof(error)) !=
        TEDIT_FILE_OK ||
        tedit_file_load(bom_path, NULL, &document, &info,
                         error, sizeof(error)) != TEDIT_FILE_OK ||
        !info.has_bom) goto destroy;
#if TEDIT_HAVE_ICONV
    if (tedit_file_load(legacy_path, "ISO-8859-1", &document, &info,
                         error, sizeof(error)) != TEDIT_FILE_OK ||
        !tedit_document_insert(&document, document.length, emoji,
                                sizeof(emoji)) ||
        tedit_file_save(&document, &info, false, error, sizeof(error)) !=
        TEDIT_FILE_ENCODING_ERROR) goto destroy;
#else
    if (tedit_file_load(legacy_path, "ISO-8859-1", &document, &info,
                         error, sizeof(error)) != TEDIT_FILE_ENCODING_ERROR ||
        strstr(error, "unavailable") == NULL) goto destroy;
#endif
    {
        const char *previous = getenv("XDG_STATE_HOME");
        char *saved = previous != NULL ? strdup(previous) : NULL;
        char recovery[256];
        bool extra;
        (void)snprintf(recovery, sizeof(recovery), "%s/state/tedit/recovery", directory);
        extra = test_file_recovery(directory) && test_file_save_strategies(directory, recovery);
        if (saved != NULL) (void)setenv("XDG_STATE_HOME", saved, 1);
        else (void)unsetenv("XDG_STATE_HOME");
        free(saved);
        if (!extra) goto destroy;
    }
    ok = true;
destroy:
    tedit_document_destroy(&document);
cleanup:
    (void)nftw(directory, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
    return ok;
}
