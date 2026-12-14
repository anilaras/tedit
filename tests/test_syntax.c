#include "tedit/syntax.h"
#include "tedit/syntax_plugin.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

bool test_syntax(void);

static bool has_style(const TeditSyntaxSpan *spans, size_t count, TeditSyntaxStyle style) {
    size_t index;
    for (index = 0U; index < count; index++) if (spans[index].style == style) return true;
    return false;
}

static bool test_markdown_syntax(void) {
    TeditSyntaxDefinition definition;
    TeditSyntaxState state = { 0 };
    TeditSyntaxSpan spans[64];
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
    if (!tedit_syntax_detect("/tmp/README.md", NULL, 0U, &definition) ||
        definition.flavor != TEDIT_SYNTAX_MARKDOWN ||
        strcmp(definition.id, "markdown") != 0 ||
        !tedit_syntax_definition_matches(
            &definition, "/tmp/notes.markdown", NULL, 0U) ||
        tedit_syntax_definition_matches(
            &definition, "/tmp/notes.md.c", NULL, 0U)) {
        return false;
    }
    count = tedit_syntax_tokenize(
        &definition, heading, sizeof(heading) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TEDIT_SYNTAX_PREPROCESSOR) ||
        !has_style(spans, count, TEDIT_SYNTAX_KEYWORD) ||
        !has_style(spans, count, TEDIT_SYNTAX_TYPE)) return false;
    count = tedit_syntax_tokenize(
        &definition, inline_text, sizeof(inline_text) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TEDIT_SYNTAX_OPERATOR) ||
        !has_style(spans, count, TEDIT_SYNTAX_BUILTIN) ||
        !has_style(spans, count, TEDIT_SYNTAX_STRING) ||
        !has_style(spans, count, TEDIT_SYNTAX_KEYWORD) ||
        !has_style(spans, count, TEDIT_SYNTAX_TYPE)) return false;
    count = tedit_syntax_tokenize(
        &definition, comment_start, sizeof(comment_start) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TEDIT_SYNTAX_COMMENT) ||
        !state.in_block_comment) return false;
    count = tedit_syntax_tokenize(
        &definition, comment_end, sizeof(comment_end) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TEDIT_SYNTAX_COMMENT) ||
        state.in_block_comment) return false;
    count = tedit_syntax_tokenize(
        &definition, fence_open, sizeof(fence_open) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TEDIT_SYNTAX_PREPROCESSOR) ||
        !state.in_markdown_fence || state.markdown_fence_char != (uint8_t)'`' ||
        state.markdown_fence_length != 3U) return false;
    count = tedit_syntax_tokenize(
        &definition, fence_body, sizeof(fence_body) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TEDIT_SYNTAX_STRING) ||
        !state.in_markdown_fence) return false;
    (void)tedit_syntax_tokenize(
        &definition, fence_short, sizeof(fence_short) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    if (!state.in_markdown_fence) return false;
    count = tedit_syntax_tokenize(
        &definition, fence_close, sizeof(fence_close) - 1U, &state,
        spans, sizeof(spans) / sizeof(spans[0]));
    return has_style(spans, count, TEDIT_SYNTAX_PREPROCESSOR) &&
           !state.in_markdown_fence;
}

/* Pathological Markdown lines must tokenize in linear time; the old '<' scan was quadratic. */
static bool test_markdown_linear_scan(void) {
    enum { TEST_MARKDOWN_LINE = 1024 * 1024 };
    static const char *const fragments[] = { "<", "<a", "<\r", "[", "![", "`", "*a", "_" };
    static uint8_t line[TEST_MARKDOWN_LINE];
    TeditSyntaxDefinition definition;
    TeditSyntaxSpan spans[64];
    size_t fragment;
    clock_t started = clock();
    tedit_syntax_builtin_markdown(&definition);
    for (fragment = 0U; fragment < sizeof(fragments) / sizeof(fragments[0]); fragment++) {
        TeditSyntaxState state = { 0 };
        size_t fragment_length = strlen(fragments[fragment]), length = 0U;
        while (length + fragment_length <= sizeof(line)) {
            memcpy(line + length, fragments[fragment], fragment_length);
            length += fragment_length;
        }
        (void)tedit_syntax_tokenize(&definition, line, length, &state,
                                     spans, sizeof(spans) / sizeof(spans[0]));
    }
    /* Each line is 1 MiB; a quadratic scan takes minutes, the linear one milliseconds. */
    if (started == (clock_t)-1) return true;
    return (double)(clock() - started) / (double)CLOCKS_PER_SEC < 20.0;
}

static bool fake_plugin_tokenize(const uint8_t *line, size_t length, uint64_t *state,
                                 TeditSyntaxSpan *spans, size_t span_capacity,
                                 size_t *span_count) {
    (void)line; (void)state;
    if (span_capacity == 0U) return false;
    spans[0] = (TeditSyntaxSpan){
        .start = 0U, .length = length, .style = TEDIT_SYNTAX_KEYWORD
    };
    *span_count = 1U;
    return true;
}

