#include "tuicon/syntax_plugin.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum HtmlSyntaxMode {
    HTML_MODE_TEXT = 0,
    HTML_MODE_COMMENT,
    HTML_MODE_CDATA,
    HTML_MODE_TAG,
    HTML_MODE_ATTRIBUTE_SINGLE,
    HTML_MODE_ATTRIBUTE_DOUBLE,
    HTML_MODE_DECLARATION,
    HTML_MODE_DECLARATION_SINGLE,
    HTML_MODE_DECLARATION_DOUBLE,
    HTML_MODE_PROCESSING,
    HTML_MODE_ATTRIBUTE_UNQUOTED,
    HTML_MODE_RAW_SCRIPT,
    HTML_MODE_RAW_STYLE,
    HTML_MODE_RAW_TEXTAREA,
    HTML_MODE_RAW_TITLE
} HtmlSyntaxMode;

#define HTML_STATE_MODE_MASK UINT64_C(0xff)
#define HTML_STATE_EXPECT_NAME (UINT64_C(1) << 8U)
#define HTML_STATE_CLOSING_TAG (UINT64_C(1) << 9U)
#define HTML_STATE_EXPECT_VALUE (UINT64_C(1) << 10U)
#define HTML_STATE_CONTENT_SHIFT 16U
#define HTML_STATE_CONTENT_MASK (UINT64_C(0xff) << HTML_STATE_CONTENT_SHIFT)
#define WEB_STATE_MODE_SHIFT 24U
#define WEB_STATE_MODE_MASK (UINT64_C(0xff) << WEB_STATE_MODE_SHIFT)
#define HTML_STATE_ATTRIBUTE_SHIFT 32U
#define HTML_STATE_ATTRIBUTE_MASK \
    (UINT64_C(0xff) << HTML_STATE_ATTRIBUTE_SHIFT)
#define TEMPLATE_STATE_ACTIVE (UINT64_C(1) << 40U)
#define TEMPLATE_STATE_KIND_SHIFT 41U
#define TEMPLATE_STATE_KIND_MASK \
    (UINT64_C(0x7) << TEMPLATE_STATE_KIND_SHIFT)
#define TEMPLATE_STATE_LEX_SHIFT 44U
#define TEMPLATE_STATE_LEX_MASK \
    (UINT64_C(0xf) << TEMPLATE_STATE_LEX_SHIFT)
#define TEMPLATE_STATE_DATA_SHIFT 48U
#define TEMPLATE_STATE_DATA_MASK \
    (UINT64_C(0xffff) << TEMPLATE_STATE_DATA_SHIFT)

typedef enum WebSyntaxMode {
    WEB_MODE_NORMAL = 0,
    WEB_MODE_BLOCK_COMMENT,
    WEB_MODE_SINGLE_STRING,
    WEB_MODE_DOUBLE_STRING,
    WEB_MODE_TEMPLATE_STRING
} WebSyntaxMode;

typedef enum HtmlAttributeLanguage {
    HTML_ATTRIBUTE_PLAIN = 0,
    HTML_ATTRIBUTE_CSS,
    HTML_ATTRIBUTE_JAVASCRIPT
} HtmlAttributeLanguage;

typedef enum TemplateSyntaxKind {
    TEMPLATE_KIND_NONE = 0,
    TEMPLATE_KIND_PHP,
    TEMPLATE_KIND_TWIG_EXPRESSION,
    TEMPLATE_KIND_TWIG_STATEMENT,
    TEMPLATE_KIND_TWIG_COMMENT
} TemplateSyntaxKind;

typedef enum TemplateLexMode {
    TEMPLATE_LEX_NORMAL = 0,
    TEMPLATE_LEX_BLOCK_COMMENT,
    TEMPLATE_LEX_SINGLE_STRING,
    TEMPLATE_LEX_DOUBLE_STRING,
    TEMPLATE_LEX_BACKTICK_STRING,
    TEMPLATE_LEX_PHP_HEREDOC
} TemplateLexMode;

static HtmlSyntaxMode html_mode(uint64_t state) {
    return (HtmlSyntaxMode)(state & HTML_STATE_MODE_MASK);
}

static uint64_t html_set_mode(uint64_t state, HtmlSyntaxMode mode) {
    return (state & ~HTML_STATE_MODE_MASK) | (uint64_t)mode;
}

static uint64_t html_set_content(uint64_t state, HtmlSyntaxMode mode) {
    return (state & ~HTML_STATE_CONTENT_MASK) |
           ((uint64_t)mode << HTML_STATE_CONTENT_SHIFT);
}

static HtmlSyntaxMode html_content(uint64_t state) {
    return (HtmlSyntaxMode)(
        (state & HTML_STATE_CONTENT_MASK) >> HTML_STATE_CONTENT_SHIFT);
}

static WebSyntaxMode web_mode(uint64_t state) {
    return (WebSyntaxMode)(
        (state & WEB_STATE_MODE_MASK) >> WEB_STATE_MODE_SHIFT);
}

static uint64_t web_set_mode(uint64_t state, WebSyntaxMode mode) {
    return (state & ~WEB_STATE_MODE_MASK) |
           ((uint64_t)mode << WEB_STATE_MODE_SHIFT);
}

static HtmlAttributeLanguage html_attribute_language(uint64_t state) {
    return (HtmlAttributeLanguage)(
        (state & HTML_STATE_ATTRIBUTE_MASK) >>
        HTML_STATE_ATTRIBUTE_SHIFT);
}

static uint64_t html_set_attribute_language(
    uint64_t state, HtmlAttributeLanguage language) {
    return (state & ~HTML_STATE_ATTRIBUTE_MASK) |
           ((uint64_t)language << HTML_STATE_ATTRIBUTE_SHIFT);
}

static TemplateSyntaxKind template_kind(uint64_t state) {
    return (TemplateSyntaxKind)(
        (state & TEMPLATE_STATE_KIND_MASK) >>
        TEMPLATE_STATE_KIND_SHIFT);
}

static uint64_t template_set_kind(
    uint64_t state, TemplateSyntaxKind kind) {
    return (state & ~TEMPLATE_STATE_KIND_MASK) |
           ((uint64_t)kind << TEMPLATE_STATE_KIND_SHIFT);
}

static TemplateLexMode template_lex_mode(uint64_t state) {
    return (TemplateLexMode)(
        (state & TEMPLATE_STATE_LEX_MASK) >>
        TEMPLATE_STATE_LEX_SHIFT);
}

static uint64_t template_set_lex_mode(
    uint64_t state, TemplateLexMode mode) {
    return (state & ~TEMPLATE_STATE_LEX_MASK) |
           ((uint64_t)mode << TEMPLATE_STATE_LEX_SHIFT);
}

static bool html_space(uint8_t byte) {
    return byte == (uint8_t)' ' || byte == (uint8_t)'\t' ||
           byte == (uint8_t)'\r' || byte == (uint8_t)'\n' ||
           byte == (uint8_t)'\f';
}

static uint8_t html_ascii_lower(uint8_t byte) {
    return byte >= (uint8_t)'A' && byte <= (uint8_t)'Z' ?
           (uint8_t)(byte + ((uint8_t)'a' - (uint8_t)'A')) : byte;
}

static bool html_ascii_alnum(uint8_t byte) {
    byte = html_ascii_lower(byte);
    return (byte >= (uint8_t)'a' && byte <= (uint8_t)'z') ||
           (byte >= (uint8_t)'0' && byte <= (uint8_t)'9');
}

static bool web_ascii_alpha(uint8_t byte) {
    byte = html_ascii_lower(byte);
    return byte >= (uint8_t)'a' && byte <= (uint8_t)'z';
}

static bool web_ascii_digit(uint8_t byte) {
    return byte >= (uint8_t)'0' && byte <= (uint8_t)'9';
}

static bool web_identifier_start(uint8_t byte) {
    return web_ascii_alpha(byte) || byte == (uint8_t)'_' ||
           byte == (uint8_t)'$' || byte >= 0x80U;
}

static bool web_identifier_byte(uint8_t byte) {
    return web_identifier_start(byte) || web_ascii_digit(byte) ||
           byte == (uint8_t)'-';
}

static bool web_javascript_identifier_byte(uint8_t byte) {
    return web_identifier_start(byte) || web_ascii_digit(byte);
}

static bool html_tag_name_byte(uint8_t byte) {
    return html_ascii_alnum(byte) || byte == (uint8_t)'-' ||
           byte == (uint8_t)':' || byte >= 0x80U;
}

