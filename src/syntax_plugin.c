/* memfd_create() is a Linux extension; it is used only to load a private copy of a shared plugin file. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1
#endif

#include "tedit/syntax_plugin.h"

#ifndef TEDIT_HAVE_DLOPEN
#define TEDIT_HAVE_DLOPEN 0
#endif

#if TEDIT_HAVE_DLOPEN
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/mman.h>
#endif
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void tedit_syntax_plugin_error(char *error, size_t capacity,
                                       const char *message) {
    if (error != NULL && capacity > 0U) {
        (void)snprintf(error, capacity, "%s", message);
    }
}

static bool tedit_syntax_plugin_text_valid(const char *text, size_t capacity,
                                            bool required) {
    return text != NULL && (!required || text[0] != '\0') &&
           strnlen(text, capacity) < capacity;
}

#if TEDIT_HAVE_DLOPEN
static void tedit_syntax_plugin_copy(char *destination, size_t capacity,
                                      const char *source) {
    size_t length = strlen(source);
    if (length >= capacity) length = capacity - 1U;
    memcpy(destination, source, length);
    destination[length] = '\0';
}
#endif

bool tedit_syntax_plugin_inspect(const char *path, TeditSyntaxPluginIdentity *identity,
                                  char *error, size_t error_capacity) {
#if defined(_WIN32) && !TEDIT_HAVE_DLOPEN
    (void)path; (void)identity;
    tedit_syntax_plugin_error(error, error_capacity, "Native syntax plugins are disabled in this Windows build.");
    return false;
#else
    struct stat status;
    char *resolved;
    size_t path_length;
    if (path == NULL || path[0] == '\0' || identity == NULL) {
        tedit_syntax_plugin_error(error, error_capacity, "Plugin path is empty.");
        return false;
    }
    resolved = realpath(path, NULL);
    if (resolved == NULL) {
        tedit_syntax_plugin_error(error, error_capacity,
                                   "Cannot resolve the explicit plugin path.");
        return false;
    }
    path_length = strlen(resolved);
    if (path_length >= sizeof(identity->real_path) ||
        path_length < 3U || strcmp(resolved + path_length - 3U, ".so") != 0 ||
        stat(resolved, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_size < 0) {
        free(resolved);
        tedit_syntax_plugin_error(
            error, error_capacity,
            "Plugin must be a canonical regular file with a .so suffix.");
        return false;
    }
    memset(identity, 0, sizeof(*identity));
    memcpy(identity->real_path, resolved, path_length + 1U);
    identity->device = (uint64_t)status.st_dev;
    identity->inode = (uint64_t)status.st_ino;
    identity->size = (uint64_t)status.st_size;
    identity->mtime_seconds = (int64_t)status.st_mtim.tv_sec;
    identity->mtime_nanoseconds = (int64_t)status.st_mtim.tv_nsec;
    free(resolved);
    return true;
#endif
}

bool tedit_syntax_plugin_validate_descriptor(
    const TeditSyntaxPluginDescriptorV1 *descriptor, char *error, size_t error_capacity) {
    if (descriptor == NULL ||
        descriptor->abi_version != TEDIT_SYNTAX_PLUGIN_ABI_V1 ||
        descriptor->struct_size < sizeof(*descriptor)) {
        tedit_syntax_plugin_error(error, error_capacity,
                                   "Plugin ABI version or descriptor size is incompatible.");
        return false;
    }
    if (!tedit_syntax_plugin_text_valid(descriptor->id, TEDIT_SYNTAX_ID_CAPACITY, true) ||
        !tedit_syntax_plugin_text_valid(descriptor->name, TEDIT_SYNTAX_NAME_CAPACITY, true) ||
        !tedit_syntax_plugin_text_valid(descriptor->extensions,
                                         TEDIT_SYNTAX_PLUGIN_METADATA_CAPACITY, false) ||
        !tedit_syntax_plugin_text_valid(descriptor->filenames,
                                         TEDIT_SYNTAX_PLUGIN_METADATA_CAPACITY, false) ||
        !tedit_syntax_plugin_text_valid(descriptor->shebang, 128U, false) ||
        descriptor->max_line_bytes == 0U ||
        descriptor->max_line_bytes > TEDIT_SYNTAX_PLUGIN_MAX_LINE_BYTES ||
        descriptor->tokenize_line == NULL) {
        tedit_syntax_plugin_error(error, error_capacity,
                                   "Plugin metadata or tokenizer limits are invalid.");
        return false;
    }
    return true;
}

#if TEDIT_HAVE_DLOPEN
static bool tedit_syntax_plugin_identity_same(
    const TeditSyntaxPluginIdentity *left,
    const TeditSyntaxPluginIdentity *right) {
    return left->device == right->device && left->inode == right->inode &&
           left->size == right->size &&
           left->mtime_seconds == right->mtime_seconds &&
           left->mtime_nanoseconds == right->mtime_nanoseconds &&
           strcmp(left->real_path, right->real_path) == 0;
}
#endif

#if TEDIT_HAVE_DLOPEN
enum { TEDIT_SYNTAX_PLUGIN_MAX_COPY_BYTES = 64 * 1024 * 1024 };

static bool tedit_syntax_plugin_status_matches(const struct stat *status,
                                                const TeditSyntaxPluginIdentity *identity) {
    return S_ISREG(status->st_mode) && status->st_size >= 0 &&
           (uint64_t)status->st_dev == identity->device &&
           (uint64_t)status->st_ino == identity->inode &&
           (uint64_t)status->st_size == identity->size &&
           (int64_t)status->st_mtim.tv_sec == identity->mtime_seconds &&
           (int64_t)status->st_mtim.tv_nsec == identity->mtime_nanoseconds;
}

static bool tedit_syntax_plugin_trusted_owner(const struct stat *status) {
    return status->st_uid == getuid() || status->st_uid == 0;
}

static bool tedit_syntax_plugin_shared_writable(const struct stat *status) {
    return (status->st_mode & (S_IWGRP | S_IWOTH)) != 0U;
}

static bool tedit_syntax_plugin_fd_path(int fd, const struct stat *status,
                                         char *path, size_t capacity) {
    struct stat linked;
    int result = snprintf(path, capacity, "/proc/self/fd/%d", fd);
    return result > 0 && (size_t)result < capacity && stat(path, &linked) == 0 &&
           linked.st_dev == status->st_dev && linked.st_ino == status->st_ino;
}

/*
 * The dynamic loader remembers the /proc/self/fd/N name a library was loaded
 * under and matches later dlopen() calls by that name. Closing N while the
 * name is still registered would let a reused descriptor number resolve to the
 * wrong library, so such a descriptor is kept open instead.
 */
