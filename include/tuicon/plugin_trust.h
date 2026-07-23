#ifndef TUICON_PLUGIN_TRUST_H
#define TUICON_PLUGIN_TRUST_H

#include "tuicon/syntax_plugin.h"

#include <stdbool.h>
#include <stddef.h>

bool tuicon_plugin_trust_contains(const TuiconSyntaxPluginIdentity *identity,
                                  bool *trusted, char *error, size_t error_capacity);
bool tuicon_plugin_trust_add(const TuiconSyntaxPluginIdentity *identity,
                             char *error, size_t error_capacity);

#endif
