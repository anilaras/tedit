#include "tuicon/plugin_trust.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    TUICON_PLUGIN_TRUST_MAX_BYTES = 1024U * 1024U,
    TUICON_PLUGIN_REGISTRY_MAX_PATHS = 16
};

static void tuicon_plugin_trust_error(char *error, size_t capacity,
                                      const char *message) {
    if (error != NULL && capacity > 0U) {
        (void)snprintf(error, capacity, "%s", message);
    }
}

static bool tuicon_plugin_trust_directory(char *directory, size_t capacity,
                                          char *error, size_t error_capacity) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char base[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    int result;
    struct stat status;
    if (xdg != NULL && xdg[0] == '/') {
        result = snprintf(base, sizeof(base), "%s", xdg);
    } else if (home != NULL && home[0] == '/') {
        result = snprintf(base, sizeof(base), "%s/.config", home);
        if (result < 0 || (size_t)result >= sizeof(base)) {
            tuicon_plugin_trust_error(error, error_capacity,
                                      "Configuration directory path is too long.");
            return false;
        }
        if (mkdir(base, 0700) != 0 && errno != EEXIST) {
            tuicon_plugin_trust_error(error, error_capacity,
                                      "Cannot create the configuration directory.");
            return false;
        }
    } else {
        tuicon_plugin_trust_error(error, error_capacity,
                                  "HOME or XDG_CONFIG_HOME is not an absolute path.");
        return false;
    }
    if (result < 0 || (size_t)result >= sizeof(base) ||
        lstat(base, &status) != 0 || !S_ISDIR(status.st_mode)) {
        tuicon_plugin_trust_error(error, error_capacity,
                                  "Configuration directory is not a safe directory.");
        return false;
    }
    result = snprintf(directory, capacity, "%s/tuicon", base);
    if (result < 0 || (size_t)result >= capacity) {
        tuicon_plugin_trust_error(error, error_capacity,
                                  "TUICON configuration path is too long.");
        return false;
    }
    if (mkdir(directory, 0700) != 0 && errno != EEXIST) {
        tuicon_plugin_trust_error(error, error_capacity,
                                  "Cannot create the TUICON configuration directory.");
        return false;
    }
    if (lstat(directory, &status) != 0 || !S_ISDIR(status.st_mode) ||
        status.st_uid != getuid() || (status.st_mode & 0077U) != 0U) {
        tuicon_plugin_trust_error(error, error_capacity,
                                  "TUICON configuration directory must be private and user-owned.");
        return false;
    }
    return true;
}

static bool tuicon_plugin_trust_record(const TuiconSyntaxPluginIdentity *identity,
                                       char *record, size_t capacity,
                                       size_t *length, char *error,
                                       size_t error_capacity) {
    int result;
    if (identity == NULL || strchr(identity->real_path, '\n') != NULL ||
        strchr(identity->real_path, '\r') != NULL ||
        strchr(identity->real_path, '\t') != NULL) {
        tuicon_plugin_trust_error(error, error_capacity,
                                  "Plugin path cannot be persisted safely.");
        return false;
    }
    result = snprintf(record, capacity,
                      "v1\t%llu\t%llu\t%llu\t%lld\t%lld\t%s\n",
                      (unsigned long long)identity->device,
                      (unsigned long long)identity->inode,
                      (unsigned long long)identity->size,
                      (long long)identity->mtime_seconds,
                      (long long)identity->mtime_nanoseconds,
                      identity->real_path);
    if (result < 0 || (size_t)result >= capacity) {
        tuicon_plugin_trust_error(error, error_capacity,
                                  "Plugin trust record is too long.");
        return false;
    }
    *length = (size_t)result;
    return true;
}