static void tedit_syntax_plugin_release_fd(int fd) {
    char path[64];
    int result;
    if (fd < 0) return;
#ifdef RTLD_NOLOAD
    result = snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
    if (result > 0 && (size_t)result < sizeof(path)) {
        void *still_loaded = dlopen(path, RTLD_LAZY | RTLD_LOCAL | RTLD_NOLOAD);
        if (still_loaded != NULL) {
            (void)dlclose(still_loaded);
            return;
        }
    }
#else
    (void)path; (void)result;
#endif
    (void)close(fd);
}

/*
 * Copies the verified plugin into an anonymous memory file so that other
 * users who can write the original cannot change the code after the identity
 * check. Fails closed where memfd_create() is unavailable.
 */
static int tedit_syntax_plugin_private_copy(int fd, const TeditSyntaxPluginIdentity *approved,
                                             char *error, size_t error_capacity) {
#if defined(__linux__) && defined(MFD_CLOEXEC)
    uint8_t buffer[16384];
    uint64_t copied = 0U;
    struct stat status;
    int copy;
    if (approved->size > TEDIT_SYNTAX_PLUGIN_MAX_COPY_BYTES) {
        tedit_syntax_plugin_error(error, error_capacity,
                                   "Shared-writable plugin is too large to load from a private copy.");
        return -1;
    }
    copy = memfd_create("tedit-syntax-plugin", MFD_CLOEXEC);
    if (copy < 0) {
        tedit_syntax_plugin_error(error, error_capacity,
                                   "Plugin file is writable by other users and no private copy can be made.");
        return -1;
    }
    for (;;) {
        ssize_t count = pread(fd, buffer, sizeof(buffer), (off_t)copied);
        size_t written = 0U;
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) goto failed;
        if (count == 0) break;
        if ((uint64_t)count > approved->size - copied) goto failed;
        while (written < (size_t)count) {
            ssize_t step = write(copy, buffer + written, (size_t)count - written);
            if (step < 0 && errno == EINTR) continue;
            if (step <= 0) goto failed;
            written += (size_t)step;
        }
        copied += (uint64_t)count;
    }
    /* Any write by a non-owner changes mtime, so an unchanged identity means the copy is the approved file. */
    if (copied != approved->size || fstat(fd, &status) != 0 ||
        !tedit_syntax_plugin_status_matches(&status, approved)) goto failed;
    return copy;
