#include "tedit/syntax_plugin.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

bool test_html_syntax_plugin(void);

#if TEDIT_HAVE_DLOPEN
static bool html_test_has_style(
    const uint8_t *line, const TeditSyntaxSpan *spans, size_t span_count,
    const char *text, TeditSyntaxStyle style) {
    const char *found = strstr((const char *)line, text);
    size_t offset, length, index;
    if (found == NULL) return false;
    offset = (size_t)(found - (const char *)line);
    length = strlen(text);
    for (index = 0U; index < span_count; index++) {
        if (spans[index].style == style &&
            spans[index].start <= offset &&
            spans[index].length >= length &&
            offset - spans[index].start <=
            spans[index].length - length) {
            return true;
        }
    }
    return false;
}

static bool html_test_tokenize(
    const TeditSyntaxPlugin *plugin, const uint8_t *line, uint64_t *state,
    TeditSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    return tedit_syntax_plugin_tokenize(
        plugin, line, strlen((const char *)line), state, spans,
        span_capacity, span_count);
}

static bool html_test_stress(
    const TeditSyntaxPlugin *plugin, uint32_t seed) {
    TeditSyntaxSpan spans[64];
    uint8_t random_line[256];
    uint32_t random = seed;
    size_t iteration;
    for (iteration = 0U; iteration < 2000U; iteration++) {
        uint64_t state;
        size_t count = 0U;
        size_t index;
        size_t length;
        size_t capacity;
        size_t previous_end = 0U;
        random = random * 1664525U + 1013904223U;
        length = (size_t)(random % (uint32_t)sizeof(random_line));
        for (index = 0U; index < length; index++) {
            random = random * 1664525U + 1013904223U;
            random_line[index] = (uint8_t)(random >> 24U);
        }
        random = random * 1664525U + 1013904223U;
        state = ((uint64_t)random << 32U) |
                (uint64_t)(random ^ 0xa5a5a5a5U);
        capacity = (size_t)(random %
                   (uint32_t)(sizeof(spans) / sizeof(spans[0]) + 1U));
        if (!tedit_syntax_plugin_tokenize(
                plugin, random_line, length, &state, spans,
                capacity, &count) ||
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
#endif

bool test_html_syntax_plugin(void) {
#if TEDIT_HAVE_DLOPEN
    static const uint8_t doctype[] = "<!DOCTYPE html>";
    static const uint8_t markup[] =
        "<div class=\"hero\" data-id=42>&amp; Hi</div><!-- open";
    static const uint8_t comment_end[] =
        "continued --> <br disabled>";
    static const uint8_t attribute_start[] = "<a title=\"first";
    static const uint8_t attribute_end[] =
        "second\" href=/docs/start>link</a>";
    static const uint8_t script_start[] =
        "<script type=\"module\">if (a < b) text = \"</div>\";";
    static const uint8_t script_end[] =
        "const x = 1;</script><p>ok &amp;</p>";
    static const uint8_t script_comment_start[] =
        "<script>/* JavaScript starts here";
    static const uint8_t script_comment_end[] =
        "and ends here */ const ready = true;</script>";
    static const uint8_t style_start[] =
        "<style>.card { color: #fff; display: grid; /* CSS starts";
    static const uint8_t style_end[] =
        "and ends */ margin: 1.5rem; }</style><section>";
    static const uint8_t mixed_web[] =
        "<main><style>#app{display:flex}</style>"
        "<script>const answer=42;console.log(`ready`);</script></main>";
    static const uint8_t inline_web[] =
        "<button style=\"color:#fff;display:grid\" "
        "onclick='const active=true; return active'>Go</button>";
    static const uint8_t inline_style_start[] =
        "<div style=\"color:red; /* inline CSS";
    static const uint8_t inline_style_end[] =
        "continues */ display:flex\" onclick=\"return true\">";
    static const uint8_t javascript_line[] =
        "const answer = \"web\"; console.log(answer); // note";
    static const uint8_t javascript_template_start[] =
        "let message = `first";
    static const uint8_t javascript_template_end[] =
        "second`; return message;";
    static const uint8_t css_line[] =
        ".panel { color: #12abef; display: grid; width: 50%; }";
    static const uint8_t css_comment_start[] = "body { /* first";
    static const uint8_t css_comment_end[] =
        "second */ margin: 2rem; }";
    static const uint8_t cdata_start[] = "<![CDATA[first";
    static const uint8_t cdata_end[] = "second]]><em>x</em>";
    static const uint8_t processing_start[] = "<?xml version=\"1.0\"";
    static const uint8_t processing_end[] = "?><html>";
    TeditSyntaxPlugin plugin;
    TeditSyntaxSpan spans[64];
    char error[160];
    uint64_t state = 0U;
    size_t count = 0U;
    bool ok = false;
    memset(&plugin, 0, sizeof(plugin));
    if (!tedit_syntax_plugin_load(
            "build/plugins/tedit-html-syntax.so", &plugin,
            error, sizeof(error)) ||
        strcmp(plugin.id, "html") != 0 ||
        strcmp(plugin.name, "HTML") != 0 ||
        !tedit_syntax_plugin_matches(
            &plugin, "/tmp/index.html", NULL, 0U) ||
        !tedit_syntax_plugin_matches(
            &plugin, "/tmp/page.xhtml", NULL, 0U) ||
        !tedit_syntax_plugin_matches(
            &plugin, "/tmp/INDEX.HTML", NULL, 0U) ||
        tedit_syntax_plugin_matches(
            &plugin, "/tmp/index.txt", NULL, 0U)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, doctype, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            doctype, spans, count, "<!DOCTYPE html>",
            TEDIT_SYNTAX_PREPROCESSOR)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, markup, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !html_test_has_style(
            markup, spans, count, "div", TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            markup, spans, count, "class", TEDIT_SYNTAX_TYPE) ||
        !html_test_has_style(
            markup, spans, count, "\"hero\"", TEDIT_SYNTAX_STRING) ||
        !html_test_has_style(
            markup, spans, count, "42", TEDIT_SYNTAX_STRING) ||
        !html_test_has_style(
            markup, spans, count, "&amp;", TEDIT_SYNTAX_BUILTIN) ||
        !html_test_has_style(
            markup, spans, count, "<!-- open",
            TEDIT_SYNTAX_COMMENT)) {
        goto done;
    }
    if (!html_test_tokenize(
            &plugin, comment_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            comment_end, spans, count, "continued -->",
            TEDIT_SYNTAX_COMMENT) ||
        !html_test_has_style(
            comment_end, spans, count, "br", TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            comment_end, spans, count, "disabled", TEDIT_SYNTAX_TYPE)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, attribute_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !html_test_has_style(
            attribute_start, spans, count, "title",
            TEDIT_SYNTAX_TYPE) ||
        !html_test_has_style(
            attribute_start, spans, count, "\"first",
            TEDIT_SYNTAX_STRING)) {
        goto done;
    }
    if (!html_test_tokenize(
            &plugin, attribute_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            attribute_end, spans, count, "second\"",
            TEDIT_SYNTAX_STRING) ||
        !html_test_has_style(
            attribute_end, spans, count, "href",
            TEDIT_SYNTAX_TYPE) ||
        !html_test_has_style(
            attribute_end, spans, count, "/docs/start",
            TEDIT_SYNTAX_STRING)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, script_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !html_test_has_style(
            script_start, spans, count, "script",
            TEDIT_SYNTAX_KEYWORD) ||
        html_test_has_style(
            script_start, spans, count, "div",
            TEDIT_SYNTAX_KEYWORD)) {
        goto done;
    }
    if (!html_test_tokenize(
            &plugin, script_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            script_end, spans, count, "const",
            TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            script_end, spans, count, "1",
            TEDIT_SYNTAX_NUMBER) ||
        !html_test_has_style(
            script_end, spans, count, "script",
            TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            script_end, spans, count, "p", TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            script_end, spans, count, "&amp;",
            TEDIT_SYNTAX_BUILTIN)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, script_comment_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !html_test_has_style(
            script_comment_start, spans, count,
            "/* JavaScript starts here", TEDIT_SYNTAX_COMMENT)) {
        goto done;
    }
    if (!html_test_tokenize(
            &plugin, script_comment_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            script_comment_end, spans, count, "and ends here */",
            TEDIT_SYNTAX_COMMENT) ||
        !html_test_has_style(
            script_comment_end, spans, count, "const",
            TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            script_comment_end, spans, count, "true",
            TEDIT_SYNTAX_BUILTIN)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, style_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !html_test_has_style(
            style_start, spans, count, ".card",
            TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            style_start, spans, count, "color",
            TEDIT_SYNTAX_TYPE) ||
        !html_test_has_style(
            style_start, spans, count, "#fff",
            TEDIT_SYNTAX_NUMBER) ||
        !html_test_has_style(
            style_start, spans, count, "grid",
            TEDIT_SYNTAX_BUILTIN) ||
        !html_test_has_style(
            style_start, spans, count, "/* CSS starts",
            TEDIT_SYNTAX_COMMENT)) {
        goto done;
    }
    if (!html_test_tokenize(
            &plugin, style_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            style_end, spans, count, "and ends */",
            TEDIT_SYNTAX_COMMENT) ||
        !html_test_has_style(
            style_end, spans, count, "margin",
            TEDIT_SYNTAX_TYPE) ||
        !html_test_has_style(
            style_end, spans, count, "1.5rem",
            TEDIT_SYNTAX_NUMBER) ||
        !html_test_has_style(
            style_end, spans, count, "section",
            TEDIT_SYNTAX_KEYWORD)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, mixed_web, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            mixed_web, spans, count, "#app",
            TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            mixed_web, spans, count, "flex",
            TEDIT_SYNTAX_BUILTIN) ||
        !html_test_has_style(
            mixed_web, spans, count, "const",
            TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            mixed_web, spans, count, "42",
            TEDIT_SYNTAX_NUMBER) ||
        !html_test_has_style(
            mixed_web, spans, count, "console",
            TEDIT_SYNTAX_BUILTIN) ||
        !html_test_has_style(
            mixed_web, spans, count, "`ready`",
            TEDIT_SYNTAX_STRING)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, inline_web, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            inline_web, spans, count, "color",
            TEDIT_SYNTAX_TYPE) ||
        !html_test_has_style(
            inline_web, spans, count, "#fff",
            TEDIT_SYNTAX_NUMBER) ||
        !html_test_has_style(
            inline_web, spans, count, "grid",
            TEDIT_SYNTAX_BUILTIN) ||
        !html_test_has_style(
            inline_web, spans, count, "const",
            TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            inline_web, spans, count, "true",
            TEDIT_SYNTAX_BUILTIN) ||
        !html_test_has_style(
            inline_web, spans, count, "return",
            TEDIT_SYNTAX_KEYWORD)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, inline_style_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !html_test_has_style(
            inline_style_start, spans, count, "color",
            TEDIT_SYNTAX_TYPE) ||
        !html_test_has_style(
            inline_style_start, spans, count, "/* inline CSS",
            TEDIT_SYNTAX_COMMENT) ||
        !html_test_tokenize(
            &plugin, inline_style_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            inline_style_end, spans, count, "continues */",
            TEDIT_SYNTAX_COMMENT) ||
        !html_test_has_style(
            inline_style_end, spans, count, "display",
            TEDIT_SYNTAX_TYPE) ||
        !html_test_has_style(
            inline_style_end, spans, count, "flex",
            TEDIT_SYNTAX_BUILTIN) ||
        !html_test_has_style(
            inline_style_end, spans, count, "return",
            TEDIT_SYNTAX_KEYWORD)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, cdata_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !html_test_has_style(
            cdata_start, spans, count, "<![CDATA[first",
            TEDIT_SYNTAX_STRING)) {
        goto done;
    }
    if (!html_test_tokenize(
            &plugin, cdata_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            cdata_end, spans, count, "second]]>",
            TEDIT_SYNTAX_STRING) ||
        !html_test_has_style(
            cdata_end, spans, count, "em",
            TEDIT_SYNTAX_KEYWORD)) {
        goto done;
    }

    if (!html_test_tokenize(
            &plugin, processing_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !html_test_has_style(
            processing_start, spans, count, "<?xml version=\"1.0\"",
            TEDIT_SYNTAX_PREPROCESSOR)) {
        goto done;
    }
    if (!html_test_tokenize(
            &plugin, processing_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            processing_end, spans, count, "?>",
            TEDIT_SYNTAX_PREPROCESSOR) ||
        !html_test_has_style(
            processing_end, spans, count, "html",
            TEDIT_SYNTAX_KEYWORD)) {
        goto done;
    }

    if (!html_test_stress(&plugin, 0x48544d4cU)) goto done;

    tedit_syntax_plugin_unload(&plugin);
    memset(&plugin, 0, sizeof(plugin));
    state = 0U;
    if (!tedit_syntax_plugin_load(
            "build/plugins/tedit-javascript-syntax.so", &plugin,
            error, sizeof(error)) ||
        strcmp(plugin.id, "javascript") != 0 ||
        !tedit_syntax_plugin_matches(
            &plugin, "/tmp/application.js", NULL, 0U) ||
        tedit_syntax_plugin_matches(
            &plugin, "/tmp/application.css", NULL, 0U) ||
        !html_test_tokenize(
            &plugin, javascript_line, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            javascript_line, spans, count, "const",
            TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            javascript_line, spans, count, "\"web\"",
            TEDIT_SYNTAX_STRING) ||
        !html_test_has_style(
            javascript_line, spans, count, "console",
            TEDIT_SYNTAX_BUILTIN) ||
        !html_test_has_style(
            javascript_line, spans, count, "// note",
            TEDIT_SYNTAX_COMMENT)) {
        goto done;
    }
    if (!html_test_tokenize(
            &plugin, javascript_template_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !html_test_has_style(
            javascript_template_start, spans, count, "`first",
            TEDIT_SYNTAX_STRING) ||
        !html_test_tokenize(
            &plugin, javascript_template_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            javascript_template_end, spans, count, "second`",
            TEDIT_SYNTAX_STRING) ||
        !html_test_has_style(
            javascript_template_end, spans, count, "return",
            TEDIT_SYNTAX_KEYWORD)) {
        goto done;
    }
    if (!html_test_stress(&plugin, 0x4a415641U)) goto done;

    tedit_syntax_plugin_unload(&plugin);
    memset(&plugin, 0, sizeof(plugin));
    state = 0U;
    if (!tedit_syntax_plugin_load(
            "build/plugins/tedit-css-syntax.so", &plugin,
            error, sizeof(error)) ||
        strcmp(plugin.id, "css") != 0 ||
        !tedit_syntax_plugin_matches(
            &plugin, "/tmp/application.css", NULL, 0U) ||
        tedit_syntax_plugin_matches(
            &plugin, "/tmp/application.js", NULL, 0U) ||
        !html_test_tokenize(
            &plugin, css_line, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            css_line, spans, count, ".panel",
            TEDIT_SYNTAX_KEYWORD) ||
        !html_test_has_style(
            css_line, spans, count, "color",
            TEDIT_SYNTAX_TYPE) ||
        !html_test_has_style(
            css_line, spans, count, "#12abef",
            TEDIT_SYNTAX_NUMBER) ||
        !html_test_has_style(
            css_line, spans, count, "50%",
            TEDIT_SYNTAX_NUMBER)) {
        goto done;
    }
    if (!html_test_tokenize(
            &plugin, css_comment_start, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state == 0U ||
        !html_test_has_style(
            css_comment_start, spans, count, "/* first",
            TEDIT_SYNTAX_COMMENT) ||
        !html_test_tokenize(
            &plugin, css_comment_end, &state, spans,
            sizeof(spans) / sizeof(spans[0]), &count) ||
        state != 0U ||
        !html_test_has_style(
            css_comment_end, spans, count, "second */",
            TEDIT_SYNTAX_COMMENT) ||
        !html_test_has_style(
            css_comment_end, spans, count, "margin",
            TEDIT_SYNTAX_TYPE)) {
        goto done;
    }
    if (!html_test_stress(&plugin, 0x43535321U)) goto done;
    ok = true;
done:
    tedit_syntax_plugin_unload(&plugin);
    return ok;
#else
    return true;
#endif
}
