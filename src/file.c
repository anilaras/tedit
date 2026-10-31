#include "tedit/file.h"
#include "tedit/unicode.h"
#include "tedit/util.h"

#include <errno.h>
#include <fcntl.h>
#if TEDIT_HAVE_ICONV
#include <iconv.h>
#endif
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void tedit_file_error(char *error, size_t capacity, const char *prefix) {
    tedit_error_message(error, capacity, prefix, errno);
}

void tedit_file_info_init(TeditFileInfo *info) {
    if (info == NULL) return;
    memset(info, 0, sizeof(*info));
    info->encoding_kind = TEDIT_FILE_ENCODING_UTF8;
    (void)snprintf(info->encoding, sizeof(info->encoding), "UTF-8");
    info->mode = 0600;
}

static bool tedit_file_copy_path(char destination[TEDIT_FILE_PATH_CAPACITY], const char *source) {
    size_t length;
    if (source == NULL) return false;
    length = strlen(source);
    if (length == 0U || length >= TEDIT_FILE_PATH_CAPACITY) return false;
    memcpy(destination, source, length + 1U);
    return true;
}

static bool tedit_file_absolute_new_path(const char *path,
                                          char destination[TEDIT_FILE_PATH_CAPACITY]) {
#ifdef _WIN32
    return tedit_win_fullpath(path, destination, TEDIT_FILE_PATH_CAPACITY) != NULL;
#else
    char current[TEDIT_FILE_PATH_CAPACITY];
    int result;
    if (path == NULL || path[0] == '\0') return false;
    if (path[0] == '/') return tedit_file_copy_path(destination, path);
    if (getcwd(current, sizeof(current)) == NULL) return false;
    result = snprintf(destination, TEDIT_FILE_PATH_CAPACITY, "%s/%s", current, path);
    return result >= 0 && (size_t)result < TEDIT_FILE_PATH_CAPACITY;
#endif
}

static bool tedit_file_read_all(int fd, size_t length, uint8_t **data) {
    uint8_t *buffer = NULL;
    size_t offset = 0U;
    if (length > 0U) {
        buffer = malloc(length);
        if (buffer == NULL) return false;
    }
    while (offset < length) {
        ssize_t count = read(fd, buffer + offset, length - offset);
        if (count > 0) offset += (size_t)count;
        else if (count < 0 && errno == EINTR) continue;
        else { free(buffer); return false; }
    }
    *data = buffer;
    return true;
}

static bool tedit_file_text_controls_ok(const uint8_t *data, size_t length) {
    size_t controls = 0U, index;
    for (index = 0U; index < length; index++) {
        uint8_t byte = data[index];
        if (byte == 0U) return false;
        if ((byte < 0x20U && byte != (uint8_t)'\t' && byte != (uint8_t)'\n' &&
             byte != (uint8_t)'\r' && byte != (uint8_t)'\f') || byte == 0x7fU) controls++;
    }
    return controls == 0U || controls <= length / 100U;
}

static bool tedit_file_append_utf8(uint8_t **output, size_t *length, size_t *capacity,
                                    uint32_t value, size_t maximum) {
    uint8_t encoded[4];
    size_t encoded_length = tedit_utf8_encode(value, encoded), needed, next;
    uint8_t *grown;
    if (encoded_length == 0U || *length > SIZE_MAX - encoded_length) return false;
    needed = *length + encoded_length;
    if (needed > maximum) return false;
    if (needed > *capacity) {
        next = *capacity > 0U ? *capacity : 256U;
        while (next < needed) {
            if (next > maximum / 2U) { next = maximum; break; }
            next *= 2U;
        }
        grown = realloc(*output, next);
        if (grown == NULL) return false;
        *output = grown; *capacity = next;
    }
    memcpy(*output + *length, encoded, encoded_length); *length = needed;
    return true;
}

