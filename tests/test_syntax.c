#include "tuicon/syntax.h"
#include "tuicon/syntax_plugin.h"

#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool test_syntax(void);

static bool has_style(const TuiconSyntaxSpan *spans, size_t count, TuiconSyntaxStyle style) {
    size_t index;
    for (index = 0U; index < count; index++) if (spans[index].style == style) return true;
    return false;
}

static bool test_markdown_syntax(void) {
    TuiconSyntaxDefinition definition;
    TuiconSyntaxState state = { 0 };
    TuiconSyntaxSpan spans[64];
    static const uint8_t heading[] = "## Device **notes**";
    static const uint8_t inline_text[] =
        "- [x] Read [docs](https://example.test), `code` &amp; *carefully* **safely**";
    static const uint8_t comment_start[] = "text <!-- hidden";
    static const uint8_t comment_end[] = "still hidden --> text";
    static const uint8_t fence_open[] = "```c";
    static const uint8_t fence_body[] = "int main(void) { return 0; }";
    static const uint8_t fence_short[] = "``";
    static const uint8_t fence_close[] = "```";
    size_t count;
    if (!tuicon_syntax_detect("/tmp/README.md", NULL, 0U, &definition) ||
        definition.flavor != TUICON_SYNTAX_MARKDOWN ||
        strcmp(definition.id, "markdown") != 0 ||
        !tuicon_syntax_definition_matches(
            &definition, "/tmp/notes.markdown", NULL, 0U) ||
        tuicon_syntax_definition_matches(
            &definition, "/tmp/notes.md.c", NULL, 0U)) {
        return false;
    }
    count = tuicon_syntax_tokenize(
        &definition, heading, sizeof(heading) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TUICON_SYNTAX_PREPROCESSOR) ||
        !has_style(spans, count, TUICON_SYNTAX_KEYWORD) ||
        !has_style(spans, count, TUICON_SYNTAX_TYPE)) return false;
    count = tuicon_syntax_tokenize(
        &definition, inline_text, sizeof(inline_text) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TUICON_SYNTAX_OPERATOR) ||
        !has_style(spans, count, TUICON_SYNTAX_BUILTIN) ||
        !has_style(spans, count, TUICON_SYNTAX_STRING) ||
        !has_style(spans, count, TUICON_SYNTAX_KEYWORD) ||
        !has_style(spans, count, TUICON_SYNTAX_TYPE)) return false;
    count = tuicon_syntax_tokenize(
        &definition, comment_start, sizeof(comment_start) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TUICON_SYNTAX_COMMENT) ||
        !state.in_block_comment) return false;
    count = tuicon_syntax_tokenize(
        &definition, comment_end, sizeof(comment_end) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TUICON_SYNTAX_COMMENT) ||
        state.in_block_comment) return false;
    count = tuicon_syntax_tokenize(
        &definition, fence_open, sizeof(fence_open) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TUICON_SYNTAX_PREPROCESSOR) ||
        !state.in_markdown_fence || state.markdown_fence_char != (uint8_t)'`' ||
        state.markdown_fence_length != 3U) return false;
    count = tuicon_syntax_tokenize(
        &definition, fence_body, sizeof(fence_body) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TUICON_SYNTAX_STRING) ||
        !state.in_markdown_fence) return false;
    (void)tuicon_syntax_tokenize(
        &definition, fence_short, sizeof(fence_short) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!state.in_markdown_fence) return false;
    count = tuicon_syntax_tokenize(
        &definition, fence_close, sizeof(fence_close) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    return has_style(spans, count, TUICON_SYNTAX_PREPROCESSOR) &&
           !state.in_markdown_fence;
}

static bool fake_plugin_tokenize(const uint8_t *line, size_t length, uint64_t *state,
                                 TuiconSyntaxSpan *spans, size_t span_capacity,
                                 size_t *span_count) {
    (void)line; (void)state;
    if (span_capacity == 0U) return false;
    spans[0] = (TuiconSyntaxSpan){
        .start = 0U, .length = length, .style = TUICON_SYNTAX_KEYWORD
    };
    *span_count = 1U;
    return true;
}

