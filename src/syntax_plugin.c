#include "tuicon/syntax_plugin.h"

#ifndef TUICON_HAVE_DLOPEN
#define TUICON_HAVE_DLOPEN 0
#endif

#if TUICON_HAVE_DLOPEN
#include <dlfcn.h>
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void tuicon_syntax_plugin_error(char *error, size_t capacity,
                                       const char *message) {
    if (error != NULL && capacity > 0U) {
        (void)snprintf(error, capacity, "%s", message);
    }
}

static bool tuicon_syntax_plugin_text_valid(const char *text, size_t capacity,
                                            bool required) {
    return text != NULL && (!required || text[0] != '\0') &&
           strnlen(text, capacity) < capacity;
}

#if TUICON_HAVE_DLOPEN
static void tuicon_syntax_plugin_copy(char *destination, size_t capacity,
                                      const char *source) {
    size_t length = strlen(source);
    if (length >= capacity) length = capacity - 1U;
    memcpy(destination, source, length);
    destination[length] = '\0';
}
#endif

bool tuicon_syntax_plugin_inspect(const char *path, TuiconSyntaxPluginIdentity *identity,
                                  char *error, size_t error_capacity) {
#if defined(_WIN32) && !TUICON_HAVE_DLOPEN
    (void)path; (void)identity;
    tuicon_syntax_plugin_error(error, error_capacity, "Native syntax plugins are disabled in this Windows build.");
    return false;
#else
    struct stat status;
    char *resolved;
    size_t path_length;
    if (path == NULL || path[0] == '\0' || identity == NULL) {
        tuicon_syntax_plugin_error(error, error_capacity, "Plugin path is empty.");
        return false;
    }
    resolved = realpath(path, NULL);
    if (resolved == NULL) {
        tuicon_syntax_plugin_error(error, error_capacity,
                                   "Cannot resolve the explicit plugin path.");
        return false;
    }
    path_length = strlen(resolved);
    if (path_length >= sizeof(identity->real_path) ||
        path_length < 3U || strcmp(resolved + path_length - 3U, ".so") != 0 ||
        stat(resolved, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_size < 0) {
        free(resolved);
        tuicon_syntax_plugin_error(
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

bool tuicon_syntax_plugin_validate_descriptor(
    const TuiconSyntaxPluginDescriptorV1 *descriptor, char *error, size_t error_capacity) {
    if (descriptor == NULL ||
        descriptor->abi_version != TUICON_SYNTAX_PLUGIN_ABI_V1 ||
        descriptor->struct_size < sizeof(*descriptor)) {
        tuicon_syntax_plugin_error(error, error_capacity,
                                   "Plugin ABI version or descriptor size is incompatible.");
        return false;
    }
    if (!tuicon_syntax_plugin_text_valid(descriptor->id, TUICON_SYNTAX_ID_CAPACITY, true) ||
        !tuicon_syntax_plugin_text_valid(descriptor->name, TUICON_SYNTAX_NAME_CAPACITY, true) ||
        !tuicon_syntax_plugin_text_valid(descriptor->extensions,
                                         TUICON_SYNTAX_PLUGIN_METADATA_CAPACITY, false) ||
        !tuicon_syntax_plugin_text_valid(descriptor->filenames,
                                         TUICON_SYNTAX_PLUGIN_METADATA_CAPACITY, false) ||
        !tuicon_syntax_plugin_text_valid(descriptor->shebang, 128U, false) ||
        descriptor->max_line_bytes == 0U ||
        descriptor->max_line_bytes > TUICON_SYNTAX_PLUGIN_MAX_LINE_BYTES ||
        descriptor->tokenize_line == NULL) {
        tuicon_syntax_plugin_error(error, error_capacity,
                                   "Plugin metadata or tokenizer limits are invalid.");
        return false;
    }
    return true;
}

#if TUICON_HAVE_DLOPEN
static bool tuicon_syntax_plugin_identity_same(
    const TuiconSyntaxPluginIdentity *left,
    const TuiconSyntaxPluginIdentity *right) {
    return left->device == right->device && left->inode == right->inode &&
           left->size == right->size &&
           left->mtime_seconds == right->mtime_seconds &&
           left->mtime_nanoseconds == right->mtime_nanoseconds &&
           strcmp(left->real_path, right->real_path) == 0;
}
#endif

bool tuicon_syntax_plugin_load(const char *path, TuiconSyntaxPlugin *plugin,
                               char *error, size_t error_capacity) {
#if TUICON_HAVE_DLOPEN
    TuiconSyntaxPluginIdentity before, after;
    const TuiconSyntaxPluginDescriptorV1 *descriptor;
    TuiconSyntaxPluginEntryV1 entry = NULL;
    void *symbol, *handle;
    const char *dynamic_error;
    if (plugin == NULL ||
        !tuicon_syntax_plugin_inspect(path, &before, error, error_capacity)) return false;
    handle = dlopen(before.real_path, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        dynamic_error = dlerror();
        tuicon_syntax_plugin_error(error, error_capacity,
                                   dynamic_error != NULL ? dynamic_error :
                                   "Cannot load native syntax plugin.");
        return false;
    }
    (void)dlerror();
    symbol = dlsym(handle, "tuicon_syntax_plugin_v1");
    dynamic_error = dlerror();
    if (dynamic_error != NULL || symbol == NULL) {
        (void)dlclose(handle);
        tuicon_syntax_plugin_error(
            error, error_capacity,
            "Plugin does not export tuicon_syntax_plugin_v1().");
        return false;
    }
    memcpy(&entry, &symbol, sizeof(entry));
    descriptor = entry();
    if (!tuicon_syntax_plugin_validate_descriptor(descriptor, error, error_capacity) ||
        !tuicon_syntax_plugin_inspect(before.real_path, &after, error, error_capacity) ||
        !tuicon_syntax_plugin_identity_same(&before, &after)) {
        (void)dlclose(handle);
        if (error != NULL && error_capacity > 0U && error[0] == '\0') {
            tuicon_syntax_plugin_error(error, error_capacity,
                                       "Plugin file changed while it was being loaded.");
        }
        return false;
    }
    memset(plugin, 0, sizeof(*plugin));
    plugin->handle = handle;
    plugin->identity = before;
    tuicon_syntax_plugin_copy(plugin->id, sizeof(plugin->id), descriptor->id);
    tuicon_syntax_plugin_copy(plugin->name, sizeof(plugin->name), descriptor->name);
    tuicon_syntax_plugin_copy(plugin->extensions, sizeof(plugin->extensions),
                              descriptor->extensions);
    tuicon_syntax_plugin_copy(plugin->filenames, sizeof(plugin->filenames),
                              descriptor->filenames);
    tuicon_syntax_plugin_copy(plugin->shebang, sizeof(plugin->shebang),
                              descriptor->shebang);
    plugin->max_line_bytes = descriptor->max_line_bytes;
    plugin->tokenize_line = descriptor->tokenize_line;
    plugin->loaded = true;
    return true;
#else
    (void)path; (void)plugin;
    tuicon_syntax_plugin_error(
        error, error_capacity,
        "Native syntax plugins are disabled because dlopen is unavailable.");
    return false;
#endif
}

void tuicon_syntax_plugin_unload(TuiconSyntaxPlugin *plugin) {
    if (plugin == NULL) return;
#if TUICON_HAVE_DLOPEN
    if (plugin->handle != NULL) (void)dlclose(plugin->handle);
#endif
    memset(plugin, 0, sizeof(*plugin));
}

static bool tuicon_syntax_plugin_list_has(const char *list, const char *wanted) {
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

static bool tuicon_syntax_plugin_line_contains(const uint8_t *line, size_t length,
                                               const char *needle) {
    size_t needle_length = strlen(needle), offset;
    if (needle_length == 0U || line == NULL || needle_length > length) return false;
    for (offset = 0U; offset <= length - needle_length; offset++) {
        if (memcmp(line + offset, needle, needle_length) == 0) return true;
    }
    return false;
}

bool tuicon_syntax_plugin_matches(const TuiconSyntaxPlugin *plugin, const char *path,
                                  const uint8_t *first_line, size_t first_line_length) {
    const char *base = path, *slash, *dot;
    if (plugin == NULL || !plugin->loaded) return false;
    if (path != NULL && path[0] != '\0') {
        slash = strrchr(path, '/');
        if (slash != NULL) base = slash + 1;
        if (tuicon_syntax_plugin_list_has(plugin->filenames, base)) return true;
        dot = strrchr(base, '.');
        if (dot != NULL && dot[1] != '\0' &&
            tuicon_syntax_plugin_list_has(plugin->extensions, dot + 1)) return true;
    }
    return first_line != NULL && first_line_length >= 2U &&
           first_line[0] == (uint8_t)'#' && first_line[1] == (uint8_t)'!' &&
           tuicon_syntax_plugin_line_contains(first_line, first_line_length,
                                              plugin->shebang);
}

bool tuicon_syntax_plugin_tokenize(const TuiconSyntaxPlugin *plugin,
                                   const uint8_t *line, size_t length, uint64_t *state,
                                   TuiconSyntaxSpan *spans, size_t span_capacity,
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
            spans[index].style > TUICON_SYNTAX_ERROR) return false;
    }
    *span_count = count;
    return true;
}