static bool tedit_file_decode_utf16(const uint8_t *input, size_t input_length, bool little_endian,
                                     size_t maximum, uint8_t **output, size_t *output_length) {
    uint8_t *decoded = NULL;
    size_t decoded_length = 0U, decoded_capacity = 0U, index = 0U;
    if ((input_length & 1U) != 0U) return false;
    while (index < input_length) {
        uint16_t first = (uint16_t)(little_endian ?
            (uint16_t)((uint16_t)input[index] | (uint16_t)((uint16_t)input[index + 1U] << 8U)) :
            (uint16_t)((uint16_t)((uint16_t)input[index] << 8U) | (uint16_t)input[index + 1U]));
        uint32_t value = first;
        index += 2U;
        if (first >= 0xd800U && first <= 0xdbffU) {
            uint16_t second;
            if (index + 1U >= input_length) { free(decoded); return false; }
            second = (uint16_t)(little_endian ?
                (uint16_t)((uint16_t)input[index] | (uint16_t)((uint16_t)input[index + 1U] << 8U)) :
                (uint16_t)((uint16_t)((uint16_t)input[index] << 8U) | (uint16_t)input[index + 1U]));
            if (second < 0xdc00U || second > 0xdfffU) { free(decoded); return false; }
            value = 0x10000U + (((uint32_t)first - 0xd800U) << 10U) +
                    ((uint32_t)second - 0xdc00U);
            index += 2U;
        } else if (first >= 0xdc00U && first <= 0xdfffU) {
            free(decoded); return false;
        }
        if (!tedit_file_append_utf8(&decoded, &decoded_length, &decoded_capacity, value, maximum)) {
            free(decoded); return false;
        }
    }
    *output = decoded; *output_length = decoded_length;
    return true;
}

#if TEDIT_HAVE_ICONV
static bool tedit_file_iconv_convert(const char *to, const char *from,
                                      const uint8_t *input, size_t input_length, size_t maximum,
                                      uint8_t **output, size_t *output_length) {
    iconv_t converter;
    uint8_t *converted;
    char *input_pointer, *output_pointer;
    size_t input_left = input_length, output_left, capacity, result;
    if (to == NULL || from == NULL || output == NULL || output_length == NULL) return false;
    converter = iconv_open(to, from);
    if (converter == (iconv_t)-1) return false;
    capacity = input_length > 0U && input_length <= maximum / 4U ? input_length * 4U : maximum;
    if (capacity < 64U) capacity = maximum < 64U ? maximum : 64U;
    converted = capacity > 0U ? malloc(capacity) : NULL;
    if (capacity > 0U && converted == NULL) { (void)iconv_close(converter); return false; }
    input_pointer = (char *)(uintptr_t)input;
    output_pointer = (char *)converted; output_left = capacity;
    for (;;) {
        result = iconv(converter, input_length > 0U ? &input_pointer : NULL, &input_left,
                       &output_pointer, &output_left);
        if (result != (size_t)-1) break;
        if (errno != E2BIG || capacity >= maximum) {
            free(converted); (void)iconv_close(converter); return false;
        }
        {
            size_t used = capacity - output_left;
            size_t next = capacity > maximum / 2U ? maximum : capacity * 2U;
            uint8_t *grown = realloc(converted, next);
            if (grown == NULL) { free(converted); (void)iconv_close(converter); return false; }
            converted = grown; capacity = next;
            output_pointer = (char *)converted + used; output_left = capacity - used;
        }
    }
    *output_length = capacity - output_left;
    *output = converted;
    (void)iconv_close(converter);
    return true;
}
#endif

static void tedit_file_record_stat(TeditFileInfo *info, const struct stat *status) {
    info->device = (uint64_t)status->st_dev; info->inode = (uint64_t)status->st_ino; info->disk_size = status->st_size;
    info->modified = status->st_mtim; info->mode = status->st_mode & 07777U;
    info->read_only = access(info->real_path, W_OK) != 0;
}

static bool tedit_file_set_encoding(TeditFileInfo *info, TeditFileEncodingKind kind,
                                     const char *name, bool bom) {
    size_t length = strlen(name);
    if (length >= sizeof(info->encoding)) return false;
    memcpy(info->encoding, name, length + 1U);
    info->encoding_kind = kind; info->has_bom = bom; info->is_binary = kind == TEDIT_FILE_ENCODING_BINARY;
    return true;
}