bool test_syntax(void) {
    TuiconSyntaxDefinition definition, loaded;
    TuiconSyntaxState state = { 0 };
    TuiconSyntaxSpan spans[64];
    static const uint8_t c_line[] = "int main(void) { /* comment";
    static const uint8_t c_next[] = "continued */ return 42; }";
    static const uint8_t py_line[] = "def hello(name): # greeting";
    char path[] = "/tmp/tuicon-syntax-XXXXXX";
    static const char config[] =
        "[syntax]\n"
        "id = rust\n"
        "name = Rust\n"
        "extensions = rs\n"
        "keywords = fn let mut\n"
        "types = usize String\n"
        "line_comment = //\n"
        "block_comment_start = /*\n"
        "block_comment_end = */\n"
        "case_sensitive = true\n"
        "single_quote_strings = true\n"
        "double_quote_strings = true\n";
    char error[160];
    size_t count;
    uint32_t random = 0x51a7c0deU;
    int fd;
    TuiconSyntaxPluginDescriptorV1 descriptor = {
        .abi_version = TUICON_SYNTAX_PLUGIN_ABI_V1,
        .struct_size = sizeof(descriptor),
        .id = "fake",
        .name = "Fake",
        .extensions = "fake",
        .filenames = "",
        .shebang = "",
        .max_line_bytes = 4096U,
        .tokenize_line = fake_plugin_tokenize
    };
    if (!tuicon_syntax_plugin_validate_descriptor(&descriptor, error, sizeof(error))) {
        return false;
    }
    descriptor.abi_version++;
    if (tuicon_syntax_plugin_validate_descriptor(&descriptor, error, sizeof(error))) {
        return false;
    }
#if TUICON_HAVE_DLOPEN
    {
        TuiconSyntaxPlugin plugin;
        uint64_t plugin_state = 0U;
        size_t plugin_count = 0U;
        memset(&plugin, 0, sizeof(plugin));
        if (!tuicon_syntax_plugin_load("build/test-fake-syntax.so", &plugin,
                                       error, sizeof(error)) ||
            !tuicon_syntax_plugin_matches(&plugin, "/tmp/example.fakesyn",
                                          NULL, 0U) ||
            !tuicon_syntax_plugin_tokenize(
                &plugin, c_line, sizeof(c_line) - 1U, &plugin_state,
                spans, sizeof(spans) / sizeof(spans[0]), &plugin_count) ||
            plugin_count != 1U || plugin_state != 1U ||
            spans[0].style != TUICON_SYNTAX_KEYWORD) {
            tuicon_syntax_plugin_unload(&plugin); return false;
        }
        tuicon_syntax_plugin_unload(&plugin);
    }
#endif
    tuicon_syntax_builtin_c(&definition);
    count = tuicon_syntax_tokenize(&definition, c_line, sizeof(c_line) - 1U,
                                   &state, spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TUICON_SYNTAX_TYPE) ||
        !has_style(spans, count, TUICON_SYNTAX_COMMENT) || !state.in_block_comment) return false;
    count = tuicon_syntax_tokenize(&definition, c_next, sizeof(c_next) - 1U,
                                   &state, spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TUICON_SYNTAX_COMMENT) ||
        !has_style(spans, count, TUICON_SYNTAX_KEYWORD) || state.in_block_comment) return false;
    tuicon_syntax_builtin_python(&definition); memset(&state, 0, sizeof(state));
    count = tuicon_syntax_tokenize(&definition, py_line, sizeof(py_line) - 1U,
                                   &state, spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TUICON_SYNTAX_KEYWORD) ||
        !has_style(spans, count, TUICON_SYNTAX_COMMENT)) return false;
    if (!test_markdown_syntax()) return false;
    fd = mkstemp(path);
    if (fd < 0 || write(fd, config, sizeof(config) - 1U) != (ssize_t)(sizeof(config) - 1U) ||
        close(fd) != 0) {
        if (fd >= 0) (void)close(fd);
        (void)unlink(path); return false;
    }
    if (!tuicon_syntax_definition_load(path, &loaded, error, sizeof(error)) ||
        strcmp(loaded.id, "rust") != 0 ||
        !tuicon_syntax_definition_matches(&loaded, "/tmp/example.rs", NULL, 0U) ||
        tuicon_syntax_definition_matches(&loaded, "/tmp/example.c", NULL, 0U)) {
        (void)unlink(path); return false;
    }
    {
        uint8_t malformed[512];
        size_t iteration;
        for (iteration = 0U; iteration < 1000U; iteration++) {
            size_t index;
            random = random * 1664525U + 1013904223U;
            for (index = 0U; index < sizeof(malformed); index++) {
                random = random * 1664525U + 1013904223U;
                malformed[index] = (uint8_t)(random >> 24U);
            }
            (void)tuicon_syntax_definition_parse(
                malformed, (size_t)(random % (uint32_t)sizeof(malformed)),
                &loaded, error, sizeof(error));
        }
    }
    (void)unlink(path);
    return true;
}
