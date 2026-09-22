#ifndef TUICON_FILE_H
#define TUICON_FILE_H

#include "tuicon/document.h"

#include <stdbool.h>
#include <stddef.h>
#include <sys/stat.h>
#include <time.h>

enum {
    TUICON_FILE_PATH_CAPACITY = 4096,
    TUICON_FILE_ENCODING_CAPACITY = 64,
    TUICON_FILE_ERROR_CAPACITY = 256
};

typedef enum TuiconFileEncodingKind {
    TUICON_FILE_ENCODING_BINARY,
    TUICON_FILE_ENCODING_UTF8,
    TUICON_FILE_ENCODING_UTF16_LE,
    TUICON_FILE_ENCODING_UTF16_BE,
    TUICON_FILE_ENCODING_ICONV
} TuiconFileEncodingKind;

typedef enum TuiconFileResult {
    TUICON_FILE_OK,
    TUICON_FILE_NEEDS_ENCODING,
    TUICON_FILE_CONFLICT,
    TUICON_FILE_TOO_LARGE,
    TUICON_FILE_INVALID,
    TUICON_FILE_IO_ERROR,
    TUICON_FILE_ENCODING_ERROR
} TuiconFileResult;

typedef struct TuiconFileInfo {
    char display_path[TUICON_FILE_PATH_CAPACITY];
    char real_path[TUICON_FILE_PATH_CAPACITY];
    char encoding[TUICON_FILE_ENCODING_CAPACITY];
    TuiconFileEncodingKind encoding_kind;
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
} TuiconFileInfo;

void tuicon_file_info_init(TuiconFileInfo *info);
TuiconFileResult tuicon_file_load(const char *path, const char *requested_encoding,
                                  TuiconDocument *document, TuiconFileInfo *info,
                                  char *error, size_t error_capacity);
TuiconFileResult tuicon_file_prepare_new(const char *path, TuiconFileInfo *info,
                                         char *error, size_t error_capacity);
TuiconFileResult tuicon_file_prepare_save_as(const char *path, TuiconFileInfo *info,
                                             char *error, size_t error_capacity);
TuiconFileResult tuicon_file_save(TuiconDocument *document, TuiconFileInfo *info,
                                  bool overwrite_conflict, char *error, size_t error_capacity);
bool tuicon_file_is_path_like(const char *text);
bool tuicon_file_is_tty_device(const char *path);

#endif
