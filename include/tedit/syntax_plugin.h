#ifndef TEDIT_SYNTAX_PLUGIN_H
#define TEDIT_SYNTAX_PLUGIN_H

#include "tedit/syntax.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TEDIT_SYNTAX_PLUGIN_ABI_V1 = 1,
    TEDIT_SYNTAX_PLUGIN_PATH_CAPACITY = 4096,
    TEDIT_SYNTAX_PLUGIN_METADATA_CAPACITY = 512,
    TEDIT_SYNTAX_PLUGIN_MAX_LINE_BYTES = 1024U * 1024U
};

typedef bool (*TeditSyntaxPluginTokenizerV1)(
    const uint8_t *line, size_t length, uint64_t *state,
    TeditSyntaxSpan *spans, size_t span_capacity, size_t *span_count);

typedef struct TeditSyntaxPluginDescriptorV1 {
    uint32_t abi_version;
    uint32_t struct_size;
    const char *id;
    const char *name;
    const char *extensions;
    const char *filenames;
    const char *shebang;
    size_t max_line_bytes;
    TeditSyntaxPluginTokenizerV1 tokenize_line;
} TeditSyntaxPluginDescriptorV1;

typedef const TeditSyntaxPluginDescriptorV1 *(*TeditSyntaxPluginEntryV1)(void);

typedef struct TeditSyntaxPluginIdentity {
    char real_path[TEDIT_SYNTAX_PLUGIN_PATH_CAPACITY];
    uint64_t device;
    uint64_t inode;
    uint64_t size;
    int64_t mtime_seconds;
    int64_t mtime_nanoseconds;
} TeditSyntaxPluginIdentity;

typedef struct TeditSyntaxPlugin {
    void *handle;
    TeditSyntaxPluginIdentity identity;
    char id[TEDIT_SYNTAX_ID_CAPACITY];
    char name[TEDIT_SYNTAX_NAME_CAPACITY];
    char extensions[TEDIT_SYNTAX_PLUGIN_METADATA_CAPACITY];
    char filenames[TEDIT_SYNTAX_PLUGIN_METADATA_CAPACITY];
    char shebang[128];
    size_t max_line_bytes;
    TeditSyntaxPluginTokenizerV1 tokenize_line;
    /* Descriptor named by the /proc/self/fd path the plugin was loaded from; valid when has_loader_fd. */
    int loader_fd;
    bool has_loader_fd;
    bool loaded;
} TeditSyntaxPlugin;

bool tedit_syntax_plugin_inspect(const char *path, TeditSyntaxPluginIdentity *identity,
                                  char *error, size_t error_capacity);
bool tedit_syntax_plugin_validate_descriptor(
    const TeditSyntaxPluginDescriptorV1 *descriptor, char *error, size_t error_capacity);
bool tedit_syntax_plugin_load(const char *path, TeditSyntaxPlugin *plugin,
                               char *error, size_t error_capacity);
/*
 * Loads a plugin only if the file still matches the approved identity. The
 * identity is checked on an open descriptor before dlopen() runs any plugin
 * code; see docs/security.md for the per-platform guarantees.
 */
bool tedit_syntax_plugin_load_identity(const TeditSyntaxPluginIdentity *approved,
                                        TeditSyntaxPlugin *plugin,
                                        char *error, size_t error_capacity);
void tedit_syntax_plugin_unload(TeditSyntaxPlugin *plugin);
bool tedit_syntax_plugin_matches(const TeditSyntaxPlugin *plugin, const char *path,
                                  const uint8_t *first_line, size_t first_line_length);
bool tedit_syntax_plugin_tokenize(const TeditSyntaxPlugin *plugin,
                                   const uint8_t *line, size_t length, uint64_t *state,
                                   TeditSyntaxSpan *spans, size_t span_capacity,
                                   size_t *span_count);

#endif
