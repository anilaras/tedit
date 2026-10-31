#include "tedit/plugin_trust.h"
#include <stdio.h>

static bool unavailable(char *error, size_t capacity) {
    if (error != NULL && capacity > 0U) {
        (void)snprintf(error, capacity, "Native syntax plugins are disabled in this build.");
    }
    return false;
}
bool tedit_plugin_trust_contains(const TeditSyntaxPluginIdentity *identity,
                                  bool *trusted, char *error, size_t capacity) {
    (void)identity; (void)error; (void)capacity;
    if (trusted == NULL) return false;
    *trusted = false;
    return true;
}
bool tedit_plugin_trust_add(const TeditSyntaxPluginIdentity *identity,
                             char *error, size_t capacity) {
    (void)identity;
    return unavailable(error, capacity);
}
bool tedit_plugin_registry_list(char (*paths)[TEDIT_SYNTAX_PLUGIN_PATH_CAPACITY],
                                 size_t capacity, size_t *count, char *error, size_t error_capacity) {
    (void)paths; (void)capacity; (void)error; (void)error_capacity;
    if (count == NULL) return false;
    *count = 0U;
    return true;
}
bool tedit_plugin_registry_add(const TeditSyntaxPluginIdentity *identity,
                                char *error, size_t capacity) {
    (void)identity;
    return unavailable(error, capacity);
}