static bool html_attribute_name_byte(uint8_t byte) {
    return !html_space(byte) && byte != (uint8_t)'=' &&
           byte != (uint8_t)'>' && byte != (uint8_t)'/' &&
           byte != (uint8_t)'<' && byte != (uint8_t)'\'' &&
           byte != (uint8_t)'"';
}

static bool html_equal_ascii(const uint8_t *text, size_t length,
                             const char *wanted) {
    size_t index = 0U;
    while (wanted[index] != '\0') {
        if (index >= length ||
            html_ascii_lower(text[index]) !=
            (uint8_t)wanted[index]) {
            return false;
        }
        index++;
    }
    return index == length;
}

static bool web_word_in(const uint8_t *text, size_t length,
                        const char *words) {
    size_t offset = 0U;
    while (words[offset] != '\0') {
        size_t start, word_length, index;
        while (words[offset] == ' ') offset++;
        start = offset;
        while (words[offset] != '\0' && words[offset] != ' ') offset++;
        word_length = offset - start;
        if (word_length != length) continue;
        for (index = 0U; index < length; index++) {
            if (text[index] != (uint8_t)words[start + index]) break;
        }
        if (index == length) return true;
    }
    return false;
}

static bool web_word_in_ascii_fold(const uint8_t *text, size_t length,
                                   const char *words) {
    size_t offset = 0U;
    while (words[offset] != '\0') {
        size_t start, word_length, index;
        while (words[offset] == ' ') offset++;
        start = offset;
        while (words[offset] != '\0' && words[offset] != ' ') offset++;
        word_length = offset - start;
        if (word_length != length) continue;
        for (index = 0U; index < length; index++) {
            if (html_ascii_lower(text[index]) !=
                (uint8_t)words[start + index]) {
                break;
            }
        }
        if (index == length) return true;
    }
    return false;
}

static bool html_prefix(const uint8_t *line, size_t length, size_t offset,
                        const char *wanted, bool case_sensitive) {
    size_t index = 0U;
    while (wanted[index] != '\0') {
        uint8_t left, right;
        if (offset + index >= length) return false;
        left = line[offset + index];
        right = (uint8_t)wanted[index];
        if (!case_sensitive) {
            left = html_ascii_lower(left);
            right = html_ascii_lower(right);
        }
        if (left != right) return false;
        index++;
    }
    return true;
}

static size_t html_text_length(const char *text) {
    size_t length = 0U;
    while (text[length] != '\0') length++;
    return length;
}

static size_t html_find(const uint8_t *line, size_t length, size_t offset,
                        const char *wanted) {
    size_t wanted_length = html_text_length(wanted);
    if (wanted_length == 0U || wanted_length > length) return length;
    while (offset <= length - wanted_length) {
        if (html_prefix(line, length, offset, wanted, true)) return offset;
        offset++;
    }
    return length;
}

static bool template_open_at(
    const uint8_t *line, size_t length, size_t offset,
    TemplateSyntaxKind *kind, size_t *delimiter_length) {
#if defined(TUICON_WEB_PLUGIN_PHP)
    if (html_prefix(line, length, offset, "<?php", false) &&
        (offset + 5U == length ||
         html_space(line[offset + 5U]))) {
        *kind = TEMPLATE_KIND_PHP;
        *delimiter_length = 5U;
        return true;
    }
    if (html_prefix(line, length, offset, "<?=", true)) {
        *kind = TEMPLATE_KIND_PHP;
        *delimiter_length = 3U;
        return true;
    }
    if (html_prefix(line, length, offset, "<?", true) &&
        !html_prefix(line, length, offset, "<?xml", false)) {
        *kind = TEMPLATE_KIND_PHP;
        *delimiter_length = 2U;
        return true;
    }
#elif defined(TUICON_WEB_PLUGIN_TWIG)
    if (html_prefix(line, length, offset, "{{", true)) {
        *kind = TEMPLATE_KIND_TWIG_EXPRESSION;
        *delimiter_length = 2U;
        return true;
    }
    if (html_prefix(line, length, offset, "{%", true)) {
        *kind = TEMPLATE_KIND_TWIG_STATEMENT;
        *delimiter_length = 2U;
        return true;
    }
    if (html_prefix(line, length, offset, "{#", true)) {
        *kind = TEMPLATE_KIND_TWIG_COMMENT;
        *delimiter_length = 2U;
        return true;
    }
#else
    (void)line;
    (void)length;
    (void)offset;
#endif
    *kind = TEMPLATE_KIND_NONE;
    *delimiter_length = 0U;
    return false;
}

static size_t template_next_open(
    const uint8_t *line, size_t length, size_t offset) {
    while (offset < length) {
        TemplateSyntaxKind kind;
        size_t delimiter_length;
        if (template_open_at(
                line, length, offset, &kind, &delimiter_length)) {
            return offset;
        }
        offset++;
    }
    return length;
}

static void html_add_span(TuiconSyntaxSpan *spans, size_t span_capacity,
                          size_t *span_count, size_t start, size_t length,
                          TuiconSyntaxStyle style) {
    if (length == 0U) return;
    if (*span_count > 0U) {
        TuiconSyntaxSpan *previous = &spans[*span_count - 1U];
        if (previous->style == style &&
            previous->start + previous->length == start) {
            previous->length += length;
            return;
        }
    }
    if (*span_count >= span_capacity) return;
    spans[*span_count] = (TuiconSyntaxSpan){
        .start = start, .length = length, .style = style
    };
    (*span_count)++;
}

static size_t html_entity_end(const uint8_t *line, size_t length,
                              size_t offset) {
    size_t index, content_start;
    if (offset >= length || line[offset] != (uint8_t)'&') return offset;
    index = offset + 1U;
    if (index < length && line[index] == (uint8_t)'#') {
        index++;
        if (index < length &&
            (line[index] == (uint8_t)'x' ||
             line[index] == (uint8_t)'X')) {
            index++;
        }
    }
    content_start = index;
    while (index < length && index - offset <= 64U &&
           html_ascii_alnum(line[index])) {
        index++;
    }
    return index > content_start && index < length &&
           line[index] == (uint8_t)';' ? index + 1U : offset;
}

static HtmlSyntaxMode html_raw_mode_for_name(const uint8_t *name,
                                              size_t length) {
    if (html_equal_ascii(name, length, "script")) return HTML_MODE_RAW_SCRIPT;
    if (html_equal_ascii(name, length, "style")) return HTML_MODE_RAW_STYLE;
    if (html_equal_ascii(name, length, "textarea")) {
        return HTML_MODE_RAW_TEXTAREA;
    }
    if (html_equal_ascii(name, length, "title")) return HTML_MODE_RAW_TITLE;
    return HTML_MODE_TEXT;
}

static HtmlAttributeLanguage html_language_for_attribute(
    const uint8_t *name, size_t length) {
    if (html_equal_ascii(name, length, "style")) {
        return HTML_ATTRIBUTE_CSS;
    }
    if (length > 2U &&
        html_ascii_lower(name[0]) == (uint8_t)'o' &&
        html_ascii_lower(name[1]) == (uint8_t)'n') {
        return HTML_ATTRIBUTE_JAVASCRIPT;
    }
    return HTML_ATTRIBUTE_PLAIN;
}

static const char *html_raw_closing_name(HtmlSyntaxMode mode) {
    if (mode == HTML_MODE_RAW_SCRIPT) return "script";
    if (mode == HTML_MODE_RAW_STYLE) return "style";
    if (mode == HTML_MODE_RAW_TEXTAREA) return "textarea";
    if (mode == HTML_MODE_RAW_TITLE) return "title";
    return "";
}

static bool html_raw_close_at(const uint8_t *line, size_t length,
                              size_t offset, const char *name) {
    size_t name_length = html_text_length(name);
    size_t boundary = offset + 2U + name_length;
    if (!html_prefix(line, length, offset, "</", true) ||
        !html_prefix(line, length, offset + 2U, name, false) ||
        boundary > length) {
        return false;
    }
    return boundary == length || html_space(line[boundary]) ||
           line[boundary] == (uint8_t)'>' ||
           line[boundary] == (uint8_t)'/';
}

static uint64_t html_finish_tag(uint64_t state, bool self_closing) {
    HtmlSyntaxMode content = html_content(state);
    bool closing = (state & HTML_STATE_CLOSING_TAG) != 0U;
    if (!self_closing && !closing && content != HTML_MODE_TEXT) {
        return html_set_mode(0U, content);
    }
    return html_set_mode(0U, HTML_MODE_TEXT);
}

