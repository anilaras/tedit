#include "tuicon/syntax.h"

#include <stddef.h>
#include <stdint.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    TuiconSyntaxDefinition definition;
    TuiconSyntaxState state = { 0 };
    TuiconSyntaxSpan spans[64];
    char error[160];
    (void)tuicon_syntax_definition_parse(
        data, size, &definition, error, sizeof(error));
    tuicon_syntax_builtin_markdown(&definition);
    (void)tuicon_syntax_tokenize(
        &definition, data, size, &state, spans,
        sizeof(spans) / sizeof(spans[0]));
    return 0;
}

#ifndef TUICON_LIBFUZZER
int main(void) {
    uint8_t data[4096];
    uint32_t random = 0x7a11f00dU;
    size_t iteration;
    for (iteration = 0U; iteration < 100000U; iteration++) {
        size_t index, length;
        random = random * 1664525U + 1013904223U;
        length = (size_t)(random % (uint32_t)sizeof(data));
        for (index = 0U; index < length; index++) {
            random = random * 1664525U + 1013904223U;
            data[index] = (uint8_t)(random >> 24U);
        }
        (void)LLVMFuzzerTestOneInput(data, length);
    }
    return 0;
}
#endif