failed:
    (void)close(copy);
    tedit_syntax_plugin_error(error, error_capacity,
                               "Plugin file changed or could not be read while it was being verified.");
    return -1;
#else
    (void)fd; (void)approved;
    tedit_syntax_plugin_error(error, error_capacity,
                               "Plugin file is writable by other users; refusing to load it.");
    return -1;
#endif
}

/*
 * Opens the approved plugin without following a final symlink and checks the
 * open file's identity and ownership before any plugin code can run, then
 * loads that exact open file through /proc/self/fd where available. Other
 * systems fall back to the canonical path, which must not be replaceable by
 * other users, and re-verify the path immediately after dlopen().
 */
static void *tedit_syntax_plugin_open_verified(const TeditSyntaxPluginIdentity *approved, int *loader_fd,
                                                char *error, size_t error_capacity) {
    char directory[TEDIT_SYNTAX_PLUGIN_PATH_CAPACITY];
    char fd_path[64];
    const char *slash, *base;
    struct stat directory_status, status;
    void *handle = NULL;
    int directory_fd = -1, fd = -1, copy = -1;
    size_t directory_length;
    bool fd_loadable;
    *loader_fd = -1;
    slash = strnlen(approved->real_path, sizeof(approved->real_path)) < sizeof(approved->real_path) &&
            approved->real_path[0] == '/' ? strrchr(approved->real_path, '/') : NULL;
    if (slash == NULL || slash[1] == '\0') {
        tedit_syntax_plugin_error(error, error_capacity, "Approved plugin path is not canonical.");
        return NULL;
    }
    base = slash + 1;
    directory_length = slash == approved->real_path ? 1U : (size_t)(slash - approved->real_path);
    memcpy(directory, approved->real_path, directory_length);
    directory[directory_length] = '\0';
    directory_fd = open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory_fd < 0 || fstat(directory_fd, &directory_status) != 0 ||
        !S_ISDIR(directory_status.st_mode)) {
        tedit_syntax_plugin_error(error, error_capacity, "Cannot open the plugin directory.");
        goto done;
    }
    fd = openat(directory_fd, base, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0 || fstat(fd, &status) != 0 || !tedit_syntax_plugin_status_matches(&status, approved)) {
        tedit_syntax_plugin_error(error, error_capacity,
                                   "Plugin file changed after approval; approve the current file again.");
        goto done;
    }
    if (!tedit_syntax_plugin_trusted_owner(&status)) {
        tedit_syntax_plugin_error(error, error_capacity,
                                   "Plugin file must be owned by the current user or root.");
        goto done;
    }
    fd_loadable = tedit_syntax_plugin_fd_path(fd, &status, fd_path, sizeof(fd_path));
    if (fd_loadable && tedit_syntax_plugin_shared_writable(&status)) {
        copy = tedit_syntax_plugin_private_copy(fd, approved, error, error_capacity);
        if (copy < 0) goto done;
        if (fstat(copy, &status) != 0 || !tedit_syntax_plugin_fd_path(copy, &status, fd_path, sizeof(fd_path))) {
            tedit_syntax_plugin_error(error, error_capacity, "Cannot load the private plugin copy.");
            goto done;
        }
    } else if (!fd_loadable &&
               (tedit_syntax_plugin_shared_writable(&status) ||
                tedit_syntax_plugin_shared_writable(&directory_status) ||
                !tedit_syntax_plugin_trusted_owner(&directory_status))) {
        tedit_syntax_plugin_error(
            error, error_capacity,
            "Plugin file and directory must be owned by the user or root and not writable by others.");
        goto done;
    }
    handle = dlopen(fd_loadable ? fd_path : approved->real_path, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        const char *dynamic_error = dlerror();
        tedit_syntax_plugin_error(error, error_capacity,
                                   dynamic_error != NULL ? dynamic_error :
                                   "Cannot load native syntax plugin.");
        goto done;
    }
    if (fd_loadable) {
        /* The descriptor named by fd_path now belongs to the loaded plugin. */
        if (copy >= 0) { *loader_fd = copy; copy = -1; }
        else { *loader_fd = fd; fd = -1; }
    }
    {
        struct stat after_fd, after_path;
        int verified_fd = fd >= 0 ? fd : *loader_fd;
        if (fstat(verified_fd, &after_fd) != 0 || !tedit_syntax_plugin_status_matches(&after_fd, approved) ||
            stat(approved->real_path, &after_path) != 0 ||
            !tedit_syntax_plugin_status_matches(&after_path, approved)) {
            (void)dlclose(handle);
            handle = NULL;
            tedit_syntax_plugin_release_fd(*loader_fd);
            *loader_fd = -1;
            tedit_syntax_plugin_error(error, error_capacity,
                                       "Plugin file changed while it was being loaded.");
        }
    }