static void html_tokenize_comment(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t end = html_find(line, length, *offset, "-->");
    size_t template_end = template_next_open(
        line, end, *offset);
    if (template_end < end) {
        html_add_span(spans, span_capacity, span_count, *offset,
                      template_end - *offset, TUICON_SYNTAX_COMMENT);
        *offset = template_end;
        return;
    }
    if (end < length) {
        end += 3U;
        html_add_span(spans, span_capacity, span_count, *offset,
                      end - *offset, TUICON_SYNTAX_COMMENT);
        *offset = end;
        *state = html_set_mode(0U, HTML_MODE_TEXT);
    } else {
        html_add_span(spans, span_capacity, span_count, *offset,
                      length - *offset, TUICON_SYNTAX_COMMENT);
        *offset = length;
    }
}

static void html_tokenize_cdata(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t end = html_find(line, length, *offset, "]]>");
    size_t template_end = template_next_open(
        line, end, *offset);
    if (template_end < end) {
        html_add_span(spans, span_capacity, span_count, *offset,
                      template_end - *offset, TUICON_SYNTAX_STRING);
        *offset = template_end;
        return;
    }
    if (end < length) {
        end += 3U;
        html_add_span(spans, span_capacity, span_count, *offset,
                      end - *offset, TUICON_SYNTAX_STRING);
        *offset = end;
        *state = html_set_mode(0U, HTML_MODE_TEXT);
    } else {
        html_add_span(spans, span_capacity, span_count, *offset,
                      length - *offset, TUICON_SYNTAX_STRING);
        *offset = length;
    }
}

static void html_tokenize_processing(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t end = html_find(line, length, *offset, "?>");
    if (end < length) {
        end += 2U;
        html_add_span(spans, span_capacity, span_count, *offset,
                      end - *offset, TUICON_SYNTAX_PREPROCESSOR);
        *offset = end;
        *state = html_set_mode(0U, HTML_MODE_TEXT);
    } else {
        html_add_span(spans, span_capacity, span_count, *offset,
                      length - *offset, TUICON_SYNTAX_PREPROCESSOR);
        *offset = length;
    }
}

static void html_tokenize_declaration(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t start = *offset;
    HtmlSyntaxMode mode = html_mode(*state);
    while (*offset < length) {
        uint8_t byte = line[*offset];
        (*offset)++;
        if (mode == HTML_MODE_DECLARATION_SINGLE) {
            if (byte == (uint8_t)'\'') mode = HTML_MODE_DECLARATION;
        } else if (mode == HTML_MODE_DECLARATION_DOUBLE) {
            if (byte == (uint8_t)'"') mode = HTML_MODE_DECLARATION;
        } else if (byte == (uint8_t)'\'') {
            mode = HTML_MODE_DECLARATION_SINGLE;
        } else if (byte == (uint8_t)'"') {
            mode = HTML_MODE_DECLARATION_DOUBLE;
        } else if (byte == (uint8_t)'>') {
            mode = HTML_MODE_TEXT;
            break;
        }
    }
    html_add_span(spans, span_capacity, span_count, start, *offset - start,
                  TUICON_SYNTAX_PREPROCESSOR);
    *state = html_set_mode(0U, mode);
}

static void web_tokenize_javascript(
    const uint8_t *line, size_t end, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count);
static void web_tokenize_css(
    const uint8_t *line, size_t end, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count);

static void html_tokenize_attribute_continuation(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    HtmlSyntaxMode mode = html_mode(*state);
    HtmlAttributeLanguage language = html_attribute_language(*state);
    bool unquoted = mode == HTML_MODE_ATTRIBUTE_UNQUOTED;
    bool finished;
    uint8_t quote = mode == HTML_MODE_ATTRIBUTE_SINGLE ?
                    (uint8_t)'\'' : (uint8_t)'"';
    size_t start = *offset;
    while (*offset < length) {
        TemplateSyntaxKind kind;
        size_t delimiter_length;
        if (template_open_at(
                line, length, *offset, &kind, &delimiter_length)) {
            break;
        }
        if ((!unquoted && line[*offset] == quote) ||
            (unquoted &&
             (html_space(line[*offset]) ||
              line[*offset] == (uint8_t)'>' ||
              (line[*offset] == (uint8_t)'/' &&
               *offset + 1U < length &&
               line[*offset + 1U] == (uint8_t)'>')))) {
            break;
        }
        (*offset)++;
    }
    if (language != HTML_ATTRIBUTE_PLAIN) {
        size_t end = *offset;
        *offset = start;
        if (language == HTML_ATTRIBUTE_CSS) {
            web_tokenize_css(
                line, end, offset, state, spans, span_capacity, span_count);
        } else {
            web_tokenize_javascript(
                line, end, offset, state, spans, span_capacity, span_count);
        }
    } else {
        html_add_span(
            spans, span_capacity, span_count, start, *offset - start,
            TUICON_SYNTAX_STRING);
    }
    if (*offset < length) {
        TemplateSyntaxKind kind;
        size_t delimiter_length;
        if (template_open_at(
                line, length, *offset, &kind, &delimiter_length)) {
            return;
        }
    }
    finished = unquoted;
    if (!unquoted && *offset < length && line[*offset] == quote) {
        html_add_span(spans, span_capacity, span_count, *offset, 1U,
                      TUICON_SYNTAX_STRING);
        (*offset)++;
        finished = true;
    }
    if (finished) {
        *state = html_set_mode(*state, HTML_MODE_TAG);
        *state = html_set_attribute_language(
            *state, HTML_ATTRIBUTE_PLAIN);
        *state = web_set_mode(*state, WEB_MODE_NORMAL);
    }
}

static void html_tokenize_tag(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    uint8_t byte = line[*offset];
    if (html_space(byte)) {
        (*offset)++;
        return;
    }
    if ((*state & HTML_STATE_EXPECT_NAME) != 0U) {
        size_t start = *offset;
        while (*offset < length && html_tag_name_byte(line[*offset])) {
            (*offset)++;
        }
        if (*offset > start) {
            HtmlSyntaxMode content =
                html_raw_mode_for_name(line + start, *offset - start);
            html_add_span(spans, span_capacity, span_count, start,
                          *offset - start, TUICON_SYNTAX_KEYWORD);
            *state &= ~HTML_STATE_EXPECT_NAME;
            if ((*state & HTML_STATE_CLOSING_TAG) == 0U) {
                *state = html_set_content(*state, content);
            }
            return;
        }
        html_add_span(spans, span_capacity, span_count, *offset, 1U,
                      TUICON_SYNTAX_ERROR);
        *state &= ~HTML_STATE_EXPECT_NAME;
        (*offset)++;
        return;
    }
    if (byte == (uint8_t)'>') {
        html_add_span(spans, span_capacity, span_count, *offset, 1U,
                      TUICON_SYNTAX_OPERATOR);
        (*offset)++;
        *state = html_finish_tag(*state, false);
        return;
    }
    if (byte == (uint8_t)'/' && *offset + 1U < length &&
        line[*offset + 1U] == (uint8_t)'>') {
        html_add_span(spans, span_capacity, span_count, *offset, 2U,
                      TUICON_SYNTAX_OPERATOR);
        *offset += 2U;
        *state = html_finish_tag(*state, true);
        return;
    }
    if (byte == (uint8_t)'=') {
        html_add_span(spans, span_capacity, span_count, *offset, 1U,
                      TUICON_SYNTAX_OPERATOR);
        *state |= HTML_STATE_EXPECT_VALUE;
        (*offset)++;
        return;
    }
    if ((*state & HTML_STATE_EXPECT_VALUE) != 0U) {
        *state &= ~HTML_STATE_EXPECT_VALUE;
        if (byte == (uint8_t)'\'' || byte == (uint8_t)'"') {
            uint8_t quote = byte;
            html_add_span(spans, span_capacity, span_count, *offset, 1U,
                          TUICON_SYNTAX_STRING);
            (*offset)++;
            *state = html_set_mode(
                *state, quote == (uint8_t)'\'' ?
                HTML_MODE_ATTRIBUTE_SINGLE :
                HTML_MODE_ATTRIBUTE_DOUBLE);
        } else {
            *state = html_set_mode(
                *state, HTML_MODE_ATTRIBUTE_UNQUOTED);
        }
        html_tokenize_attribute_continuation(
            line, length, offset, state, spans, span_capacity, span_count);
        return;
    }
    if (html_attribute_name_byte(byte)) {
        size_t start = *offset;
        HtmlAttributeLanguage language;
        while (*offset < length &&
               html_attribute_name_byte(line[*offset])) {
            (*offset)++;
        }
        language = html_language_for_attribute(
            line + start, *offset - start);
        html_add_span(spans, span_capacity, span_count, start,
                      *offset - start, TUICON_SYNTAX_TYPE);
        *state = html_set_attribute_language(*state, language);
        *state = web_set_mode(*state, WEB_MODE_NORMAL);
        return;
    }
    html_add_span(spans, span_capacity, span_count, *offset, 1U,
                  TUICON_SYNTAX_OPERATOR);
    (*offset)++;
}

