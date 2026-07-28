#ifndef TUICON_PLUGIN_TRUST_H
#define TUICON_PLUGIN_TRUST_H

#include "tuicon/syntax_plugin.h"

#include <stdbool.h>
#include <stddef.h>

bool tuicon_plugin_trust_contains(const TuiconSyntaxPluginIdentity *identity,
                                  bool *trusted, char *error, size_t error_capacity);
bool tuicon_plugin_trust_add(const TuiconSyntaxPluginIdentity *identity,
                             char *error, size_t error_capacity);
bool tuicon_plugin_registry_list(
    char (*paths)[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY], size_t path_capacity,
    size_t *path_count, char *error, size_t error_capacity);
bool tuicon_plugin_registry_add(const TuiconSyntaxPluginIdentity *identity,
                                char *error, size_t error_capacity);

#endif