TeditFileResult tedit_file_load(const char *path, const char *requested_encoding,
                                  TeditDocument *document, TeditFileInfo *info,
                                  char *error, size_t error_capacity) {
    char resolved[TEDIT_FILE_PATH_CAPACITY];
    struct stat status;
    uint8_t *raw = NULL, *decoded = NULL;
    const uint8_t *content;
    size_t raw_length, decoded_length = 0U, content_length, skip = 0U;
    int fd;
    TeditFileEncodingKind kind = TEDIT_FILE_ENCODING_UTF8;
    const char *encoding_name = "UTF-8";
    bool bom = false;
    if (path == NULL || document == NULL || info == NULL) return TEDIT_FILE_INVALID;
    if (realpath(path, resolved) == NULL) {
        tedit_file_error(error, error_capacity, "Cannot resolve file path");
        return TEDIT_FILE_IO_ERROR;
    }
    fd = open(resolved, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) { tedit_file_error(error, error_capacity, "Cannot open file"); return TEDIT_FILE_IO_ERROR; }
    if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode)) {
        if (error != NULL && error_capacity > 0U) (void)snprintf(error, error_capacity, "Path is not a regular file.");
        (void)close(fd); return TEDIT_FILE_INVALID;
    }
    if (status.st_size < 0 || (uintmax_t)status.st_size > (uintmax_t)document->max_bytes) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity, "File exceeds the %zu-byte document limit.",
                           document->max_bytes);
        }
        (void)close(fd); return TEDIT_FILE_TOO_LARGE;
    }
    raw_length = (size_t)status.st_size;
    if (!tedit_file_read_all(fd, raw_length, &raw)) {
        tedit_file_error(error, error_capacity, "Cannot read file"); (void)close(fd);
        return TEDIT_FILE_IO_ERROR;
    }
    (void)close(fd);
    if (requested_encoding != NULL && requested_encoding[0] != '\0') {
        encoding_name = requested_encoding;
        if (strcmp(requested_encoding, "binary") == 0) kind = TEDIT_FILE_ENCODING_BINARY;
        else if (strcmp(requested_encoding, "UTF-8") == 0 ||
                 strcmp(requested_encoding, "utf-8") == 0) kind = TEDIT_FILE_ENCODING_UTF8;
        else if (strcmp(requested_encoding, "UTF-16LE") == 0 ||
                 strcmp(requested_encoding, "utf-16le") == 0) kind = TEDIT_FILE_ENCODING_UTF16_LE;
        else if (strcmp(requested_encoding, "UTF-16BE") == 0 ||
                 strcmp(requested_encoding, "utf-16be") == 0) kind = TEDIT_FILE_ENCODING_UTF16_BE;
        else kind = TEDIT_FILE_ENCODING_ICONV;
    } else if (raw_length >= 3U && memcmp(raw, "\xef\xbb\xbf", 3U) == 0) {
        kind = TEDIT_FILE_ENCODING_UTF8; encoding_name = "UTF-8"; skip = 3U; bom = true;
    } else if (raw_length >= 2U && raw[0] == 0xffU && raw[1] == 0xfeU) {
        kind = TEDIT_FILE_ENCODING_UTF16_LE; encoding_name = "UTF-16LE"; skip = 2U; bom = true;
    } else if (raw_length >= 2U && raw[0] == 0xfeU && raw[1] == 0xffU) {
        kind = TEDIT_FILE_ENCODING_UTF16_BE; encoding_name = "UTF-16BE"; skip = 2U; bom = true;
    } else if (tedit_utf8_validate(raw, raw_length) && tedit_file_text_controls_ok(raw, raw_length)) {
        kind = TEDIT_FILE_ENCODING_UTF8; encoding_name = "UTF-8";
    } else if (!tedit_file_text_controls_ok(raw, raw_length)) {
        kind = TEDIT_FILE_ENCODING_BINARY; encoding_name = "binary";
    } else {
        free(raw);
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Text encoding is ambiguous; choose an encoding before opening.");
        }
        return TEDIT_FILE_NEEDS_ENCODING;
    }
    if (kind == TEDIT_FILE_ENCODING_UTF8) {
        content = raw + skip; content_length = raw_length - skip;
        if (!tedit_utf8_validate(content, content_length)) {
            free(raw);
            if (error != NULL && error_capacity > 0U) (void)snprintf(error, error_capacity, "File is not valid UTF-8.");
            return TEDIT_FILE_ENCODING_ERROR;
        }
    } else if (kind == TEDIT_FILE_ENCODING_UTF16_LE || kind == TEDIT_FILE_ENCODING_UTF16_BE) {
        if (!tedit_file_decode_utf16(raw + skip, raw_length - skip,
                                      kind == TEDIT_FILE_ENCODING_UTF16_LE, document->max_bytes,
                                      &decoded, &decoded_length)) {
            free(raw);
            if (error != NULL && error_capacity > 0U) (void)snprintf(error, error_capacity, "Invalid UTF-16 file.");
            return TEDIT_FILE_ENCODING_ERROR;
        }
        content = decoded; content_length = decoded_length;
    } else if (kind == TEDIT_FILE_ENCODING_ICONV) {
#if !TEDIT_HAVE_ICONV
        free(raw);
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Legacy encoding support is unavailable in this build.");
        }
        return TEDIT_FILE_ENCODING_ERROR;