static void web_tokenize_quoted(
    const uint8_t *line, size_t end, size_t *offset, uint64_t *state,
    uint8_t quote, WebSyntaxMode continued_mode,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t start = *offset;
    bool escaped = false;
    bool closed = false;
    if (web_mode(*state) == WEB_MODE_NORMAL) (*offset)++;
    while (*offset < end) {
        uint8_t byte = line[*offset];
        (*offset)++;
        if (escaped) {
            escaped = false;
        } else if (byte == (uint8_t)'\\') {
            escaped = true;
        } else if (byte == quote) {
            *state = web_set_mode(*state, WEB_MODE_NORMAL);
            closed = true;
            break;
        }
    }
    if (!closed) {
        *state = web_set_mode(*state, continued_mode);
    }
    html_add_span(spans, span_capacity, span_count, start, *offset - start,
                  TUICON_SYNTAX_STRING);
}

static void web_tokenize_block_comment(
    const uint8_t *line, size_t end, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t start = *offset;
    if (web_mode(*state) == WEB_MODE_NORMAL) *offset += 2U;
    while (*offset < end) {
        if (line[*offset] == (uint8_t)'*' &&
            *offset + 1U < end &&
            line[*offset + 1U] == (uint8_t)'/') {
            *offset += 2U;
            *state = web_set_mode(*state, WEB_MODE_NORMAL);
            html_add_span(
                spans, span_capacity, span_count, start, *offset - start,
                TUICON_SYNTAX_COMMENT);
            return;
        }
        (*offset)++;
    }
    *state = web_set_mode(*state, WEB_MODE_BLOCK_COMMENT);
    html_add_span(spans, span_capacity, span_count, start, *offset - start,
                  TUICON_SYNTAX_COMMENT);
}

static bool web_javascript_operator(uint8_t byte) {
    return byte == (uint8_t)'{' || byte == (uint8_t)'}' ||
           byte == (uint8_t)'[' || byte == (uint8_t)']' ||
           byte == (uint8_t)'(' || byte == (uint8_t)')' ||
           byte == (uint8_t)'.' || byte == (uint8_t)',' ||
           byte == (uint8_t)';' || byte == (uint8_t)':' ||
           byte == (uint8_t)'?' || byte == (uint8_t)'+' ||
           byte == (uint8_t)'-' || byte == (uint8_t)'*' ||
           byte == (uint8_t)'/' || byte == (uint8_t)'%' ||
           byte == (uint8_t)'=' || byte == (uint8_t)'!' ||
           byte == (uint8_t)'<' || byte == (uint8_t)'>' ||
           byte == (uint8_t)'&' || byte == (uint8_t)'|' ||
           byte == (uint8_t)'^' || byte == (uint8_t)'~';
}

static bool web_css_operator(uint8_t byte) {
    return byte == (uint8_t)'{' || byte == (uint8_t)'}' ||
           byte == (uint8_t)'[' || byte == (uint8_t)']' ||
           byte == (uint8_t)'(' || byte == (uint8_t)')' ||
           byte == (uint8_t)':' || byte == (uint8_t)';' ||
           byte == (uint8_t)',' || byte == (uint8_t)'>' ||
           byte == (uint8_t)'+' || byte == (uint8_t)'~' ||
           byte == (uint8_t)'=' || byte == (uint8_t)'*' ||
           byte == (uint8_t)'^' || byte == (uint8_t)'$' ||
           byte == (uint8_t)'|' || byte == (uint8_t)'/' ||
           byte == (uint8_t)'!';
}

static void web_tokenize_number(
    const uint8_t *line, size_t end, size_t *offset,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count,
    bool css) {
    size_t start = *offset;
    if (!css && *offset + 2U <= end &&
        line[*offset] == (uint8_t)'0' &&
        *offset + 1U < end &&
        (line[*offset + 1U] == (uint8_t)'x' ||
         line[*offset + 1U] == (uint8_t)'X' ||
         line[*offset + 1U] == (uint8_t)'b' ||
         line[*offset + 1U] == (uint8_t)'B' ||
         line[*offset + 1U] == (uint8_t)'o' ||
         line[*offset + 1U] == (uint8_t)'O')) {
        *offset += 2U;
        while (*offset < end &&
               (web_ascii_digit(line[*offset]) ||
                (html_ascii_lower(line[*offset]) >= (uint8_t)'a' &&
                 html_ascii_lower(line[*offset]) <= (uint8_t)'f') ||
                line[*offset] == (uint8_t)'_')) {
            (*offset)++;
        }
    } else {
        if (line[*offset] == (uint8_t)'.') (*offset)++;
        while (*offset < end &&
               (web_ascii_digit(line[*offset]) ||
                line[*offset] == (uint8_t)'_')) {
            (*offset)++;
        }
        if (*offset < end && line[*offset] == (uint8_t)'.') {
            (*offset)++;
            while (*offset < end &&
                   (web_ascii_digit(line[*offset]) ||
                    line[*offset] == (uint8_t)'_')) {
                (*offset)++;
            }
        }
        if (*offset < end &&
            (line[*offset] == (uint8_t)'e' ||
             line[*offset] == (uint8_t)'E')) {
            size_t exponent = *offset;
            (*offset)++;
            if (*offset < end &&
                (line[*offset] == (uint8_t)'+' ||
                 line[*offset] == (uint8_t)'-')) {
                (*offset)++;
            }
            if (*offset >= end || !web_ascii_digit(line[*offset])) {
                *offset = exponent;
            } else {
                while (*offset < end &&
                       (web_ascii_digit(line[*offset]) ||
                        line[*offset] == (uint8_t)'_')) {
                    (*offset)++;
                }
            }
        }
    }
    if (css) {
        while (*offset < end &&
               (web_ascii_alpha(line[*offset]) ||
                web_ascii_digit(line[*offset]) ||
                line[*offset] == (uint8_t)'%' ||
                line[*offset] == (uint8_t)'-')) {
            (*offset)++;
        }
    } else if (*offset < end && line[*offset] == (uint8_t)'n') {
        (*offset)++;
    }
    html_add_span(spans, span_capacity, span_count, start, *offset - start,
                  TUICON_SYNTAX_NUMBER);
}

