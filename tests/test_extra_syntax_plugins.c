#include "tuicon/syntax_plugin.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

bool test_extra_syntax_plugins(void);

#if TUICON_HAVE_DLOPEN
static bool extra_has_style(
    const uint8_t *line, const TuiconSyntaxSpan *spans, size_t span_count,
    const char *text, TuiconSyntaxStyle style) {
    const char *cursor = (const char *)line;
    size_t length = strlen(text);
    while (true) {
        const char *found = strstr(cursor, text);
        size_t offset, index;
        if (found == NULL) return false;
        offset = (size_t)(found - (const char *)line);
        for (index = 0U; index < span_count; index++) {
            if (spans[index].style == style &&
                spans[index].start <= offset &&
                spans[index].length >= length &&
                offset - spans[index].start <=
                spans[index].length - length) {
                return true;
            }
        }
        cursor = found + 1;
    }
}

static bool extra_tokenize(
    const TuiconSyntaxPlugin *plugin, const uint8_t *line, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    return tuicon_syntax_plugin_tokenize(
        plugin, line, strlen((const char *)line), state, spans,
        span_capacity, span_count);
}

static bool extra_stress_plugin(
    const TuiconSyntaxPlugin *plugin, uint32_t seed) {
    TuiconSyntaxSpan spans[64];
    uint8_t line[256];
    uint32_t random = seed;
    size_t iteration;
    for (iteration = 0U; iteration < 1500U; iteration++) {
        uint64_t state;
        size_t length, capacity, count = 0U, index, previous_end = 0U;
        random = random * 1664525U + 1013904223U;
        length = (size_t)(random % (uint32_t)sizeof(line));
        for (index = 0U; index < length; index++) {
            random = random * 1664525U + 1013904223U;
            line[index] = (uint8_t)(random >> 24U);
        }
        random = random * 1664525U + 1013904223U;
        state = ((uint64_t)random << 32U) |
                (uint64_t)(random ^ UINT32_C(0x5a5aa5a5));
        capacity = (size_t)(
            random % (uint32_t)(
                sizeof(spans) / sizeof(spans[0]) + 1U));
        if (!tuicon_syntax_plugin_tokenize(
                plugin, line, length, &state, spans, capacity, &count) ||
            count > capacity) {
            return false;
        }
        for (index = 0U; index < count; index++) {
            if (spans[index].start < previous_end ||
                spans[index].start > length ||
                spans[index].length >
                length - spans[index].start) {
                return false;
            }
            previous_end = spans[index].start + spans[index].length;
        }
    }
    return true;
}

static bool test_bash_plugin(void) {
    static const uint8_t shebang[] = "#!/usr/bin/env bash";
    static const uint8_t shell[] =
        "name=tuicon; if [[ -n $HOME ]]; then echo \"ready\"; fi # done";
    static const uint8_t quote_start[] = "message='first";
    static const uint8_t quote_end[] = "second'";
    static const uint8_t heredoc_start[] = "cat <<-'PAYLOAD'";
    static const uint8_t heredoc_body[] = "hello $USER";
    static const uint8_t heredoc_end[] = "\tPAYLOAD";
    TuiconSyntaxPlugin plugin;
    TuiconSyntaxSpan spans[96];
    char error[160];
    uint64_t state = 0U;
    size_t count = 0U;
    bool ok = false;
    memset(&plugin, 0, sizeof(plugin));
    if (!tuicon_syntax_plugin_load(
            "build/plugins/tuicon-bash-syntax.so", &plugin,
            error, sizeof(error)) ||
        strcmp(plugin.id, "bash") != 0 ||
        !tuicon_syntax_plugin_matches(
            &plugin, "/tmp/build.sh", NULL, 0U) ||
        !tuicon_syntax_plugin_matches(
            &plugin, "/tmp/.bashrc", NULL, 0U) ||
        tuicon_syntax_plugin_matches(
            &plugin, "/tmp/build.php", NULL, 0U)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, shebang, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            shebang, spans, count, "#!/usr/bin/env bash",
            TUICON_SYNTAX_PREPROCESSOR)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, shell, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            shell, spans, count, "name", TUICON_SYNTAX_TYPE) ||
        !extra_has_style(
            shell, spans, count, "if", TUICON_SYNTAX_KEYWORD) ||
        !extra_has_style(
            shell, spans, count, "$HOME", TUICON_SYNTAX_BUILTIN) ||
        !extra_has_style(
            shell, spans, count, "echo", TUICON_SYNTAX_BUILTIN) ||
        !extra_has_style(
            shell, spans, count, "\"ready\"", TUICON_SYNTAX_STRING) ||
        !extra_has_style(
            shell, spans, count, "# done", TUICON_SYNTAX_COMMENT)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, quote_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !extra_has_style(
            quote_start, spans, count, "'first",
            TUICON_SYNTAX_STRING) ||
        !extra_tokenize(
            &plugin, quote_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            quote_end, spans, count, "second'",
            TUICON_SYNTAX_STRING)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, heredoc_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !extra_has_style(
            heredoc_start, spans, count, "<<-'PAYLOAD'",
            TUICON_SYNTAX_PREPROCESSOR) ||
        !extra_tokenize(
            &plugin, heredoc_body, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !extra_has_style(
            heredoc_body, spans, count, "hello $USER",
            TUICON_SYNTAX_STRING) ||
        !extra_tokenize(
            &plugin, heredoc_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            heredoc_end, spans, count, "PAYLOAD",
            TUICON_SYNTAX_PREPROCESSOR) ||
        !extra_stress_plugin(&plugin, UINT32_C(0x42415348))) {
        goto done;
    }
    ok = true;