done:
    if (copy >= 0) (void)close(copy);
    if (fd >= 0) (void)close(fd);
    if (directory_fd >= 0) (void)close(directory_fd);
    return handle;
}
#endif

bool tedit_syntax_plugin_load(const char *path, TeditSyntaxPlugin *plugin,
                               char *error, size_t error_capacity) {
#if TEDIT_HAVE_DLOPEN
    TeditSyntaxPluginIdentity identity;
    if (plugin == NULL ||
        !tedit_syntax_plugin_inspect(path, &identity, error, error_capacity)) return false;
    return tedit_syntax_plugin_load_identity(&identity, plugin, error, error_capacity);
#else
    (void)path;
    return tedit_syntax_plugin_load_identity(NULL, plugin, error, error_capacity);
#endif
}

bool tedit_syntax_plugin_load_identity(const TeditSyntaxPluginIdentity *approved,
                                        TeditSyntaxPlugin *plugin,
                                        char *error, size_t error_capacity) {
#if TEDIT_HAVE_DLOPEN
    TeditSyntaxPluginIdentity before, after;
    const TeditSyntaxPluginDescriptorV1 *descriptor;
    TeditSyntaxPluginEntryV1 entry = NULL;
    void *symbol, *handle;
    const char *dynamic_error;
    int loader_fd = -1;
    if (error != NULL && error_capacity > 0U) error[0] = '\0';
    if (plugin == NULL || approved == NULL) {
        tedit_syntax_plugin_error(error, error_capacity, "Plugin identity is missing.");
        return false;
    }
    before = *approved;
    handle = tedit_syntax_plugin_open_verified(&before, &loader_fd, error, error_capacity);
    if (handle == NULL) return false;
    (void)dlerror();
    symbol = dlsym(handle, "tedit_syntax_plugin_v1");
    dynamic_error = dlerror();
    if (dynamic_error != NULL || symbol == NULL) {
        (void)dlclose(handle);
        tedit_syntax_plugin_release_fd(loader_fd);
        tedit_syntax_plugin_error(
            error, error_capacity,
            "Plugin does not export tedit_syntax_plugin_v1().");
        return false;
    }
    memcpy(&entry, &symbol, sizeof(entry));
    descriptor = entry();
    if (!tedit_syntax_plugin_validate_descriptor(descriptor, error, error_capacity) ||
        !tedit_syntax_plugin_inspect(before.real_path, &after, error, error_capacity) ||
        !tedit_syntax_plugin_identity_same(&before, &after)) {
        (void)dlclose(handle);
        tedit_syntax_plugin_release_fd(loader_fd);
        if (error != NULL && error_capacity > 0U && error[0] == '\0') {
            tedit_syntax_plugin_error(error, error_capacity,
                                       "Plugin file changed while it was being loaded.");
        }
        return false;
    }
    memset(plugin, 0, sizeof(*plugin));
    plugin->handle = handle;
    plugin->identity = before;
    tedit_syntax_plugin_copy(plugin->id, sizeof(plugin->id), descriptor->id);
    tedit_syntax_plugin_copy(plugin->name, sizeof(plugin->name), descriptor->name);
    tedit_syntax_plugin_copy(plugin->extensions, sizeof(plugin->extensions),
                              descriptor->extensions);
    tedit_syntax_plugin_copy(plugin->filenames, sizeof(plugin->filenames),
                              descriptor->filenames);
    tedit_syntax_plugin_copy(plugin->shebang, sizeof(plugin->shebang),
                              descriptor->shebang);
    plugin->max_line_bytes = descriptor->max_line_bytes;
    plugin->tokenize_line = descriptor->tokenize_line;
    plugin->loader_fd = loader_fd;
    plugin->has_loader_fd = loader_fd >= 0;
    plugin->loaded = true;
    return true;
#else
    (void)approved; (void)plugin;
    tedit_syntax_plugin_error(
        error, error_capacity,
        "Native syntax plugins are disabled because dlopen is unavailable.");
    return false;
#endif
}