static void web_tokenize_javascript(
    const uint8_t *line, size_t end, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    static const char keywords[] =
        "as async await break case catch class const continue debugger "
        "default delete do else export extends finally for from function "
        "get if import in instanceof let new of return set static super "
        "switch this throw try typeof var void while with yield";
    static const char builtins[] =
        "Array BigInt Boolean Date Error Infinity JSON Map Math NaN Number "
        "Object Promise Proxy Reflect RegExp Set String Symbol WeakMap "
        "WeakSet console document false globalThis null true undefined window";
    while (*offset < end) {
        WebSyntaxMode mode = web_mode(*state);
        uint8_t byte = line[*offset];
        size_t start;
        if (mode == WEB_MODE_BLOCK_COMMENT) {
            web_tokenize_block_comment(
                line, end, offset, state, spans, span_capacity, span_count);
            continue;
        }
        if (mode == WEB_MODE_SINGLE_STRING) {
            web_tokenize_quoted(
                line, end, offset, state, (uint8_t)'\'',
                WEB_MODE_SINGLE_STRING, spans, span_capacity, span_count);
            continue;
        }
        if (mode == WEB_MODE_DOUBLE_STRING) {
            web_tokenize_quoted(
                line, end, offset, state, (uint8_t)'"',
                WEB_MODE_DOUBLE_STRING, spans, span_capacity, span_count);
            continue;
        }
        if (mode == WEB_MODE_TEMPLATE_STRING) {
            web_tokenize_quoted(
                line, end, offset, state, (uint8_t)'`',
                WEB_MODE_TEMPLATE_STRING, spans, span_capacity, span_count);
            continue;
        }
        if (byte == (uint8_t)'/' && *offset + 1U < end &&
            line[*offset + 1U] == (uint8_t)'/') {
            html_add_span(spans, span_capacity, span_count, *offset,
                          end - *offset, TUICON_SYNTAX_COMMENT);
            *offset = end;
            continue;
        }
        if (byte == (uint8_t)'/' && *offset + 1U < end &&
            line[*offset + 1U] == (uint8_t)'*') {
            web_tokenize_block_comment(
                line, end, offset, state, spans, span_capacity, span_count);
            continue;
        }
        if (byte == (uint8_t)'\'' || byte == (uint8_t)'"' ||
            byte == (uint8_t)'`') {
            WebSyntaxMode quoted_mode =
                byte == (uint8_t)'\'' ? WEB_MODE_SINGLE_STRING :
                byte == (uint8_t)'"' ? WEB_MODE_DOUBLE_STRING :
                WEB_MODE_TEMPLATE_STRING;
            web_tokenize_quoted(
                line, end, offset, state, byte, quoted_mode, spans,
                span_capacity, span_count);
            continue;
        }
        if (web_identifier_start(byte)) {
            TuiconSyntaxStyle style = TUICON_SYNTAX_NORMAL;
            start = *offset;
            (*offset)++;
            while (*offset < end &&
                   web_javascript_identifier_byte(line[*offset])) {
                (*offset)++;
            }
            if (web_word_in(line + start, *offset - start, keywords)) {
                style = TUICON_SYNTAX_KEYWORD;
            } else if (web_word_in(
                           line + start, *offset - start, builtins)) {
                style = TUICON_SYNTAX_BUILTIN;
            }
            if (style != TUICON_SYNTAX_NORMAL) {
                html_add_span(
                    spans, span_capacity, span_count, start, *offset - start,
                    style);
            }
            continue;
        }
        if (web_ascii_digit(byte) ||
            (byte == (uint8_t)'.' && *offset + 1U < end &&
             web_ascii_digit(line[*offset + 1U]))) {
            web_tokenize_number(
                line, end, offset, spans, span_capacity, span_count, false);
            continue;
        }
        if (web_javascript_operator(byte)) {
            start = *offset;
            (*offset)++;
            while (*offset < end &&
                   web_javascript_operator(line[*offset]) &&
                   !(line[*offset] == (uint8_t)'/' &&
                     *offset + 1U < end &&
                     (line[*offset + 1U] == (uint8_t)'/' ||
                      line[*offset + 1U] == (uint8_t)'*'))) {
                (*offset)++;
            }
            html_add_span(
                spans, span_capacity, span_count, start, *offset - start,
                TUICON_SYNTAX_OPERATOR);
            continue;
        }
        (*offset)++;
    }
}

static bool web_css_identifier_start(uint8_t byte) {
    return web_identifier_start(byte) || byte == (uint8_t)'-';
}

static bool web_css_hex(uint8_t byte) {
    byte = html_ascii_lower(byte);
    return web_ascii_digit(byte) ||
           (byte >= (uint8_t)'a' && byte <= (uint8_t)'f');
}

static void web_tokenize_css(
    const uint8_t *line, size_t end, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    static const char values[] =
        "absolute auto block calc currentColor dashed fixed flex grid hsl "
        "hsla inherit initial inline none relative revert rgb rgba solid "
        "sticky transparent unset url var";
    while (*offset < end) {
        WebSyntaxMode mode = web_mode(*state);
        uint8_t byte = line[*offset];
        size_t start;
        if (mode == WEB_MODE_BLOCK_COMMENT) {
            web_tokenize_block_comment(
                line, end, offset, state, spans, span_capacity, span_count);
            continue;
        }
        if (mode == WEB_MODE_SINGLE_STRING) {
            web_tokenize_quoted(
                line, end, offset, state, (uint8_t)'\'',
                WEB_MODE_SINGLE_STRING, spans, span_capacity, span_count);
            continue;
        }
        if (mode == WEB_MODE_DOUBLE_STRING) {
            web_tokenize_quoted(
                line, end, offset, state, (uint8_t)'"',
                WEB_MODE_DOUBLE_STRING, spans, span_capacity, span_count);
            continue;
        }
        if (byte == (uint8_t)'/' && *offset + 1U < end &&
            line[*offset + 1U] == (uint8_t)'*') {
            web_tokenize_block_comment(
                line, end, offset, state, spans, span_capacity, span_count);
            continue;
        }
        if (byte == (uint8_t)'\'' || byte == (uint8_t)'"') {
            WebSyntaxMode quoted_mode =
                byte == (uint8_t)'\'' ? WEB_MODE_SINGLE_STRING :
                WEB_MODE_DOUBLE_STRING;
            web_tokenize_quoted(
                line, end, offset, state, byte, quoted_mode, spans,
                span_capacity, span_count);
            continue;
        }
        if (byte == (uint8_t)'@' && *offset + 1U < end &&
            web_css_identifier_start(line[*offset + 1U])) {
            start = *offset;
            *offset += 2U;
            while (*offset < end &&
                   web_identifier_byte(line[*offset])) {
                (*offset)++;
            }
            html_add_span(
                spans, span_capacity, span_count, start, *offset - start,
                TUICON_SYNTAX_PREPROCESSOR);
            continue;
        }
        if (*offset + 1U < end &&
            ((byte == (uint8_t)'.' &&
              web_css_identifier_start(line[*offset + 1U])) ||
             (byte == (uint8_t)'#' &&
              (web_css_identifier_start(line[*offset + 1U]) ||
               web_ascii_digit(line[*offset + 1U]))))) {
            bool color = byte == (uint8_t)'#';
            size_t digits = 0U;
            start = *offset;
            (*offset)++;
            while (*offset < end &&
                   web_identifier_byte(line[*offset])) {
                if (color && web_css_hex(line[*offset])) {
                    digits++;
                } else {
                    color = false;
                }
                (*offset)++;
            }
            color = color &&
                    (digits == 3U || digits == 4U ||
                     digits == 6U || digits == 8U);
            html_add_span(
                spans, span_capacity, span_count, start, *offset - start,
                color ? TUICON_SYNTAX_NUMBER : TUICON_SYNTAX_KEYWORD);
            continue;
        }
        if (web_ascii_digit(byte) ||
            (byte == (uint8_t)'.' && *offset + 1U < end &&
             web_ascii_digit(line[*offset + 1U]))) {
            web_tokenize_number(
                line, end, offset, spans, span_capacity, span_count, true);
            continue;
        }
        if (web_css_identifier_start(byte)) {
            TuiconSyntaxStyle style = TUICON_SYNTAX_NORMAL;
            size_t look;
            start = *offset;
            (*offset)++;
            while (*offset < end &&
                   web_identifier_byte(line[*offset])) {
                (*offset)++;
            }
            look = *offset;
            while (look < end && html_space(line[look])) look++;
            if (look < end && line[look] == (uint8_t)':') {
                style = TUICON_SYNTAX_TYPE;
            } else if (web_word_in_ascii_fold(
                           line + start, *offset - start, values)) {
                style = TUICON_SYNTAX_BUILTIN;
            }
            if (style != TUICON_SYNTAX_NORMAL) {
                html_add_span(
                    spans, span_capacity, span_count, start, *offset - start,
                    style);
            }
            continue;
        }
        if (web_css_operator(byte)) {
            html_add_span(spans, span_capacity, span_count, *offset, 1U,
                          TUICON_SYNTAX_OPERATOR);
        }
        (*offset)++;
    }
}

static size_t html_find_raw_close(
    const uint8_t *line, size_t length, size_t offset, const char *name) {
    while (offset < length) {
        if (line[offset] == (uint8_t)'<' &&
            html_raw_close_at(line, length, offset, name)) {
            return offset;
        }
        offset++;
    }
    return length;
}