#else
        if (!tedit_file_iconv_convert("UTF-8", encoding_name, raw, raw_length,
                                       document->max_bytes, &decoded, &decoded_length) ||
            !tedit_utf8_validate(decoded, decoded_length)) {
            free(raw); free(decoded);
            if (error != NULL && error_capacity > 0U) {
                (void)snprintf(error, error_capacity, "Cannot decode file as %.48s.", encoding_name);
            }
            return TEDIT_FILE_ENCODING_ERROR;
        }
        content = decoded; content_length = decoded_length;
#endif
    } else {
        content = raw; content_length = raw_length;
    }
    if (!tedit_document_set(document, content, content_length)) {
        free(raw); free(decoded);
        if (error != NULL && error_capacity > 0U) (void)snprintf(error, error_capacity, "Cannot allocate document.");
        return TEDIT_FILE_TOO_LARGE;
    }
    tedit_file_info_init(info);
    if (!tedit_file_copy_path(info->display_path, path) ||
        !tedit_file_copy_path(info->real_path, resolved) ||
        !tedit_file_set_encoding(info, kind, encoding_name, bom)) {
        free(raw); free(decoded); return TEDIT_FILE_INVALID;
    }
    info->has_path = true; info->existed = true; tedit_file_record_stat(info, &status);
    tedit_document_mark_clean(document);
    free(raw); free(decoded);
    return TEDIT_FILE_OK;
}

TeditFileResult tedit_file_prepare_new(const char *path, TeditFileInfo *info,
                                         char *error, size_t error_capacity) {
    struct stat status;
    char absolute[TEDIT_FILE_PATH_CAPACITY];
    if (path == NULL || info == NULL || !tedit_file_absolute_new_path(path, absolute)) {
        if (error != NULL && error_capacity > 0U) (void)snprintf(error, error_capacity, "Invalid new file path.");
        return TEDIT_FILE_INVALID;
    }
    if (lstat(absolute, &status) == 0) {
        if (error != NULL && error_capacity > 0U) (void)snprintf(error, error_capacity, "Path already exists.");
        return TEDIT_FILE_CONFLICT;
    }
    if (errno != ENOENT) {
        tedit_file_error(error, error_capacity, "Cannot inspect new file path");
        return TEDIT_FILE_IO_ERROR;
    }
    tedit_file_info_init(info);
    if (!tedit_file_copy_path(info->display_path, path) ||
        !tedit_file_copy_path(info->real_path, absolute)) return TEDIT_FILE_INVALID;
    info->has_path = true; info->existed = false;
    return TEDIT_FILE_OK;
}

