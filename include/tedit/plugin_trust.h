#ifndef TEDIT_PLUGIN_TRUST_H
#define TEDIT_PLUGIN_TRUST_H

#include "tedit/syntax_plugin.h"

#include <stdbool.h>
#include <stddef.h>

bool tedit_plugin_trust_contains(const TeditSyntaxPluginIdentity *identity,
                                  bool *trusted, char *error, size_t error_capacity);
bool tedit_plugin_trust_add(const TeditSyntaxPluginIdentity *identity,
                             char *error, size_t error_capacity);
bool tedit_plugin_registry_list(
    char (*paths)[TEDIT_SYNTAX_PLUGIN_PATH_CAPACITY], size_t path_capacity,
    size_t *path_count, char *error, size_t error_capacity);
bool tedit_plugin_registry_add(const TeditSyntaxPluginIdentity *identity,
                                char *error, size_t error_capacity);

#endif