#if TEDIT_HAVE_DLOPEN
static bool test_copy_file(const char *source, const char *destination, mode_t mode) {
    uint8_t buffer[8192];
    bool ok = true;
    int input = open(source, O_RDONLY | O_CLOEXEC);
    int output = open(destination, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (input < 0 || output < 0) ok = false;
    while (ok) {
        ssize_t count = read(input, buffer, sizeof(buffer));
        if (count == 0) break;
        if (count < 0 || write(output, buffer, (size_t)count) != count) ok = false;
    }
    if (output >= 0 && (fchmod(output, mode) != 0 || close(output) != 0)) ok = false;
    if (input >= 0) (void)close(input);
    return ok;
}

static bool test_marker_absent(const char *marker) {
    struct stat status;
    return stat(marker, &status) != 0;
}

/* Plugin identity is verified on the opened file before dlopen() can run plugin code. */
static bool test_plugin_identity_load(void) {
    char directory[] = "/tmp/tedit-plugin-load-XXXXXX";
    char plugin_path[128], moved_path[128], other_path[128], marker[128], error[256];
    const char *saved_marker = getenv("TEDIT_TEST_PLUGIN_MARKER");
    char *previous_marker = saved_marker != NULL ? strdup(saved_marker) : NULL;
    TeditSyntaxPluginIdentity identity, changed;
    TeditSyntaxPlugin plugin;
    bool ok = false;
    if ((saved_marker != NULL && previous_marker == NULL) || mkdtemp(directory) == NULL) {
        free(previous_marker);
        return false;
    }
    (void)snprintf(plugin_path, sizeof(plugin_path), "%s/fake.so", directory);
    (void)snprintf(moved_path, sizeof(moved_path), "%s/moved.so", directory);
    (void)snprintf(marker, sizeof(marker), "%s/marker", directory);
    (void)snprintf(other_path, sizeof(other_path), "%s/bash.so", directory);
    memset(&plugin, 0, sizeof(plugin));
    if (!test_copy_file("build/test-fake-syntax.so", plugin_path, 0755) ||
        !test_copy_file("build/plugins/tedit-bash-syntax.so", other_path, 0755) ||
        setenv("TEDIT_TEST_PLUGIN_MARKER", marker, 1) != 0 ||
        !tedit_syntax_plugin_inspect(plugin_path, &identity, error, sizeof(error))) goto cleanup;
    /* A stale identity is rejected before the plugin entry point runs. */
    changed = identity; changed.mtime_nanoseconds++;
    if (tedit_syntax_plugin_load_identity(&changed, &plugin, error, sizeof(error)) || plugin.loaded ||
        error[0] == '\0' || !test_marker_absent(marker)) goto cleanup;
    changed = identity; changed.size++;
    if (tedit_syntax_plugin_load_identity(&changed, &plugin, error, sizeof(error)) ||
        !test_marker_absent(marker)) goto cleanup;
    /* The approved file loads. */
    if (!tedit_syntax_plugin_load_identity(&identity, &plugin, error, sizeof(error)) || !plugin.loaded ||
        test_marker_absent(marker)) goto cleanup;
    tedit_syntax_plugin_unload(&plugin);
    if (unlink(marker) != 0) goto cleanup;
    /* Files writable by other users load only from a private copy (Linux) or not at all. */
    if (chmod(plugin_path, 0777) != 0) goto cleanup;
#if defined(__linux__)
    if (!tedit_syntax_plugin_load_identity(&identity, &plugin, error, sizeof(error)) ||
        test_marker_absent(marker)) goto cleanup;
    tedit_syntax_plugin_unload(&plugin);
    if (unlink(marker) != 0) goto cleanup;
#else
    if (tedit_syntax_plugin_load_identity(&identity, &plugin, error, sizeof(error)) ||
        !test_marker_absent(marker)) goto cleanup;
#endif
    if (chmod(plugin_path, 0755) != 0) goto cleanup;
    /* A symlink in place of the approved file is not followed, even to the same inode. */
    if (rename(plugin_path, moved_path) != 0 || symlink(moved_path, plugin_path) != 0) goto cleanup;
    if (tedit_syntax_plugin_load_identity(&identity, &plugin, error, sizeof(error)) ||
        !test_marker_absent(marker)) goto cleanup;
    /* A replacement file with a different inode is rejected. */
    if (unlink(plugin_path) != 0 || !test_copy_file(moved_path, plugin_path, 0755) ||
        tedit_syntax_plugin_load_identity(&identity, &plugin, error, sizeof(error)) ||
        !test_marker_absent(marker)) goto cleanup;
    /*
     * Loading one file twice and unloading one copy must not leave a reused
     * /proc/self/fd name pointing at it: the next plugin must be itself.
     */
    {
        TeditSyntaxPlugin second, other;
        memset(&second, 0, sizeof(second)); memset(&other, 0, sizeof(other));
        if (!tedit_syntax_plugin_load(moved_path, &plugin, error, sizeof(error)) ||
            !tedit_syntax_plugin_load(moved_path, &second, error, sizeof(error))) {
            tedit_syntax_plugin_unload(&second); goto cleanup;
        }
        tedit_syntax_plugin_unload(&second);
        if (!tedit_syntax_plugin_load(other_path, &other, error, sizeof(error)) ||
            strcmp(other.id, "bash") != 0 || strcmp(plugin.id, "fake-native") != 0) {
            tedit_syntax_plugin_unload(&other); goto cleanup;
        }
        tedit_syntax_plugin_unload(&other);
    }
    ok = true;
cleanup:
    if (plugin.loaded) tedit_syntax_plugin_unload(&plugin);
    (void)unlink(marker); (void)unlink(plugin_path); (void)unlink(moved_path); (void)unlink(other_path);
    (void)rmdir(directory);
    if (previous_marker != NULL) (void)setenv("TEDIT_TEST_PLUGIN_MARKER", previous_marker, 1);
    else (void)unsetenv("TEDIT_TEST_PLUGIN_MARKER");
    free(previous_marker);
    return ok;
}
#endif

bool test_syntax(void) {
    TeditSyntaxDefinition definition, loaded;
    TeditSyntaxState state = { 0 };
    TeditSyntaxSpan spans[64];
    static const uint8_t c_line[] = "int main(void) { /* comment";
    static const uint8_t c_next[] = "continued */ return 42; }";
    static const uint8_t py_line[] = "def hello(name): # greeting";
    char path[] = "/tmp/tedit-syntax-XXXXXX";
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
    TeditSyntaxPluginDescriptorV1 descriptor = {
        .abi_version = TEDIT_SYNTAX_PLUGIN_ABI_V1,
        .struct_size = sizeof(descriptor),
        .id = "fake",
        .name = "Fake",
        .extensions = "fake",
        .filenames = "",
        .shebang = "",
        .max_line_bytes = 4096U,
        .tokenize_line = fake_plugin_tokenize
    };
    if (!tedit_syntax_plugin_validate_descriptor(&descriptor, error, sizeof(error))) {
        return false;
    }
    descriptor.abi_version++;
    if (tedit_syntax_plugin_validate_descriptor(&descriptor, error, sizeof(error))) {
        return false;
    }
#if TEDIT_HAVE_DLOPEN
    {
        TeditSyntaxPlugin plugin;
        uint64_t plugin_state = 0U;
        size_t plugin_count = 0U;
        memset(&plugin, 0, sizeof(plugin));
        if (!tedit_syntax_plugin_load("build/test-fake-syntax.so", &plugin,
                                       error, sizeof(error)) ||
            !tedit_syntax_plugin_matches(&plugin, "/tmp/example.fakesyn",
                                          NULL, 0U) ||
            !tedit_syntax_plugin_tokenize(
                &plugin, c_line, sizeof(c_line) - 1U, &plugin_state,
                spans, sizeof(spans) / sizeof(spans[0]), &plugin_count) ||
            plugin_count != 1U || plugin_state != 1U ||
            spans[0].style != TEDIT_SYNTAX_KEYWORD) {
            tedit_syntax_plugin_unload(&plugin); return false;
        }
        tedit_syntax_plugin_unload(&plugin);
    }
    if (!test_plugin_identity_load()) return false;
#endif
    tedit_syntax_builtin_c(&definition);
    count = tedit_syntax_tokenize(&definition, c_line, sizeof(c_line) - 1U,
                                   &state, spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TEDIT_SYNTAX_TYPE) ||
        !has_style(spans, count, TEDIT_SYNTAX_COMMENT) || !state.in_block_comment) return false;
    count = tedit_syntax_tokenize(&definition, c_next, sizeof(c_next) - 1U,
                                   &state, spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TEDIT_SYNTAX_COMMENT) ||
        !has_style(spans, count, TEDIT_SYNTAX_KEYWORD) || state.in_block_comment) return false;
    tedit_syntax_builtin_python(&definition); memset(&state, 0, sizeof(state));
    count = tedit_syntax_tokenize(&definition, py_line, sizeof(py_line) - 1U,
                                   &state, spans, sizeof(spans) / sizeof(spans[0]));
    if (!has_style(spans, count, TEDIT_SYNTAX_KEYWORD) ||
        !has_style(spans, count, TEDIT_SYNTAX_COMMENT)) return false;
    if (!test_markdown_syntax() || !test_markdown_linear_scan()) return false;
    fd = mkstemp(path);
    if (fd < 0 || write(fd, config, sizeof(config) - 1U) != (ssize_t)(sizeof(config) - 1U) ||
        close(fd) != 0) {
        if (fd >= 0) (void)close(fd);
        (void)unlink(path); return false;
    }
    if (!tedit_syntax_definition_load(path, &loaded, error, sizeof(error)) ||
        strcmp(loaded.id, "rust") != 0 ||
        !tedit_syntax_definition_matches(&loaded, "/tmp/example.rs", NULL, 0U) ||
        tedit_syntax_definition_matches(&loaded, "/tmp/example.c", NULL, 0U)) {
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
            (void)tedit_syntax_definition_parse(
                malformed, (size_t)(random % (uint32_t)sizeof(malformed)),
                &loaded, error, sizeof(error));
        }
    }
    (void)unlink(path);
    return true;
}