done:
    tuicon_syntax_plugin_unload(&plugin);
    return ok;
}

static bool test_php_plugin(void) {
    static const uint8_t mixed[] =
        "<div><?php $name=\"TUICON\"; if (true) echo $name; ?></div>";
    static const uint8_t comment_start[] = "<?php /* first";
    static const uint8_t comment_end[] =
        "second */ function render(string $value): void {";
    static const uint8_t close_and_echo[] =
        "return; } ?><span><?= count($items) ?></span>";
    static const uint8_t web_mix[] =
        "<style>.x{color:<?php echo $color; ?>}</style>"
        "<script>const x=<?= $value ?>;</script>";
    static const uint8_t attribute_mix[] =
        "<div class=\"<?= $active ?>\" "
        "style=\"color:<?php echo $color; ?>\">";
    static const uint8_t php_string[] =
        "<?php echo \"not ?> closed\"; ?>";
    static const uint8_t heredoc_start[] =
        "<?php $message = <<<TEXT";
    static const uint8_t heredoc_body[] =
        "<strong>$name</strong>";
    static const uint8_t heredoc_end[] = "    TEXT;";
    static const uint8_t heredoc_close[] =
        "echo $message; ?>";
    TuiconSyntaxPlugin plugin;
    TuiconSyntaxSpan spans[128];
    char error[160];
    uint64_t state = 0U;
    size_t count = 0U;
    bool ok = false;
    memset(&plugin, 0, sizeof(plugin));
    if (!tuicon_syntax_plugin_load(
            "build/plugins/tuicon-php-syntax.so", &plugin,
            error, sizeof(error)) ||
        strcmp(plugin.id, "php") != 0 ||
        !tuicon_syntax_plugin_matches(
            &plugin, "/tmp/index.php", NULL, 0U) ||
        tuicon_syntax_plugin_matches(
            &plugin, "/tmp/index.html", NULL, 0U)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, mixed, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            mixed, spans, count, "div", TUICON_SYNTAX_KEYWORD) ||
        !extra_has_style(
            mixed, spans, count, "<?php",
            TUICON_SYNTAX_PREPROCESSOR) ||
        !extra_has_style(
            mixed, spans, count, "$name", TUICON_SYNTAX_BUILTIN) ||
        !extra_has_style(
            mixed, spans, count, "\"TUICON\"",
            TUICON_SYNTAX_STRING) ||
        !extra_has_style(
            mixed, spans, count, "if", TUICON_SYNTAX_KEYWORD) ||
        !extra_has_style(
            mixed, spans, count, "true", TUICON_SYNTAX_TYPE) ||
        !extra_has_style(
            mixed, spans, count, "echo", TUICON_SYNTAX_KEYWORD)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, comment_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !extra_has_style(
            comment_start, spans, count, "/* first",
            TUICON_SYNTAX_COMMENT) ||
        !extra_tokenize(
            &plugin, comment_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !extra_has_style(
            comment_end, spans, count, "second */",
            TUICON_SYNTAX_COMMENT) ||
        !extra_has_style(
            comment_end, spans, count, "function",
            TUICON_SYNTAX_KEYWORD) ||
        !extra_has_style(
            comment_end, spans, count, "string",
            TUICON_SYNTAX_TYPE) ||
        !extra_has_style(
            comment_end, spans, count, "$value",
            TUICON_SYNTAX_BUILTIN) ||
        !extra_has_style(
            comment_end, spans, count, "void",
            TUICON_SYNTAX_TYPE)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, close_and_echo, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            close_and_echo, spans, count, "return",
            TUICON_SYNTAX_KEYWORD) ||
        !extra_has_style(
            close_and_echo, spans, count, "count",
            TUICON_SYNTAX_BUILTIN) ||
        !extra_has_style(
            close_and_echo, spans, count, "$items",
            TUICON_SYNTAX_BUILTIN)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, web_mix, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            web_mix, spans, count, ".x", TUICON_SYNTAX_KEYWORD) ||
        !extra_has_style(
            web_mix, spans, count, "color", TUICON_SYNTAX_TYPE) ||
        !extra_has_style(
            web_mix, spans, count, "$color",
            TUICON_SYNTAX_BUILTIN) ||
        !extra_has_style(
            web_mix, spans, count, "const",
            TUICON_SYNTAX_KEYWORD) ||
        !extra_has_style(
            web_mix, spans, count, "$value",
            TUICON_SYNTAX_BUILTIN)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, attribute_mix, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            attribute_mix, spans, count, "$active",
            TUICON_SYNTAX_BUILTIN) ||
        !extra_has_style(
            attribute_mix, spans, count, "color",
            TUICON_SYNTAX_TYPE) ||
        !extra_has_style(
            attribute_mix, spans, count, "$color",
            TUICON_SYNTAX_BUILTIN)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, php_string, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            php_string, spans, count, "\"not ?> closed\"",
            TUICON_SYNTAX_STRING)) {
        goto done;
    }
    if (!extra_tokenize(
            &plugin, heredoc_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !extra_has_style(
            heredoc_start, spans, count, "<<<TEXT",
            TUICON_SYNTAX_PREPROCESSOR) ||
        !extra_tokenize(
            &plugin, heredoc_body, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !extra_has_style(
            heredoc_body, spans, count, "<strong>$name</strong>",
            TUICON_SYNTAX_STRING) ||
        !extra_tokenize(
            &plugin, heredoc_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !extra_has_style(
            heredoc_end, spans, count, "    TEXT",
            TUICON_SYNTAX_PREPROCESSOR) ||
        !extra_tokenize(
            &plugin, heredoc_close, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            heredoc_close, spans, count, "echo",
            TUICON_SYNTAX_KEYWORD) ||
        !extra_stress_plugin(&plugin, UINT32_C(0x50485021))) {
        goto done;
    }
    ok = true;
done:
    tuicon_syntax_plugin_unload(&plugin);
    return ok;
}

static bool test_twig_plugin(void) {
    static const uint8_t mixed[] =
        "<div class=\"{{ active ? 'on' : 'off' }}\">"
        "{% if user %}{{ user.name }}{% endif %}</div>";
    static const uint8_t web_mix[] =
        "<style>.card{color:{{ theme.color }};}</style>"
        "<script>const x={{ value|default(0) }};</script>";
    static const uint8_t comment_start[] = "{# first";
    static const uint8_t comment_end[] =
        "second #}<p>{{ include('x.html') }}</p>";
    static const uint8_t string_start[] = "{% set title = \"first";
    static const uint8_t string_end[] =
        "second\" %}<h1>{{ title }}</h1>";
    static const uint8_t unquoted_attribute[] =
        "<input value={{ value|default('x') }}>";
    TuiconSyntaxPlugin plugin;
    TuiconSyntaxSpan spans[128];
    char error[160];
    uint64_t state = 0U;
    size_t count = 0U;
    unsigned stage = 1U;
    bool ok = false;
    memset(&plugin, 0, sizeof(plugin));
    if (!tuicon_syntax_plugin_load(
            "build/plugins/tuicon-twig-syntax.so", &plugin,
            error, sizeof(error)) ||
        strcmp(plugin.id, "twig") != 0 ||
        !tuicon_syntax_plugin_matches(
            &plugin, "/tmp/page.html.twig", NULL, 0U) ||
        tuicon_syntax_plugin_matches(
            &plugin, "/tmp/page.html", NULL, 0U)) {
        goto done;
    }
    stage = 2U;
    if (!extra_tokenize(
            &plugin, mixed, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count)) {
        stage = 20U;
        goto done;
    }
    if (state != 0U) {
        stage = 21U;
        goto done;
    }
    if (!extra_has_style(
            mixed, spans, count, "div", TUICON_SYNTAX_KEYWORD)) {
        stage = 22U;
        goto done;
    }
    if (!extra_has_style(
            mixed, spans, count, "{{",
            TUICON_SYNTAX_PREPROCESSOR)) {
        stage = 23U;
        goto done;
    }
    if (!extra_has_style(
            mixed, spans, count, "'on'", TUICON_SYNTAX_STRING)) {
        stage = 24U;
        goto done;
    }
    if (!extra_has_style(
            mixed, spans, count, "if", TUICON_SYNTAX_KEYWORD)) {
        stage = 25U;
        goto done;
    }
    if (!extra_has_style(
            mixed, spans, count, "endif", TUICON_SYNTAX_KEYWORD)) {
        stage = 26U;
        goto done;
    }
    stage = 3U;
    if (!extra_tokenize(
            &plugin, web_mix, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count)) {
        stage = 30U;
        goto done;
    }
    if (state != 0U) {
        stage = 31U;
        goto done;
    }
    if (!extra_has_style(
            web_mix, spans, count, ".card",
            TUICON_SYNTAX_KEYWORD)) {
        stage = 32U;
        goto done;
    }
    if (!extra_has_style(
            web_mix, spans, count, "color",
            TUICON_SYNTAX_TYPE)) {
        stage = 33U;
        goto done;
    }
    if (!extra_has_style(
            web_mix, spans, count, "const",
            TUICON_SYNTAX_KEYWORD)) {
        stage = 34U;
        goto done;
    }
    if (!extra_has_style(
            web_mix, spans, count, "default",
            TUICON_SYNTAX_BUILTIN)) {
        stage = 35U;
        goto done;
    }
    if (!extra_has_style(
            web_mix, spans, count, "0",
            TUICON_SYNTAX_NUMBER)) {
        stage = 36U;
        goto done;
    }
    stage = 4U;
    if (!extra_tokenize(
            &plugin, comment_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count)) {
        stage = 40U;
        goto done;
    }
    if (state == 0U) {
        stage = 41U;
        goto done;
    }
    if (!extra_has_style(
            comment_start, spans, count, " first",
            TUICON_SYNTAX_COMMENT)) {
        stage = 42U;
        goto done;
    }
    if (!extra_tokenize(
            &plugin, comment_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count)) {
        stage = 43U;
        goto done;
    }
    if (state != 0U) {
        stage = 44U;
        goto done;
    }
    if (!extra_has_style(
            comment_end, spans, count, "second ",
            TUICON_SYNTAX_COMMENT)) {
        stage = 45U;
        goto done;
    }
    if (!extra_has_style(
            comment_end, spans, count, "include",
            TUICON_SYNTAX_BUILTIN)) {
        stage = 46U;
        goto done;
    }
    if (!extra_has_style(
            comment_end, spans, count, "'x.html'",
            TUICON_SYNTAX_STRING)) {
        stage = 47U;
        goto done;
    }
    stage = 5U;
    if (!extra_tokenize(
            &plugin, string_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !extra_has_style(
            string_start, spans, count, "\"first",
            TUICON_SYNTAX_STRING) ||
        !extra_tokenize(
            &plugin, string_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            string_end, spans, count, "second\"",
            TUICON_SYNTAX_STRING)) {
        goto done;
    }
    stage = 6U;
    if (!extra_tokenize(
            &plugin, unquoted_attribute, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !extra_has_style(
            unquoted_attribute, spans, count, "value",
            TUICON_SYNTAX_TYPE) ||
        !extra_has_style(
            unquoted_attribute, spans, count, "default",
            TUICON_SYNTAX_BUILTIN) ||
        !extra_has_style(
            unquoted_attribute, spans, count, "'x'",
            TUICON_SYNTAX_STRING) ||
        !extra_stress_plugin(&plugin, UINT32_C(0x54574947))) {
        goto done;
    }
    ok = true;
done:
    if (!ok) {
        (void)fprintf(stderr, "Twig syntax stage %u failed\n", stage);
    }
    tuicon_syntax_plugin_unload(&plugin);
    return ok;
}
#endif

bool test_extra_syntax_plugins(void) {
#if TUICON_HAVE_DLOPEN
    if (!test_bash_plugin()) {
        (void)fprintf(stderr, "bash syntax plugin test failed\n");
        return false;
    }
    if (!test_php_plugin()) {
        (void)fprintf(stderr, "PHP syntax plugin test failed\n");
        return false;
    }
    if (!test_twig_plugin()) {
        (void)fprintf(stderr, "Twig syntax plugin test failed\n");
        return false;
    }
    return true;
#else
    return true;
#endif
}