TeditFileResult tedit_file_prepare_save_as(const char *path, TeditFileInfo *info,
                                             char *error, size_t error_capacity) {
    char resolved[TEDIT_FILE_PATH_CAPACITY];
    struct stat status;
    TeditFileInfo candidate;
    TeditFileResult result;
    if (path == NULL || info == NULL) return TEDIT_FILE_INVALID;
    if (lstat(path, &status) != 0) {
        if (errno != ENOENT) {
            tedit_file_error(error, error_capacity, "Cannot inspect save destination");
            return TEDIT_FILE_IO_ERROR;
        }
        return tedit_file_prepare_new(path, info, error, error_capacity);
    }
    if (realpath(path, resolved) == NULL || stat(resolved, &status) != 0 ||
        !S_ISREG(status.st_mode)) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity, "Save destination is not a regular file.");
        }
        return TEDIT_FILE_INVALID;
    }
    candidate = *info;
    if (!tedit_file_copy_path(candidate.display_path, path) ||
        !tedit_file_copy_path(candidate.real_path, resolved)) return TEDIT_FILE_INVALID;
    candidate.has_path = true; candidate.existed = true;
    tedit_file_record_stat(&candidate, &status);
    *info = candidate;
    result = TEDIT_FILE_CONFLICT;
    if (error != NULL && error_capacity > 0U) {
        (void)snprintf(error, error_capacity, "Destination exists; confirm overwrite.");
    }
    return result;
}

static bool tedit_file_encode_utf16(const uint8_t *input, size_t input_length, bool little_endian,
                                     bool bom, size_t maximum, uint8_t **output, size_t *output_length) {
    uint8_t *encoded;
    size_t capacity, used = 0U, offset = 0U;
    if (!tedit_size_multiply(input_length, 2U, &capacity) ||
        capacity > maximum || capacity > SIZE_MAX - 4U) return false;
    capacity += 4U;
    encoded = malloc(capacity);
    if (encoded == NULL) return false;
    if (bom) {
        encoded[used++] = little_endian ? 0xffU : 0xfeU;
        encoded[used++] = little_endian ? 0xfeU : 0xffU;
    }
    while (offset < input_length) {
        TeditUtf8Codepoint codepoint = tedit_utf8_decode(input + offset, input_length - offset);
        uint16_t first, second = 0U;
        unsigned units = 1U, unit;
        if (!codepoint.valid) { free(encoded); return false; }
        if (codepoint.value <= 0xffffU) first = (uint16_t)codepoint.value;
        else {
            uint32_t value = codepoint.value - 0x10000U;
            first = (uint16_t)(0xd800U + (value >> 10U));
            second = (uint16_t)(0xdc00U + (value & 0x3ffU));
            units = 2U;
        }
        for (unit = 0U; unit < units; unit++) {
            uint16_t value = unit == 0U ? first : second;
            if (used + 2U > capacity) { free(encoded); return false; }
            encoded[used++] = little_endian ? (uint8_t)value : (uint8_t)(value >> 8U);
            encoded[used++] = little_endian ? (uint8_t)(value >> 8U) : (uint8_t)value;
        }
        offset += codepoint.length;
    }
    *output = encoded; *output_length = used; return true;
}

static bool tedit_file_document_bytes(const TeditDocument *document, uint8_t **bytes) {
    uint8_t *copy = NULL;
    if (document->length > 0U) {
        copy = malloc(document->length);
        if (copy == NULL || tedit_document_copy(document, 0U, copy, document->length) != document->length) {
            free(copy); return false;
        }
    }
    *bytes = copy; return true;
}

static bool tedit_file_current_matches(const TeditFileInfo *info) {
    struct stat status;
    if (!info->existed) return lstat(info->real_path, &status) != 0 && errno == ENOENT;
    if (stat(info->real_path, &status) != 0) return false;
    return status.st_dev == info->device && status.st_ino == info->inode &&
           status.st_size == info->disk_size &&
           status.st_mtim.tv_sec == info->modified.tv_sec &&
           status.st_mtim.tv_nsec == info->modified.tv_nsec;
}

