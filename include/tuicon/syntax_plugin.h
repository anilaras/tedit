#ifndef TUICON_SYNTAX_PLUGIN_H
#define TUICON_SYNTAX_PLUGIN_H

#include "tuicon/syntax.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TUICON_SYNTAX_PLUGIN_ABI_V1 = 1,
    TUICON_SYNTAX_PLUGIN_PATH_CAPACITY = 4096,
    TUICON_SYNTAX_PLUGIN_METADATA_CAPACITY = 512,
    TUICON_SYNTAX_PLUGIN_MAX_LINE_BYTES = 1024U * 1024U
};

typedef bool (*TuiconSyntaxPluginTokenizerV1)(
    const uint8_t *line, size_t length, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count);

typedef struct TuiconSyntaxPluginDescriptorV1 {
    uint32_t abi_version;
    uint32_t struct_size;
    const char *id;
    const char *name;
    const char *extensions;
    const char *filenames;
    const char *shebang;
    size_t max_line_bytes;
    TuiconSyntaxPluginTokenizerV1 tokenize_line;
} TuiconSyntaxPluginDescriptorV1;

typedef const TuiconSyntaxPluginDescriptorV1 *(*TuiconSyntaxPluginEntryV1)(void);

typedef struct TuiconSyntaxPluginIdentity {
    char real_path[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    uint64_t device;
    uint64_t inode;
    uint64_t size;
    int64_t mtime_seconds;
    int64_t mtime_nanoseconds;
} TuiconSyntaxPluginIdentity;

typedef struct TuiconSyntaxPlugin {
    void *handle;
    TuiconSyntaxPluginIdentity identity;
    char id[TUICON_SYNTAX_ID_CAPACITY];
    char name[TUICON_SYNTAX_NAME_CAPACITY];
    char extensions[TUICON_SYNTAX_PLUGIN_METADATA_CAPACITY];
    char filenames[TUICON_SYNTAX_PLUGIN_METADATA_CAPACITY];
    char shebang[128];
    size_t max_line_bytes;
    TuiconSyntaxPluginTokenizerV1 tokenize_line;
    bool loaded;
} TuiconSyntaxPlugin;

bool tuicon_syntax_plugin_inspect(const char *path, TuiconSyntaxPluginIdentity *identity,
                                  char *error, size_t error_capacity);
bool tuicon_syntax_plugin_validate_descriptor(
    const TuiconSyntaxPluginDescriptorV1 *descriptor, char *error, size_t error_capacity);
bool tuicon_syntax_plugin_load(const char *path, TuiconSyntaxPlugin *plugin,
                               char *error, size_t error_capacity);
void tuicon_syntax_plugin_unload(TuiconSyntaxPlugin *plugin);
bool tuicon_syntax_plugin_matches(const TuiconSyntaxPlugin *plugin, const char *path,
                                  const uint8_t *first_line, size_t first_line_length);
bool tuicon_syntax_plugin_tokenize(const TuiconSyntaxPlugin *plugin,
                                   const uint8_t *line, size_t length, uint64_t *state,
                                   TuiconSyntaxSpan *spans, size_t span_capacity,
                                   size_t *span_count);

#endif
