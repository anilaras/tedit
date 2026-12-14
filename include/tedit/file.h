#ifndef TEDIT_FILE_H
#define TEDIT_FILE_H

#include "tedit/document.h"

#include <stdbool.h>
#include <stddef.h>
#include <sys/stat.h>
#include <time.h>

enum {
    TEDIT_FILE_PATH_CAPACITY = 4096,
    TEDIT_FILE_ENCODING_CAPACITY = 64,
    TEDIT_FILE_ERROR_CAPACITY = 256
};

typedef enum TeditFileEncodingKind {
    TEDIT_FILE_ENCODING_BINARY,
    TEDIT_FILE_ENCODING_UTF8,
    TEDIT_FILE_ENCODING_UTF16_LE,
    TEDIT_FILE_ENCODING_UTF16_BE,
    TEDIT_FILE_ENCODING_ICONV
} TeditFileEncodingKind;

typedef enum TeditFileResult {
    TEDIT_FILE_OK,
    TEDIT_FILE_NEEDS_ENCODING,
    TEDIT_FILE_CONFLICT,
    TEDIT_FILE_TOO_LARGE,
    TEDIT_FILE_INVALID,
    TEDIT_FILE_IO_ERROR,
    TEDIT_FILE_ENCODING_ERROR
} TeditFileResult;

typedef struct TeditFileInfo {
    char display_path[TEDIT_FILE_PATH_CAPACITY];
    char real_path[TEDIT_FILE_PATH_CAPACITY];
    char encoding[TEDIT_FILE_ENCODING_CAPACITY];
    TeditFileEncodingKind encoding_kind;
    uint64_t device;
    uint64_t inode;
    int64_t disk_size;
    struct timespec modified;
    mode_t mode;
    bool has_path;
    bool existed;
    bool is_binary;
    bool has_bom;
    bool read_only;
} TeditFileInfo;

void tedit_file_info_init(TeditFileInfo *info);
TeditFileResult tedit_file_load(const char *path, const char *requested_encoding,
                                  TeditDocument *document, TeditFileInfo *info,
                                  char *error, size_t error_capacity);
TeditFileResult tedit_file_prepare_new(const char *path, TeditFileInfo *info,
                                         char *error, size_t error_capacity);
TeditFileResult tedit_file_prepare_save_as(const char *path, TeditFileInfo *info,
                                             char *error, size_t error_capacity);
TeditFileResult tedit_file_save(TeditDocument *document, TeditFileInfo *info,
                                  bool overwrite_conflict, char *error, size_t error_capacity);
bool tedit_file_is_path_like(const char *text);
/* Classifies by metadata only: the device is never opened (opening a serial
 * port can toggle DTR/RTS). */
bool tedit_file_is_tty_device(const char *path);

/*
 * Emergency recovery copies.  The directory is $XDG_STATE_HOME/tedit/recovery
 * (fallback $HOME/.local/state/tedit/recovery; %LOCALAPPDATA%\tedit\recovery
 * on Windows), created 0700 and required to be private to the current user.
 * Files are created 0600 with O_CREAT|O_EXCL|O_NOFOLLOW and named
 * <sanitized basename>.<UTC timestamp>.<pid>[-n].tedit-recovery.  The written
 * path is returned in `path`.  Contents are the editor's bytes (UTF-8 text or
 * raw HEX-editor bytes).  Only bounded local file I/O is performed.
 */
bool tedit_file_recovery_directory(char directory[TEDIT_FILE_PATH_CAPACITY],
                                    char *error, size_t error_capacity);
bool tedit_file_write_recovery(const uint8_t *data, size_t length, const char *original_path,
                                char path[TEDIT_FILE_PATH_CAPACITY], char *error, size_t error_capacity);
bool tedit_file_write_document_recovery(const TeditDocument *document, const TeditFileInfo *info,
                                         char path[TEDIT_FILE_PATH_CAPACITY],
                                         char *error, size_t error_capacity);

#endif