static bool tedit_file_write_all(int fd, const uint8_t *data, size_t length) {
    size_t offset = 0U;
    while (offset < length) {
        ssize_t count = write(fd, data + offset, length - offset);
        if (count > 0) offset += (size_t)count;
        else if (count < 0 && errno == EINTR) continue;
        else return false;
    }
    return true;
}

static bool tedit_file_parent(const char *path, char *directory, size_t directory_capacity) {
    const char *slash = strrchr(path, '/');
    size_t length;
    if (slash == NULL) return snprintf(directory, directory_capacity, ".") > 0;
    length = slash == path ? 1U : (size_t)(slash - path);
#ifdef _WIN32
    if (slash == path + 2 && path[1] == ':') length = 3U;
#endif
    if (length >= directory_capacity) return false;
    memcpy(directory, path, length); directory[length] = '\0'; return true;
}

TeditFileResult tedit_file_save(TeditDocument *document, TeditFileInfo *info,
                                  bool overwrite_conflict, char *error, size_t error_capacity) {
    uint8_t *utf8 = NULL, *encoded = NULL;
    const uint8_t *output;
    size_t output_length, encoded_length = 0U, prefix = 0U;
    size_t conversion_limit = 0U;
    char directory[TEDIT_FILE_PATH_CAPACITY], temporary[TEDIT_FILE_PATH_CAPACITY];
    struct stat status;
    int fd = -1, directory_fd = -1, result;
    bool ok = false;
    TeditFileResult failure = TEDIT_FILE_IO_ERROR;
    if (document == NULL || info == NULL || !info->has_path) return TEDIT_FILE_INVALID;
    temporary[0] = '\0';
    if (!overwrite_conflict && !tedit_file_current_matches(info)) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity, "File changed on disk; confirm overwrite, reload, or save as.");
        }
        return TEDIT_FILE_CONFLICT;
    }
    if (!tedit_file_document_bytes(document, &utf8)) return TEDIT_FILE_TOO_LARGE;
    output = utf8; output_length = document->length;
    if (info->encoding_kind == TEDIT_FILE_ENCODING_UTF8 && info->has_bom) {
        if (document->length > SIZE_MAX - 3U) { free(utf8); return TEDIT_FILE_TOO_LARGE; }
        encoded = malloc(document->length + 3U);
        if (encoded == NULL) { free(utf8); return TEDIT_FILE_TOO_LARGE; }
        memcpy(encoded, "\xef\xbb\xbf", 3U);
        if (document->length > 0U) memcpy(encoded + 3U, utf8, document->length);
        output = encoded; output_length = document->length + 3U;
    } else if (info->encoding_kind == TEDIT_FILE_ENCODING_UTF16_LE ||
               info->encoding_kind == TEDIT_FILE_ENCODING_UTF16_BE) {
        if (!tedit_size_multiply(document->length, 2U, &conversion_limit) ||
            conversion_limit > SIZE_MAX - 4U) {
            free(utf8); return TEDIT_FILE_TOO_LARGE;
        }
        conversion_limit += 4U;
        if (!tedit_file_encode_utf16(utf8, document->length,
                                      info->encoding_kind == TEDIT_FILE_ENCODING_UTF16_LE,
                                      info->has_bom, conversion_limit,
                                      &encoded, &encoded_length)) {
            free(utf8);
            if (error != NULL && error_capacity > 0U) (void)snprintf(error, error_capacity, "Cannot encode UTF-16.");
            return TEDIT_FILE_ENCODING_ERROR;
        }
        output = encoded; output_length = encoded_length;
    } else if (info->encoding_kind == TEDIT_FILE_ENCODING_ICONV) {
#if !TEDIT_HAVE_ICONV
        free(utf8);
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Legacy encoding support is unavailable in this build.");
        }
        return TEDIT_FILE_ENCODING_ERROR;