static void html_tokenize_raw(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    HtmlSyntaxMode mode = html_mode(*state);
    const char *name = html_raw_closing_name(mode);
    size_t name_length = html_text_length(name);
    if (line[*offset] == (uint8_t)'<' &&
        html_raw_close_at(line, length, *offset, name)) {
        html_add_span(spans, span_capacity, span_count, *offset, 2U,
                      TUICON_SYNTAX_OPERATOR);
        html_add_span(spans, span_capacity, span_count, *offset + 2U,
                      name_length, TUICON_SYNTAX_KEYWORD);
        *offset += 2U + name_length;
        *state = html_set_mode(
            HTML_STATE_CLOSING_TAG, HTML_MODE_TAG);
        return;
    }
    if (mode == HTML_MODE_RAW_SCRIPT || mode == HTML_MODE_RAW_STYLE) {
        size_t end = html_find_raw_close(
            line, length, *offset, name);
        size_t template_end = template_next_open(
            line, end, *offset);
        if (template_end < end) end = template_end;
        if (mode == HTML_MODE_RAW_SCRIPT) {
            web_tokenize_javascript(
                line, end, offset, state, spans, span_capacity, span_count);
        } else {
            web_tokenize_css(
                line, end, offset, state, spans, span_capacity, span_count);
        }
        return;
    }
    if ((mode == HTML_MODE_RAW_TEXTAREA || mode == HTML_MODE_RAW_TITLE) &&
        line[*offset] == (uint8_t)'&') {
        size_t end = html_entity_end(line, length, *offset);
        if (end > *offset) {
            html_add_span(spans, span_capacity, span_count, *offset,
                          end - *offset, TUICON_SYNTAX_BUILTIN);
            *offset = end;
            return;
        }
    }
    (*offset)++;
}

static void html_tokenize_text(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t start;
    if (html_prefix(line, length, *offset, "<!--", true)) {
        *state = html_set_mode(0U, HTML_MODE_COMMENT);
        return;
    }
    if (html_prefix(line, length, *offset, "<![CDATA[", true)) {
        *state = html_set_mode(0U, HTML_MODE_CDATA);
        return;
    }
    if (html_prefix(line, length, *offset, "<?", true)) {
        *state = html_set_mode(0U, HTML_MODE_PROCESSING);
        return;
    }
    if (html_prefix(line, length, *offset, "<!", true)) {
        *state = html_set_mode(0U, HTML_MODE_DECLARATION);
        return;
    }
    if (line[*offset] == (uint8_t)'<') {
        bool closing = *offset + 1U < length &&
                       line[*offset + 1U] == (uint8_t)'/';
        size_t name = *offset + (closing ? 2U : 1U);
        if (name < length && html_tag_name_byte(line[name])) {
            size_t operator_length = closing ? 2U : 1U;
            html_add_span(spans, span_capacity, span_count, *offset,
                          operator_length, TUICON_SYNTAX_OPERATOR);
            *offset += operator_length;
            *state = html_set_mode(
                HTML_STATE_EXPECT_NAME |
                (closing ? HTML_STATE_CLOSING_TAG : 0U),
                HTML_MODE_TAG);
            return;
        }
    }
    if (line[*offset] == (uint8_t)'&') {
        size_t end = html_entity_end(line, length, *offset);
        if (end > *offset) {
            html_add_span(spans, span_capacity, span_count, *offset,
                          end - *offset, TUICON_SYNTAX_BUILTIN);
            *offset = end;
            return;
        }
    }
    start = *offset;
    while (*offset < length) {
        TemplateSyntaxKind kind;
        size_t delimiter_length;
        if (line[*offset] == (uint8_t)'<' ||
            line[*offset] == (uint8_t)'&' ||
            template_open_at(
                line, length, *offset, &kind, &delimiter_length)) {
            break;
        }
        (*offset)++;
    }
    if (*offset == start) (*offset)++;
}

static bool template_close_at(
    const uint8_t *line, size_t length, size_t offset,
    TemplateSyntaxKind kind) {
    if (kind == TEMPLATE_KIND_PHP) {
        return html_prefix(line, length, offset, "?>", true);
    }
    if (kind == TEMPLATE_KIND_TWIG_EXPRESSION) {
        return html_prefix(line, length, offset, "}}", true);
    }
    if (kind == TEMPLATE_KIND_TWIG_STATEMENT) {
        return html_prefix(line, length, offset, "%}", true);
    }
    if (kind == TEMPLATE_KIND_TWIG_COMMENT) {
        return html_prefix(line, length, offset, "#}", true);
    }
    return false;
}

static bool template_identifier_start(uint8_t byte) {
    return web_identifier_start(byte) || byte == (uint8_t)'\\';
}

static bool template_identifier_byte(uint8_t byte) {
    return web_javascript_identifier_byte(byte) ||
           byte == (uint8_t)'\\';
}

static bool template_operator(uint8_t byte) {
    return web_javascript_operator(byte) ||
           byte == (uint8_t)'@' || byte == (uint8_t)'\\';
}

static void template_tokenize_string(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    uint8_t quote, TemplateLexMode continued_mode,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t start = *offset;
    bool escaped = false;
    bool closed = false;
    if (template_lex_mode(*state) == TEMPLATE_LEX_NORMAL) (*offset)++;
    while (*offset < length) {
        uint8_t byte = line[*offset];
        (*offset)++;
        if (escaped) {
            escaped = false;
        } else if (byte == (uint8_t)'\\') {
            escaped = true;
        } else if (byte == quote) {
            closed = true;
            break;
        }
    }
    *state = template_set_lex_mode(
        *state, closed ? TEMPLATE_LEX_NORMAL : continued_mode);
    html_add_span(
        spans, span_capacity, span_count, start, *offset - start,
        TUICON_SYNTAX_STRING);
}

static void template_tokenize_block_comment(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t start = *offset;
    if (template_lex_mode(*state) == TEMPLATE_LEX_NORMAL) *offset += 2U;
    while (*offset < length) {
        if (line[*offset] == (uint8_t)'*' &&
            *offset + 1U < length &&
            line[*offset + 1U] == (uint8_t)'/') {
            *offset += 2U;
            *state = template_set_lex_mode(
                *state, TEMPLATE_LEX_NORMAL);
            html_add_span(
                spans, span_capacity, span_count, start, *offset - start,
                TUICON_SYNTAX_COMMENT);
            return;
        }
        (*offset)++;
    }
    *state = template_set_lex_mode(
        *state, TEMPLATE_LEX_BLOCK_COMMENT);
    html_add_span(
        spans, span_capacity, span_count, start, *offset - start,
        TUICON_SYNTAX_COMMENT);
}

static uint16_t template_hash16(const uint8_t *text, size_t length) {
    uint32_t hash = UINT32_C(2166136261);
    size_t index;
    for (index = 0U; index < length; index++) {
        hash ^= (uint32_t)text[index];
        hash *= UINT32_C(16777619);
    }
    return (uint16_t)(hash ^ (hash >> 16U));
}

static bool template_begin_php_heredoc(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t opening = *offset;
    size_t name_start, name_length;
    uint8_t quote = 0U;
    if (!html_prefix(line, length, *offset, "<<<", true)) return false;
    *offset += 3U;
    while (*offset < length && html_space(line[*offset])) (*offset)++;
    if (*offset < length &&
        (line[*offset] == (uint8_t)'\'' ||
         line[*offset] == (uint8_t)'"')) {
        quote = line[*offset];
        (*offset)++;
    }
    name_start = *offset;
    if (*offset < length &&
        web_identifier_start(line[*offset])) {
        (*offset)++;
        while (*offset < length &&
               web_javascript_identifier_byte(line[*offset])) {
            (*offset)++;
        }
    }
    name_length = *offset - name_start;
    if (name_length == 0U ||
        (quote != 0U &&
         (*offset >= length || line[*offset] != quote))) {
        *offset = opening;
        return false;
    }
    if (quote != 0U) (*offset)++;
    *state &= ~TEMPLATE_STATE_DATA_MASK;
    *state |= (uint64_t)template_hash16(
                  line + name_start, name_length) <<
              TEMPLATE_STATE_DATA_SHIFT;
    *state = template_set_lex_mode(
        *state, TEMPLATE_LEX_PHP_HEREDOC);
    html_add_span(
        spans, span_capacity, span_count, opening, *offset - opening,
        TUICON_SYNTAX_PREPROCESSOR);
    *offset = length;
    return true;
}

