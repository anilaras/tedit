#include <errno.h>
#include "tuicon/file.h"

#include <errno.h>
#include <fcntl.h>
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

static bool document_equals(const TuiconDocument *document, const uint8_t *data, size_t length) {
    uint8_t copy[128];
    return length <= sizeof(copy) && document->length == length &&
           tuicon_document_copy(document, 0U, copy, length) == length &&
           memcmp(copy, data, length) == 0;
}

bool test_file(void) {
    char directory[] = "/tmp/tuicon-file-test-XXXXXX";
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
#if TUICON_HAVE_ICONV
    static const uint8_t emoji[] = { 0xf0U, 0x9fU, 0x98U, 0x80U };
#endif
    TuiconDocument document;
    TuiconFileInfo info;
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
        symlink(utf8_path, symlink_path) != 0) { fprintf(stderr, "failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto cleanup; }
    tuicon_document_init(&document, 4096U, 2048U);
    if (tuicon_file_load(utf8_path, NULL, &document, &info, error, sizeof(error)) != TUICON_FILE_OK ||
        info.is_binary || strcmp(info.encoding, "UTF-8") != 0 ||
        !document_equals(&document, utf8, sizeof(utf8) - 1U)) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    if (!tuicon_document_insert(&document, document.length, &mark, 1U) ||
        tuicon_file_save(&document, &info, false, error, sizeof(error)) != TUICON_FILE_OK ||
        tuicon_document_is_dirty(&document)) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    if (!create_file(utf8_path, (const uint8_t *)"external\n", 9U) ||
        !tuicon_document_insert(&document, document.length, &mark, 1U) ||
        tuicon_file_save(&document, &info, false, error, sizeof(error)) !=
        TUICON_FILE_CONFLICT ||
        tuicon_file_save(&document, &info, true, error, sizeof(error)) !=
        TUICON_FILE_OK) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    if (tuicon_file_load(utf16_path, NULL, &document, &info, error, sizeof(error)) != TUICON_FILE_OK ||
        info.encoding_kind != TUICON_FILE_ENCODING_UTF16_LE || !info.has_bom ||
        !document_equals(&document, (const uint8_t *)"A\n", 2U)) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    if (!tuicon_document_insert(&document, document.length, &mark, 1U) ||
        tuicon_file_save(&document, &info, false, error, sizeof(error)) != TUICON_FILE_OK) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    if (tuicon_file_load(utf16_path, NULL, &document, &info, error,
                         sizeof(error)) != TUICON_FILE_OK ||
        !document_equals(&document, (const uint8_t *)"A\n!", 3U)) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    if (tuicon_file_load(binary_path, NULL, &document, &info, error, sizeof(error)) != TUICON_FILE_OK ||
        !info.is_binary || !document_equals(&document, binary, sizeof(binary))) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    if (tuicon_file_prepare_new(new_path, &info, error, sizeof(error)) != TUICON_FILE_OK ||
        !tuicon_document_set(&document, (const uint8_t *)"new\n", 4U) ||
        tuicon_file_save(&document, &info, false, error, sizeof(error)) != TUICON_FILE_OK) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    if (tuicon_file_load(symlink_path, NULL, &document, &info, error,
                         sizeof(error)) != TUICON_FILE_OK ||
        !tuicon_document_insert(&document, document.length, &mark, 1U) ||
        tuicon_file_save(&document, &info, false, error, sizeof(error)) !=
        TUICON_FILE_OK) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    {
        struct stat link_status;
        if (lstat(symlink_path, &link_status) != 0 ||
            !S_ISLNK(link_status.st_mode)) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    }
    if (tuicon_file_load(mixed_path, NULL, &document, &info,
                         error, sizeof(error)) != TUICON_FILE_OK ||
        !document_equals(&document, mixed, sizeof(mixed) - 1U) ||
        tuicon_file_save(&document, &info, false, error, sizeof(error)) !=
        TUICON_FILE_OK ||
        tuicon_file_load(mixed_path, NULL, &document, &info,
                         error, sizeof(error)) != TUICON_FILE_OK ||
        !document_equals(&document, mixed, sizeof(mixed) - 1U)) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
    if (tuicon_file_load(bom_path, NULL, &document, &info,
                         error, sizeof(error)) != TUICON_FILE_OK ||
        !info.has_bom ||
        !document_equals(&document, utf8_bom + 3U,
                         sizeof(utf8_bom) - 3U) ||
        tuicon_file_save(&document, &info, false, error, sizeof(error)) !=
        TUICON_FILE_OK ||
        tuicon_file_load(bom_path, NULL, &document, &info,
                         error, sizeof(error)) != TUICON_FILE_OK ||
        !info.has_bom) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
#if TUICON_HAVE_ICONV
    if (tuicon_file_load(legacy_path, "ISO-8859-1", &document, &info,
                         error, sizeof(error)) != TUICON_FILE_OK ||
        !tuicon_document_insert(&document, document.length, emoji,
                                sizeof(emoji)) ||
        tuicon_file_save(&document, &info, false, error, sizeof(error)) !=
        TUICON_FILE_ENCODING_ERROR) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
#else
    if (tuicon_file_load(legacy_path, "ISO-8859-1", &document, &info,
                         error, sizeof(error)) != TUICON_FILE_ENCODING_ERROR ||
        strstr(error, "unavailable") == NULL) { fprintf(stderr, "FILE failure line %d errno=%d error=%s\n", __LINE__, errno, error); goto destroy; }
#endif
    ok = true;
destroy:
    tuicon_document_destroy(&document);
cleanup:
    (void)unlink(utf8_path); (void)unlink(utf16_path); (void)unlink(binary_path);
    (void)unlink(new_path); (void)unlink(symlink_path); (void)unlink(legacy_path);
    (void)unlink(mixed_path); (void)unlink(bom_path);
    (void)rmdir(directory);
    return ok;
}
