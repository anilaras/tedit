#include "tuicon/syntax_plugin.h"

static bool fake_tokenize(const uint8_t *line, size_t length, uint64_t *state,
                          TuiconSyntaxSpan *spans, size_t span_capacity,
                          size_t *span_count) {
    (void)line;
    if (state == NULL || spans == NULL || span_count == NULL ||
        span_capacity == 0U) return false;
    spans[0] = (TuiconSyntaxSpan){
        .start = 0U, .length = length, .style = TUICON_SYNTAX_KEYWORD
    };
    *span_count = 1U; (*state)++;
    return true;
}

const TuiconSyntaxPluginDescriptorV1 *tuicon_syntax_plugin_v1(void);

const TuiconSyntaxPluginDescriptorV1 *tuicon_syntax_plugin_v1(void) {
    static const TuiconSyntaxPluginDescriptorV1 descriptor = {
        .abi_version = TUICON_SYNTAX_PLUGIN_ABI_V1,
        .struct_size = sizeof(descriptor),
        .id = "fake-native",
        .name = "Fake Native Syntax",
        .extensions = "fakesyn",
        .filenames = "",
        .shebang = "fake-native",
        .max_line_bytes = 4096U,
        .tokenize_line = fake_tokenize
    };
    return &descriptor;
}