static void template_tokenize_php_heredoc(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t start = *offset;
    size_t name_start, name_end, after;
    uint16_t wanted = (uint16_t)(
        (*state & TEMPLATE_STATE_DATA_MASK) >>
        TEMPLATE_STATE_DATA_SHIFT);
    while (*offset < length &&
           (line[*offset] == (uint8_t)' ' ||
            line[*offset] == (uint8_t)'\t')) {
        (*offset)++;
    }
    name_start = *offset;
    if (*offset < length &&
        web_identifier_start(line[*offset])) {
        (*offset)++;
        while (*offset < length &&
               web_javascript_identifier_byte(line[*offset])) {
            (*offset)++;
        }
    }
    name_end = *offset;
    after = name_end;
    if (after < length && line[after] == (uint8_t)';') after++;
    while (after < length && html_space(line[after])) after++;
    if (name_end > name_start && after == length &&
        template_hash16(
            line + name_start, name_end - name_start) == wanted) {
        html_add_span(
            spans, span_capacity, span_count, start, name_end - start,
            TUICON_SYNTAX_PREPROCESSOR);
        *offset = name_end;
        *state &= ~TEMPLATE_STATE_DATA_MASK;
        *state = template_set_lex_mode(
            *state, TEMPLATE_LEX_NORMAL);
    } else {
        *offset = length;
        html_add_span(
            spans, span_capacity, span_count, start, length - start,
            TUICON_SYNTAX_STRING);
    }
}

static void template_finish(uint64_t *state) {
    *state &= ~(TEMPLATE_STATE_ACTIVE |
                TEMPLATE_STATE_KIND_MASK |
                TEMPLATE_STATE_LEX_MASK |
                TEMPLATE_STATE_DATA_MASK);
}

static void template_tokenize_comment(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t start = *offset;
    while (*offset < length &&
           !template_close_at(
               line, length, *offset, TEMPLATE_KIND_TWIG_COMMENT)) {
        (*offset)++;
    }
    html_add_span(
        spans, span_capacity, span_count, start, *offset - start,
        TUICON_SYNTAX_COMMENT);
    if (*offset < length) {
        html_add_span(
            spans, span_capacity, span_count, *offset, 2U,
            TUICON_SYNTAX_PREPROCESSOR);
        *offset += 2U;
        template_finish(state);
    }
}

static void template_tokenize_code(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    static const char php_keywords[] =
        "abstract and array as break callable case catch class clone const "
        "continue declare default do echo else elseif empty enddeclare endfor "
        "endforeach endif endswitch endwhile enum eval exit extends final "
        "finally fn for foreach from function global goto if implements "
        "include include_once instanceof insteadof interface isset list match "
        "namespace new or print private protected public readonly require "
        "require_once return static switch throw trait try unset use var while "
        "xor yield";
    static const char php_types[] =
        "bool false float int iterable mixed never null object parent self "
        "static string true void";
    static const char php_builtins[] =
        "count define dirname explode implode in_array is_array is_bool "
        "is_null is_string json_decode json_encode preg_match sprintf strlen "
        "strtolower strtoupper trim";
    static const char twig_keywords[] =
        "and as autoescape block do else elseif embed endautoescape endblock "
        "endembed endfilter endfor endif endmacro endsandbox endset "
        "endspaceless endverbatim endwith extends filter for from if import "
        "in include is macro matches none not null only or sandbox set "
        "spaceless true false use verbatim with";
    static const char twig_builtins[] =
        "attribute batch block constant country_names currency_names cycle "
        "date default dump escape filter first format html_classes include "
        "join json_encode keys language_names last length lower map max merge "
        "min nl2br parent random range reduce replace reverse round script_names "
        "slice sort source split template_from_string timezone_names trim "
        "upper url_encode";
    TemplateSyntaxKind kind = template_kind(*state);
    bool php = kind == TEMPLATE_KIND_PHP;
    while (*offset < length) {
        TemplateLexMode mode = template_lex_mode(*state);
        uint8_t byte = line[*offset];
        size_t start;
        if (mode == TEMPLATE_LEX_PHP_HEREDOC) {
            template_tokenize_php_heredoc(
                line, length, offset, state, spans, span_capacity,
                span_count);
            continue;
        }
        if (mode == TEMPLATE_LEX_BLOCK_COMMENT) {
            template_tokenize_block_comment(
                line, length, offset, state, spans, span_capacity,
                span_count);
            continue;
        }
        if (mode == TEMPLATE_LEX_SINGLE_STRING) {
            template_tokenize_string(
                line, length, offset, state, (uint8_t)'\'', mode, spans,
                span_capacity, span_count);
            continue;
        }
        if (mode == TEMPLATE_LEX_DOUBLE_STRING) {
            template_tokenize_string(
                line, length, offset, state, (uint8_t)'"', mode, spans,
                span_capacity, span_count);
            continue;
        }
        if (mode == TEMPLATE_LEX_BACKTICK_STRING) {
            template_tokenize_string(
                line, length, offset, state, (uint8_t)'`', mode, spans,
                span_capacity, span_count);
            continue;
        }
        if (template_close_at(line, length, *offset, kind)) {
            html_add_span(
                spans, span_capacity, span_count, *offset, 2U,
                TUICON_SYNTAX_PREPROCESSOR);
            *offset += 2U;
            template_finish(state);
            return;
        }
        if (php && template_begin_php_heredoc(
                       line, length, offset, state, spans, span_capacity,
                       span_count)) {
            continue;
        }
        if (php && byte == (uint8_t)'/' && *offset + 1U < length &&
            line[*offset + 1U] == (uint8_t)'*') {
            template_tokenize_block_comment(
                line, length, offset, state, spans, span_capacity,
                span_count);
            continue;
        }
        if (php &&
            ((byte == (uint8_t)'/' && *offset + 1U < length &&
              line[*offset + 1U] == (uint8_t)'/') ||
             (byte == (uint8_t)'#' &&
              !(*offset + 1U < length &&
                line[*offset + 1U] == (uint8_t)'[')))) {
            start = *offset;
            while (*offset < length &&
                   !template_close_at(
                       line, length, *offset, TEMPLATE_KIND_PHP)) {
                (*offset)++;
            }
            html_add_span(
                spans, span_capacity, span_count, start, *offset - start,
                TUICON_SYNTAX_COMMENT);
            continue;
        }
        if (byte == (uint8_t)'\'' || byte == (uint8_t)'"' ||
            (php && byte == (uint8_t)'`')) {
            TemplateLexMode string_mode =
                byte == (uint8_t)'\'' ? TEMPLATE_LEX_SINGLE_STRING :
                byte == (uint8_t)'"' ? TEMPLATE_LEX_DOUBLE_STRING :
                TEMPLATE_LEX_BACKTICK_STRING;
            template_tokenize_string(
                line, length, offset, state, byte, string_mode, spans,
                span_capacity, span_count);
            continue;
        }
        if (php && byte == (uint8_t)'$') {
            start = *offset;
            (*offset)++;
            if (*offset < length &&
                template_identifier_start(line[*offset])) {
                (*offset)++;
                while (*offset < length &&
                       template_identifier_byte(line[*offset])) {
                    (*offset)++;
                }
            }
            html_add_span(
                spans, span_capacity, span_count, start, *offset - start,
                TUICON_SYNTAX_BUILTIN);
            continue;
        }
        if (template_identifier_start(byte)) {
            TuiconSyntaxStyle style = TUICON_SYNTAX_NORMAL;
            bool function_call;
            size_t look;
            start = *offset;
            (*offset)++;
            while (*offset < length &&
                   template_identifier_byte(line[*offset])) {
                (*offset)++;
            }
            look = *offset;
            while (look < length && html_space(line[look])) look++;
            function_call =
                look < length && line[look] == (uint8_t)'(';
            if (function_call &&
                (php ?
                 web_word_in_ascii_fold(
                     line + start, *offset - start, php_builtins) :
                 web_word_in(
                     line + start, *offset - start, twig_builtins))) {
                style = TUICON_SYNTAX_BUILTIN;
            } else if (php ?
                       web_word_in_ascii_fold(
                           line + start, *offset - start, php_keywords) :
                       web_word_in(
                           line + start, *offset - start, twig_keywords)) {
                style = TUICON_SYNTAX_KEYWORD;
            } else if (php && web_word_in_ascii_fold(
                                  line + start, *offset - start, php_types)) {
                style = TUICON_SYNTAX_TYPE;
            } else if (php ?
                       web_word_in_ascii_fold(
                           line + start, *offset - start, php_builtins) :
                       web_word_in(
                           line + start, *offset - start, twig_builtins)) {
                style = TUICON_SYNTAX_BUILTIN;
            }
            if (style != TUICON_SYNTAX_NORMAL) {
                html_add_span(
                    spans, span_capacity, span_count, start, *offset - start,
                    style);
            }
            continue;
        }
        if (web_ascii_digit(byte) ||
            (byte == (uint8_t)'.' && *offset + 1U < length &&
             web_ascii_digit(line[*offset + 1U]))) {
            web_tokenize_number(
                line, length, offset, spans, span_capacity, span_count,
                false);
            continue;
        }
        if (template_operator(byte)) {
            start = *offset;
            (*offset)++;
            while (*offset < length &&
                   template_operator(line[*offset]) &&
                   !template_close_at(line, length, *offset, kind)) {
                (*offset)++;
            }
            html_add_span(
                spans, span_capacity, span_count, start, *offset - start,
                TUICON_SYNTAX_OPERATOR);
            continue;
        }
        (*offset)++;
    }
}