#else
        if (!tedit_size_multiply(document->length, 4U, &conversion_limit)) {
            free(utf8); return TEDIT_FILE_TOO_LARGE;
        }
        if (conversion_limit < 64U) conversion_limit = 64U;
        if (!tedit_file_iconv_convert(info->encoding, "UTF-8", utf8, document->length,
                                       conversion_limit, &encoded, &encoded_length)) {
            free(utf8);
            if (error != NULL && error_capacity > 0U) {
                (void)snprintf(error, error_capacity,
                               "Document contains characters not representable as %.48s.", info->encoding);
            }
            return TEDIT_FILE_ENCODING_ERROR;
        }
        output = encoded; output_length = encoded_length;
#endif
    }
    if (!tedit_file_parent(info->real_path, directory, sizeof(directory))) goto cleanup;
    result = snprintf(temporary, sizeof(temporary), "%s/.tedit-save-XXXXXX", directory);
    if (result < 0 || (size_t)result >= sizeof(temporary)) goto cleanup;
    fd = mkstemp(temporary);
    if (fd < 0) { tedit_file_error(error, error_capacity, "Cannot create temporary save file"); goto cleanup; }
#ifndef _WIN32
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
    if (fchmod(fd, info->existed ? info->mode : 0600) != 0 ||
        !tedit_file_write_all(fd, output + prefix, output_length - prefix) ||
        fsync(fd) != 0 || close(fd) != 0) {
        int saved = errno;
        (void)close(fd); fd = -1; errno = saved;
        tedit_file_error(error, error_capacity, "Cannot write file safely"); goto cleanup;
    }
    fd = -1;
    if (!overwrite_conflict && !tedit_file_current_matches(info)) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(
                error, error_capacity,
                "File changed while saving; confirm overwrite, reload, or save as.");
        }
        failure = TEDIT_FILE_CONFLICT;
        goto cleanup;
    }
    if (rename(temporary, info->real_path) != 0) {
        tedit_file_error(error, error_capacity, "Cannot replace destination file"); goto cleanup;
    }
    temporary[0] = '\0';
#ifndef _WIN32
#ifdef O_DIRECTORY
    directory_fd = open(directory, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
#else
    directory_fd = open(directory, O_RDONLY | O_CLOEXEC);
#endif
    if (directory_fd < 0) {
        tedit_file_error(error, error_capacity,
                          "File saved but directory synchronization failed");
        goto cleanup;
    }
    if (fsync(directory_fd) != 0) {
        (void)close(directory_fd); directory_fd = -1;
        tedit_file_error(error, error_capacity,
                          "File saved but directory synchronization failed");
        goto cleanup;
    }
    if (close(directory_fd) != 0) {
        directory_fd = -1;
        tedit_file_error(error, error_capacity,
                          "File saved but directory close failed");
        goto cleanup;
    }
    directory_fd = -1;
#endif
    if (stat(info->real_path, &status) != 0) {
        tedit_file_error(error, error_capacity, "File saved but metadata refresh failed"); goto cleanup;
    }
    info->existed = true; tedit_file_record_stat(info, &status);
    tedit_document_mark_clean(document); ok = true;
cleanup:
    if (fd >= 0) (void)close(fd);
    if (directory_fd >= 0) (void)close(directory_fd);
    if (!ok && temporary[0] != '\0') (void)unlink(temporary);
    free(utf8); free(encoded);
    return ok ? TEDIT_FILE_OK : failure;
}

bool tedit_file_is_path_like(const char *text) {
    const char *dot;
    if (text == NULL || text[0] == '\0') return false;
#ifdef _WIN32
    if (strchr(text, '\\') != NULL || (text[0] != '\0' && text[1] == ':')) return true;
#endif
    if (text[0] == '/' || text[0] == '.' || strchr(text, '/') != NULL) return true;
    dot = strrchr(text, '.');
    return dot != NULL && dot != text && dot[1] != '\0' && strchr(text, ' ') == NULL;
}

bool tedit_file_is_tty_device(const char *path) {
#ifdef _WIN32
    return tedit_win_com_name(path, NULL);
#else
    struct stat status;
    int fd;
    bool tty;
    if (path == NULL || stat(path, &status) != 0 || !S_ISCHR(status.st_mode)) return false;
    fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) return false;
    tty = isatty(fd) != 0;
    (void)close(fd);
    return tty;
#endif
}