static bool tuicon_plugin_trust_read(const char *path, uint8_t **data, size_t *length,
                                     char *error, size_t error_capacity) {
    struct stat status;
    uint8_t *buffer;
    size_t offset = 0U;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0 && errno == ENOENT) {
        *data = NULL; *length = 0U; return true;
    }
    if (fd < 0 || fstat(fd, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_uid != getuid() || status.st_size < 0 ||
        (uintmax_t)status.st_size > TUICON_PLUGIN_TRUST_MAX_BYTES) {
        if (fd >= 0) (void)close(fd);
        tuicon_plugin_trust_error(error, error_capacity,
                                  "Plugin trust store is unsafe or too large.");
        return false;
    }
    buffer = malloc((size_t)status.st_size);
    if (buffer == NULL && status.st_size != 0) {
        (void)close(fd);
        tuicon_plugin_trust_error(error, error_capacity,
                                  "Cannot allocate plugin trust store.");
        return false;
    }
    while (offset < (size_t)status.st_size) {
        ssize_t count = read(fd, buffer + offset, (size_t)status.st_size - offset);
        if (count > 0) offset += (size_t)count;
        else if (count < 0 && errno == EINTR) continue;
        else {
            free(buffer); (void)close(fd);
            tuicon_plugin_trust_error(error, error_capacity,
                                      "Cannot read plugin trust store.");
            return false;
        }
    }
    (void)close(fd);
    *data = buffer; *length = offset;
    return true;
}

static bool tuicon_plugin_trust_has_record(const uint8_t *data, size_t length,
                                           const char *record, size_t record_length) {
    size_t offset;
    if (record_length > length) return false;
    for (offset = 0U; offset <= length - record_length; offset++) {
        if ((offset == 0U || data[offset - 1U] == (uint8_t)'\n') &&
            memcmp(data + offset, record, record_length) == 0) return true;
    }
    return false;
}