static void template_tokenize(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    TemplateSyntaxKind kind = template_kind(*state);
    if (kind == TEMPLATE_KIND_TWIG_COMMENT) {
        template_tokenize_comment(
            line, length, offset, state, spans, span_capacity, span_count);
    } else if (kind == TEMPLATE_KIND_PHP ||
               kind == TEMPLATE_KIND_TWIG_EXPRESSION ||
               kind == TEMPLATE_KIND_TWIG_STATEMENT) {
        template_tokenize_code(
            line, length, offset, state, spans, span_capacity, span_count);
    } else {
        template_finish(state);
    }
}

static bool html_tokenize_line(
    const uint8_t *line, size_t length, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t offset = 0U;
    if (line == NULL || state == NULL || spans == NULL ||
        span_count == NULL) {
        return false;
    }
    *span_count = 0U;
    while (offset < length) {
        TemplateSyntaxKind kind;
        size_t delimiter_length;
        HtmlSyntaxMode mode = html_mode(*state);
        if ((*state & TEMPLATE_STATE_ACTIVE) != 0U) {
            template_tokenize(
                line, length, &offset, state, spans, span_capacity,
                span_count);
            continue;
        }
        if (template_open_at(
                line, length, offset, &kind, &delimiter_length)) {
            html_add_span(
                spans, span_capacity, span_count, offset, delimiter_length,
                TUICON_SYNTAX_PREPROCESSOR);
            offset += delimiter_length;
            *state |= TEMPLATE_STATE_ACTIVE;
            *state = template_set_kind(*state, kind);
            *state = template_set_lex_mode(
                *state, TEMPLATE_LEX_NORMAL);
            continue;
        }
        if (mode == HTML_MODE_COMMENT) {
            html_tokenize_comment(
                line, length, &offset, state, spans, span_capacity,
                span_count);
        } else if (mode == HTML_MODE_CDATA) {
            html_tokenize_cdata(
                line, length, &offset, state, spans, span_capacity,
                span_count);
        } else if (mode == HTML_MODE_PROCESSING) {
            html_tokenize_processing(
                line, length, &offset, state, spans, span_capacity,
                span_count);
        } else if (mode == HTML_MODE_DECLARATION ||
                   mode == HTML_MODE_DECLARATION_SINGLE ||
                   mode == HTML_MODE_DECLARATION_DOUBLE) {
            html_tokenize_declaration(
                line, length, &offset, state, spans, span_capacity,
                span_count);
        } else if (mode == HTML_MODE_ATTRIBUTE_SINGLE ||
                   mode == HTML_MODE_ATTRIBUTE_DOUBLE ||
                   mode == HTML_MODE_ATTRIBUTE_UNQUOTED) {
            html_tokenize_attribute_continuation(
                line, length, &offset, state, spans, span_capacity,
                span_count);
        } else if (mode == HTML_MODE_TAG) {
            html_tokenize_tag(
                line, length, &offset, state, spans, span_capacity,
                span_count);
        } else if (mode == HTML_MODE_RAW_SCRIPT ||
                   mode == HTML_MODE_RAW_STYLE ||
                   mode == HTML_MODE_RAW_TEXTAREA ||
                   mode == HTML_MODE_RAW_TITLE) {
            html_tokenize_raw(
                line, length, &offset, state, spans, span_capacity,
                span_count);
        } else {
            html_tokenize_text(
                line, length, &offset, state, spans, span_capacity,
                span_count);
        }
    }
    return true;
}

static bool javascript_tokenize_line(
    const uint8_t *line, size_t length, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t offset = 0U;
    WebSyntaxMode mode;
    if (line == NULL || state == NULL || spans == NULL ||
        span_count == NULL) {
        return false;
    }
    mode = web_mode(*state);
    if (mode > WEB_MODE_TEMPLATE_STRING) mode = WEB_MODE_NORMAL;
    *state = web_set_mode(0U, mode);
    *span_count = 0U;
    web_tokenize_javascript(
        line, length, &offset, state, spans, span_capacity, span_count);
    return true;
}

static bool css_tokenize_line(
    const uint8_t *line, size_t length, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t offset = 0U;
    WebSyntaxMode mode;
    if (line == NULL || state == NULL || spans == NULL ||
        span_count == NULL) {
        return false;
    }
    mode = web_mode(*state);
    if (mode > WEB_MODE_DOUBLE_STRING) mode = WEB_MODE_NORMAL;
    *state = web_set_mode(0U, mode);
    *span_count = 0U;
    web_tokenize_css(
        line, length, &offset, state, spans, span_capacity, span_count);
    return true;
}

const TuiconSyntaxPluginDescriptorV1 *tuicon_syntax_plugin_v1(void);

const TuiconSyntaxPluginDescriptorV1 *tuicon_syntax_plugin_v1(void) {
#if defined(TUICON_WEB_PLUGIN_PHP)
    static const TuiconSyntaxPluginDescriptorV1 descriptor = {
        .abi_version = TUICON_SYNTAX_PLUGIN_ABI_V1,
        .struct_size = sizeof(descriptor),
        .id = "php",
        .name = "PHP + HTML",
        .extensions = "php,phtml,php3,php4,php5,phps,inc,PHP,PHTML",
        .filenames = "",
        .shebang = "php",
        .max_line_bytes = TUICON_SYNTAX_PLUGIN_MAX_LINE_BYTES,
        .tokenize_line = html_tokenize_line
    };
#elif defined(TUICON_WEB_PLUGIN_TWIG)
    static const TuiconSyntaxPluginDescriptorV1 descriptor = {
        .abi_version = TUICON_SYNTAX_PLUGIN_ABI_V1,
        .struct_size = sizeof(descriptor),
        .id = "twig",
        .name = "Twig + HTML",
        .extensions = "twig,TWIG",
        .filenames = "",
        .shebang = "",
        .max_line_bytes = TUICON_SYNTAX_PLUGIN_MAX_LINE_BYTES,
        .tokenize_line = html_tokenize_line
    };
#elif defined(TUICON_WEB_PLUGIN_JAVASCRIPT)
    static const TuiconSyntaxPluginDescriptorV1 descriptor = {
        .abi_version = TUICON_SYNTAX_PLUGIN_ABI_V1,
        .struct_size = sizeof(descriptor),
        .id = "javascript",
        .name = "JavaScript",
        .extensions = "js,mjs,cjs,JS,MJS,CJS",
        .filenames = "",
        .shebang = "node",
        .max_line_bytes = TUICON_SYNTAX_PLUGIN_MAX_LINE_BYTES,
        .tokenize_line = javascript_tokenize_line
    };
#elif defined(TUICON_WEB_PLUGIN_CSS)
    static const TuiconSyntaxPluginDescriptorV1 descriptor = {
        .abi_version = TUICON_SYNTAX_PLUGIN_ABI_V1,
        .struct_size = sizeof(descriptor),
        .id = "css",
        .name = "CSS",
        .extensions = "css,CSS",
        .filenames = "",
        .shebang = "",
        .max_line_bytes = TUICON_SYNTAX_PLUGIN_MAX_LINE_BYTES,
        .tokenize_line = css_tokenize_line
    };
#else
    static const TuiconSyntaxPluginDescriptorV1 descriptor = {
        .abi_version = TUICON_SYNTAX_PLUGIN_ABI_V1,
        .struct_size = sizeof(descriptor),
        .id = "html",
        .name = "HTML",
        .extensions = "html,htm,xhtml,shtml,hta,HTML,HTM,XHTML,SHTML,HTA",
        .filenames = "",
        .shebang = "",
        .max_line_bytes = TUICON_SYNTAX_PLUGIN_MAX_LINE_BYTES,
        .tokenize_line = html_tokenize_line
    };
#endif
    (void)html_tokenize_line;
    (void)javascript_tokenize_line;
    (void)css_tokenize_line;
    return &descriptor;
}