void tedit_syntax_plugin_unload(TeditSyntaxPlugin *plugin) {
    if (plugin == NULL) return;
#if TEDIT_HAVE_DLOPEN
    if (plugin->handle != NULL) (void)dlclose(plugin->handle);
    if (plugin->has_loader_fd) tedit_syntax_plugin_release_fd(plugin->loader_fd);
#endif
    memset(plugin, 0, sizeof(*plugin));
}

static bool tedit_syntax_plugin_list_has(const char *list, const char *wanted) {
    const char *position = list;
    size_t wanted_length;
    if (wanted == NULL || wanted[0] == '\0') return false;
    wanted_length = strlen(wanted);
    while (*position != '\0') {
        const char *start;
        size_t length;
        while (*position == ' ' || *position == '\t' || *position == ',') position++;
        start = position;
        while (*position != '\0' && *position != ' ' &&
               *position != '\t' && *position != ',') position++;
        length = (size_t)(position - start);
        if (length == wanted_length && memcmp(start, wanted, length) == 0) return true;
    }
    return false;
}

static bool tedit_syntax_plugin_line_contains(const uint8_t *line, size_t length,
                                               const char *needle) {
    size_t needle_length = strlen(needle), offset;
    if (needle_length == 0U || line == NULL || needle_length > length) return false;
    for (offset = 0U; offset <= length - needle_length; offset++) {
        if (memcmp(line + offset, needle, needle_length) == 0) return true;
    }
    return false;
}

bool tedit_syntax_plugin_matches(const TeditSyntaxPlugin *plugin, const char *path,
                                  const uint8_t *first_line, size_t first_line_length) {
    const char *base = path, *slash, *dot;
    if (plugin == NULL || !plugin->loaded) return false;
    if (path != NULL && path[0] != '\0') {
        slash = strrchr(path, '/');
        if (slash != NULL) base = slash + 1;
        if (tedit_syntax_plugin_list_has(plugin->filenames, base)) return true;
        dot = strrchr(base, '.');
        if (dot != NULL && dot[1] != '\0' &&
            tedit_syntax_plugin_list_has(plugin->extensions, dot + 1)) return true;
    }
    return first_line != NULL && first_line_length >= 2U &&
           first_line[0] == (uint8_t)'#' && first_line[1] == (uint8_t)'!' &&
           tedit_syntax_plugin_line_contains(first_line, first_line_length,
                                              plugin->shebang);
}

bool tedit_syntax_plugin_tokenize(const TeditSyntaxPlugin *plugin,
                                   const uint8_t *line, size_t length, uint64_t *state,
                                   TeditSyntaxSpan *spans, size_t span_capacity,
                                   size_t *span_count) {
    size_t count = 0U, index;
    if (span_count != NULL) *span_count = 0U;
    if (plugin == NULL || !plugin->loaded || line == NULL || state == NULL ||
        spans == NULL || span_count == NULL || length > plugin->max_line_bytes ||
        !plugin->tokenize_line(line, length, state, spans, span_capacity, &count) ||
        count > span_capacity) return false;
    for (index = 0U; index < count; index++) {
        if (spans[index].start > length ||
            spans[index].length > length - spans[index].start ||
            spans[index].style > TEDIT_SYNTAX_ERROR) return false;
    }
    *span_count = count;
    return true;
}