bool tuicon_plugin_trust_contains(const TuiconSyntaxPluginIdentity *identity,
                                  bool *trusted, char *error, size_t error_capacity) {
    char directory[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char path[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char record[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY + 160U];
    uint8_t *data = NULL;
    size_t length = 0U, record_length;
    int result;
    if (trusted == NULL ||
        !tuicon_plugin_trust_record(identity, record, sizeof(record),
                                    &record_length, error, error_capacity) ||
        !tuicon_plugin_trust_directory(directory, sizeof(directory),
                                       error, error_capacity)) return false;
    result = snprintf(path, sizeof(path), "%s/trusted-plugins", directory);
    if (result < 0 || (size_t)result >= sizeof(path) ||
        !tuicon_plugin_trust_read(path, &data, &length, error, error_capacity)) return false;
    *trusted = tuicon_plugin_trust_has_record(data, length, record, record_length);
    free(data);
    return true;
}

static bool tuicon_plugin_trust_write_all(int fd, const uint8_t *data, size_t length) {
    while (length > 0U) {
        ssize_t count = write(fd, data, length);
        if (count > 0) {
            data += (size_t)count; length -= (size_t)count;
        } else if (count < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

bool tuicon_plugin_trust_add(const TuiconSyntaxPluginIdentity *identity,
                             char *error, size_t error_capacity) {
    char directory[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char path[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char temporary[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char record[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY + 160U];
    uint8_t *data = NULL;
    size_t length = 0U, record_length;
    int fd = -1, directory_fd = -1, result;
    bool ok = false;
    if (!tuicon_plugin_trust_record(identity, record, sizeof(record),
                                    &record_length, error, error_capacity) ||
        !tuicon_plugin_trust_directory(directory, sizeof(directory),
                                       error, error_capacity)) return false;
    result = snprintf(path, sizeof(path), "%s/trusted-plugins", directory);
    if (result < 0 || (size_t)result >= sizeof(path) ||
        !tuicon_plugin_trust_read(path, &data, &length, error, error_capacity)) goto done;
    if (tuicon_plugin_trust_has_record(data, length, record, record_length)) {
        ok = true; goto done;
    }
    if (length > TUICON_PLUGIN_TRUST_MAX_BYTES - record_length) {
        tuicon_plugin_trust_error(error, error_capacity,
                                  "Plugin trust store size limit reached.");
        goto done;
    }
    result = snprintf(temporary, sizeof(temporary),
                      "%s/.trusted-plugins-XXXXXX", directory);
    if (result < 0 || (size_t)result >= sizeof(temporary)) goto done;
    fd = mkstemp(temporary);
    if (fd < 0 || fchmod(fd, 0600) != 0 ||
        !tuicon_plugin_trust_write_all(fd, data, length) ||
        !tuicon_plugin_trust_write_all(fd, (const uint8_t *)record, record_length) ||
        fsync(fd) != 0 || close(fd) != 0) {
        if (fd >= 0) (void)close(fd);
        fd = -1; (void)unlink(temporary);
        tuicon_plugin_trust_error(error, error_capacity,
                                  "Cannot write plugin trust store.");
        goto done;
    }
    fd = -1;
    if (rename(temporary, path) != 0) {
        (void)unlink(temporary);
        tuicon_plugin_trust_error(error, error_capacity,
                                  "Cannot replace plugin trust store.");
        goto done;
    }
    directory_fd = open(directory, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    if (directory_fd < 0 || fsync(directory_fd) != 0) {
        tuicon_plugin_trust_error(error, error_capacity,
                                  "Cannot synchronize plugin trust directory.");
        goto done;
    }
    ok = true;
done:
    if (fd >= 0) (void)close(fd);
    if (directory_fd >= 0) (void)close(directory_fd);
    free(data);
    return ok;
}

static bool tuicon_plugin_registry_parse(
    const uint8_t *data, size_t length,
    char (*paths)[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY], size_t path_capacity,
    size_t *path_count, char *error, size_t error_capacity) {
    size_t offset = 0U;
    size_t count = 0U;
    while (offset < length) {
        size_t end = offset;
        size_t path_length;
        size_t index;
        bool duplicate = false;
        while (end < length && data[end] != (uint8_t)'\n') end++;
        if (end == length) {
            tuicon_plugin_trust_error(
                error, error_capacity,
                "Persistent plugin registry has a truncated record.");
            return false;
        }
        path_length = end - offset;
        if (path_length == 0U ||
            path_length >= TUICON_SYNTAX_PLUGIN_PATH_CAPACITY ||
            data[offset] != (uint8_t)'/') {
            tuicon_plugin_trust_error(
                error, error_capacity,
                "Persistent plugin registry contains an invalid path.");
            return false;
        }
        for (index = 0U; index < path_length; index++) {
            if (data[offset + index] == 0U ||
                data[offset + index] == (uint8_t)'\r' ||
                data[offset + index] == (uint8_t)'\t') {
                tuicon_plugin_trust_error(
                    error, error_capacity,
                    "Persistent plugin registry contains unsafe data.");
                return false;
            }
        }
        for (index = 0U; index < count; index++) {
            if (strlen(paths[index]) == path_length &&
                memcmp(paths[index], data + offset, path_length) == 0) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            if (count >= path_capacity) {
                tuicon_plugin_trust_error(
                    error, error_capacity,
                    "Persistent plugin registry exceeds the plugin limit.");
                return false;
            }
            memcpy(paths[count], data + offset, path_length);
            paths[count][path_length] = '\0';
            count++;
        }
        offset = end < length ? end + 1U : end;
    }
    *path_count = count;
    return true;
}

bool tuicon_plugin_registry_list(
    char (*paths)[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY], size_t path_capacity,
    size_t *path_count, char *error, size_t error_capacity) {
    char directory[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char path[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    uint8_t *data = NULL;
    size_t length = 0U;
    int result;
    bool ok;
    if (paths == NULL || path_count == NULL || path_capacity == 0U) {
        tuicon_plugin_trust_error(
            error, error_capacity,
            "Persistent plugin registry output is invalid.");
        return false;
    }
    *path_count = 0U;
    if (!tuicon_plugin_trust_directory(
            directory, sizeof(directory), error, error_capacity)) {
        return false;
    }
    result = snprintf(path, sizeof(path), "%s/enabled-plugins", directory);
    if (result < 0 || (size_t)result >= sizeof(path) ||
        !tuicon_plugin_trust_read(
            path, &data, &length, error, error_capacity)) {
        return false;
    }
    ok = tuicon_plugin_registry_parse(
        data, length, paths, path_capacity, path_count,
        error, error_capacity);
    free(data);
    return ok;
}

bool tuicon_plugin_registry_add(const TuiconSyntaxPluginIdentity *identity,
                                char *error, size_t error_capacity) {
    char directory[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char path[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char temporary[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char paths[TUICON_PLUGIN_REGISTRY_MAX_PATHS]
              [TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    uint8_t *data = NULL;
    size_t length = 0U;
    size_t path_count = 0U;
    size_t index;
    size_t record_length;
    int fd = -1;
    int directory_fd = -1;
    int result;
    bool ok = false;
    if (identity == NULL || identity->real_path[0] != '/' ||
        strchr(identity->real_path, '\n') != NULL ||
        strchr(identity->real_path, '\r') != NULL ||
        strchr(identity->real_path, '\t') != NULL) {
        tuicon_plugin_trust_error(
            error, error_capacity,
            "Plugin path cannot be enabled persistently.");
        return false;
    }
    record_length = strlen(identity->real_path) + 1U;
    if (!tuicon_plugin_trust_directory(
            directory, sizeof(directory), error, error_capacity)) {
        return false;
    }
    result = snprintf(path, sizeof(path), "%s/enabled-plugins", directory);
    if (result < 0 || (size_t)result >= sizeof(path) ||
        !tuicon_plugin_trust_read(
            path, &data, &length, error, error_capacity) ||
        !tuicon_plugin_registry_parse(
            data, length, paths, TUICON_PLUGIN_REGISTRY_MAX_PATHS,
            &path_count, error, error_capacity)) {
        goto done;
    }
    for (index = 0U; index < path_count; index++) {
        if (strcmp(paths[index], identity->real_path) == 0) {
            ok = true;
            goto done;
        }
    }
    if (path_count >= TUICON_PLUGIN_REGISTRY_MAX_PATHS ||
        length > TUICON_PLUGIN_TRUST_MAX_BYTES - record_length) {
        tuicon_plugin_trust_error(
            error, error_capacity,
            "Persistent plugin registry limit reached.");
        goto done;
    }
    result = snprintf(
        temporary, sizeof(temporary),
        "%s/.enabled-plugins-XXXXXX", directory);
    if (result < 0 || (size_t)result >= sizeof(temporary)) goto done;
    fd = mkstemp(temporary);
    if (fd < 0 || fchmod(fd, 0600) != 0 ||
        !tuicon_plugin_trust_write_all(fd, data, length) ||
        !tuicon_plugin_trust_write_all(
            fd, (const uint8_t *)identity->real_path,
            record_length - 1U) ||
        !tuicon_plugin_trust_write_all(
            fd, (const uint8_t *)"\n", 1U) ||
        fsync(fd) != 0 || close(fd) != 0) {
        if (fd >= 0) (void)close(fd);
        fd = -1;
        (void)unlink(temporary);
        tuicon_plugin_trust_error(
            error, error_capacity,
            "Cannot write persistent plugin registry.");
        goto done;
    }
    fd = -1;
    if (rename(temporary, path) != 0) {
        (void)unlink(temporary);
        tuicon_plugin_trust_error(
            error, error_capacity,
            "Cannot replace persistent plugin registry.");
        goto done;
    }
    directory_fd = open(
        directory, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    if (directory_fd < 0 || fsync(directory_fd) != 0) {
        tuicon_plugin_trust_error(
            error, error_capacity,
            "Cannot synchronize persistent plugin registry.");
        goto done;
    }
    ok = true;
done:
    if (fd >= 0) (void)close(fd);
    if (directory_fd >= 0) (void)close(directory_fd);
    free(data);
    return ok;
}
