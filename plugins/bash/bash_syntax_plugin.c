#include "tuicon/syntax_plugin.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum BashSyntaxMode {
    BASH_MODE_NORMAL = 0,
    BASH_MODE_SINGLE_STRING,
    BASH_MODE_DOUBLE_STRING,
    BASH_MODE_ANSI_STRING,
    BASH_MODE_BACKTICK
} BashSyntaxMode;

#define BASH_STATE_MODE_MASK UINT64_C(0xff)
#define BASH_STATE_HEREDOC_HASH_SHIFT 8U
#define BASH_STATE_HEREDOC_HASH_MASK \
    (UINT64_C(0xffffffff) << BASH_STATE_HEREDOC_HASH_SHIFT)
#define BASH_STATE_HEREDOC_LENGTH_SHIFT 40U
#define BASH_STATE_HEREDOC_LENGTH_MASK \
    (UINT64_C(0xff) << BASH_STATE_HEREDOC_LENGTH_SHIFT)
#define BASH_STATE_HEREDOC_ACTIVE (UINT64_C(1) << 48U)
#define BASH_STATE_HEREDOC_STRIP_TABS (UINT64_C(1) << 49U)

static BashSyntaxMode bash_mode(uint64_t state) {
    return (BashSyntaxMode)(state & BASH_STATE_MODE_MASK);
}

static uint64_t bash_set_mode(uint64_t state, BashSyntaxMode mode) {
    return (state & ~BASH_STATE_MODE_MASK) | (uint64_t)mode;
}

static bool bash_space(uint8_t byte) {
    return byte == (uint8_t)' ' || byte == (uint8_t)'\t' ||
           byte == (uint8_t)'\r' || byte == (uint8_t)'\n';
}

static bool bash_alpha(uint8_t byte) {
    return (byte >= (uint8_t)'a' && byte <= (uint8_t)'z') ||
           (byte >= (uint8_t)'A' && byte <= (uint8_t)'Z');
}

static bool bash_digit(uint8_t byte) {
    return byte >= (uint8_t)'0' && byte <= (uint8_t)'9';
}

static bool bash_name_start(uint8_t byte) {
    return bash_alpha(byte) || byte == (uint8_t)'_' || byte >= 0x80U;
}

static bool bash_name_byte(uint8_t byte) {
    return bash_name_start(byte) || bash_digit(byte);
}

static bool bash_word_in(const uint8_t *text, size_t length,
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

static void bash_add_span(
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count,
    size_t start, size_t length, TuiconSyntaxStyle style) {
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

static uint32_t bash_hash(const uint8_t *text, size_t length) {
    uint32_t hash = UINT32_C(2166136261);
    size_t index;
    for (index = 0U; index < length; index++) {
        hash ^= (uint32_t)text[index];
        hash *= UINT32_C(16777619);
    }
    return hash;
}

static bool bash_tokenize_heredoc(
    const uint8_t *line, size_t length, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t start = 0U;
    size_t delimiter_length = (size_t)(
        (*state & BASH_STATE_HEREDOC_LENGTH_MASK) >>
        BASH_STATE_HEREDOC_LENGTH_SHIFT);
    uint32_t delimiter_hash = (uint32_t)(
        (*state & BASH_STATE_HEREDOC_HASH_MASK) >>
        BASH_STATE_HEREDOC_HASH_SHIFT);
    if ((*state & BASH_STATE_HEREDOC_STRIP_TABS) != 0U) {
        while (start < length && line[start] == (uint8_t)'\t') start++;
    }
    if (length - start == delimiter_length &&
        bash_hash(line + start, delimiter_length) == delimiter_hash) {
        bash_add_span(
            spans, span_capacity, span_count, start, delimiter_length,
            TUICON_SYNTAX_PREPROCESSOR);
        *state = 0U;
    } else {
        bash_add_span(
            spans, span_capacity, span_count, 0U, length,
            TUICON_SYNTAX_STRING);
    }
    return true;
}

static void bash_record_heredoc(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state) {
    bool strip_tabs = false;
    uint8_t quote = 0U;
    size_t start, delimiter_length;
    *offset += 2U;
    if (*offset < length && line[*offset] == (uint8_t)'-') {
        strip_tabs = true;
        (*offset)++;
    }
    while (*offset < length && bash_space(line[*offset])) (*offset)++;
    if (*offset < length &&
        (line[*offset] == (uint8_t)'\'' ||
         line[*offset] == (uint8_t)'"')) {
        quote = line[*offset];
        (*offset)++;
    }
    start = *offset;
    while (*offset < length && *offset - start < 255U) {
        uint8_t byte = line[*offset];
        if ((quote != 0U && byte == quote) ||
            (quote == 0U &&
             (bash_space(byte) || byte == (uint8_t)';' ||
              byte == (uint8_t)'|' || byte == (uint8_t)'&' ||
              byte == (uint8_t)'<' || byte == (uint8_t)'>'))) {
            break;
        }
        (*offset)++;
    }
    delimiter_length = *offset - start;
    if (quote != 0U && *offset < length && line[*offset] == quote) {
        (*offset)++;
    }
    if (delimiter_length == 0U) return;
    *state &= ~(BASH_STATE_HEREDOC_HASH_MASK |
                BASH_STATE_HEREDOC_LENGTH_MASK |
                BASH_STATE_HEREDOC_STRIP_TABS);
    *state |= BASH_STATE_HEREDOC_ACTIVE |
              ((uint64_t)bash_hash(line + start, delimiter_length) <<
               BASH_STATE_HEREDOC_HASH_SHIFT) |
              ((uint64_t)delimiter_length <<
               BASH_STATE_HEREDOC_LENGTH_SHIFT);
    if (strip_tabs) *state |= BASH_STATE_HEREDOC_STRIP_TABS;
}

static void bash_tokenize_string(
    const uint8_t *line, size_t length, size_t *offset, uint64_t *state,
    uint8_t quote, BashSyntaxMode mode, bool escapes,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    size_t start = *offset;
    bool escaped = false;
    bool closed = false;
    if (bash_mode(*state) == BASH_MODE_NORMAL) {
        if (mode == BASH_MODE_ANSI_STRING) (*offset)++;
        (*offset)++;
    }
    while (*offset < length) {
        uint8_t byte = line[*offset];
        (*offset)++;
        if (escapes && escaped) {
            escaped = false;
        } else if (escapes && byte == (uint8_t)'\\') {
            escaped = true;
        } else if (byte == quote) {
            closed = true;
            break;
        }
    }
    *state = bash_set_mode(
        *state, closed ? BASH_MODE_NORMAL : mode);
    bash_add_span(
        spans, span_capacity, span_count, start, *offset - start,
        TUICON_SYNTAX_STRING);
}

static size_t bash_variable_end(
    const uint8_t *line, size_t length, size_t offset) {
    size_t index = offset + 1U;
    if (index >= length) return index;
    if (line[index] == (uint8_t)'{' ||
        line[index] == (uint8_t)'(') {
        uint8_t opening = line[index];
        uint8_t closing = opening == (uint8_t)'{' ?
                          (uint8_t)'}' : (uint8_t)')';
        size_t depth = 1U;
        index++;
        if (opening == (uint8_t)'(' && index < length &&
            line[index] == (uint8_t)'(') {
            depth++;
            index++;
        }
        while (index < length && depth > 0U) {
            if (line[index] == opening) {
                depth++;
            } else if (line[index] == closing) {
                depth--;
            }
            index++;
        }
        return index;
    }
    if (bash_name_start(line[index])) {
        index++;
        while (index < length && bash_name_byte(line[index])) index++;
        return index;
    }
    return index + 1U <= length ? index + 1U : length;
}

static bool bash_operator(uint8_t byte) {
    return byte == (uint8_t)'&' || byte == (uint8_t)'|' ||
           byte == (uint8_t)';' || byte == (uint8_t)'<' ||
           byte == (uint8_t)'>' || byte == (uint8_t)'(' ||
           byte == (uint8_t)')' || byte == (uint8_t)'{' ||
           byte == (uint8_t)'}' || byte == (uint8_t)'[' ||
           byte == (uint8_t)']' || byte == (uint8_t)'!' ||
           byte == (uint8_t)'=';
}

static bool bash_tokenize_line(
    const uint8_t *line, size_t length, uint64_t *state,
    TuiconSyntaxSpan *spans, size_t span_capacity, size_t *span_count) {
    static const char keywords[] =
        "case coproc do done elif else esac fi for function if in select "
        "then time until while";
    static const char builtins[] =
        "alias bg bind break builtin caller cd command compgen complete "
        "continue declare dirs disown echo enable eval exec exit export false "
        "fc fg getopts hash help history jobs kill let local logout mapfile "
        "popd printf pushd pwd read readarray readonly return set shift shopt "
        "source suspend test times trap true type typeset ulimit umask unalias "
        "unset wait";
    size_t offset = 0U;
    BashSyntaxMode mode;
    if (line == NULL || state == NULL || spans == NULL ||
        span_count == NULL) {
        return false;
    }
    *span_count = 0U;
    if ((*state & BASH_STATE_HEREDOC_ACTIVE) != 0U) {
        return bash_tokenize_heredoc(
            line, length, state, spans, span_capacity, span_count);
    }
    mode = bash_mode(*state);
    if (mode > BASH_MODE_BACKTICK) {
        mode = BASH_MODE_NORMAL;
        *state = bash_set_mode(*state, mode);
    }
    while (offset < length) {
        uint8_t byte = line[offset];
        size_t start;
        mode = bash_mode(*state);
        if (mode == BASH_MODE_SINGLE_STRING) {
            bash_tokenize_string(
                line, length, &offset, state, (uint8_t)'\'', mode, false,
                spans, span_capacity, span_count);
            continue;
        }
        if (mode == BASH_MODE_DOUBLE_STRING) {
            bash_tokenize_string(
                line, length, &offset, state, (uint8_t)'"', mode, true,
                spans, span_capacity, span_count);
            continue;
        }
        if (mode == BASH_MODE_ANSI_STRING) {
            bash_tokenize_string(
                line, length, &offset, state, (uint8_t)'\'', mode, true,
                spans, span_capacity, span_count);
            continue;
        }
        if (mode == BASH_MODE_BACKTICK) {
            bash_tokenize_string(
                line, length, &offset, state, (uint8_t)'`', mode, true,
                spans, span_capacity, span_count);
            continue;
        }
        if (byte == (uint8_t)'#' &&
            (offset == 0U || bash_space(line[offset - 1U]) ||
             bash_operator(line[offset - 1U]))) {
            bash_add_span(
                spans, span_capacity, span_count, offset, length - offset,
                offset == 0U && length > 1U &&
                line[1U] == (uint8_t)'!' ?
                TUICON_SYNTAX_PREPROCESSOR : TUICON_SYNTAX_COMMENT);
            offset = length;
            continue;
        }
        if (byte == (uint8_t)'$' && offset + 1U < length &&
            line[offset + 1U] == (uint8_t)'\'') {
            bash_tokenize_string(
                line, length, &offset, state, (uint8_t)'\'',
                BASH_MODE_ANSI_STRING, true, spans, span_capacity,
                span_count);
            continue;
        }
        if (byte == (uint8_t)'\'' || byte == (uint8_t)'"' ||
            byte == (uint8_t)'`') {
            BashSyntaxMode string_mode =
                byte == (uint8_t)'\'' ? BASH_MODE_SINGLE_STRING :
                byte == (uint8_t)'"' ? BASH_MODE_DOUBLE_STRING :
                BASH_MODE_BACKTICK;
            bash_tokenize_string(
                line, length, &offset, state, byte, string_mode,
                byte != (uint8_t)'\'', spans, span_capacity, span_count);
            continue;
        }
        if (byte == (uint8_t)'$') {
            size_t end = bash_variable_end(line, length, offset);
            bash_add_span(
                spans, span_capacity, span_count, offset, end - offset,
                TUICON_SYNTAX_BUILTIN);
            offset = end;
            continue;
        }
        if (byte == (uint8_t)'<' && offset + 1U < length &&
            line[offset + 1U] == (uint8_t)'<' &&
            !(offset + 2U < length &&
              line[offset + 2U] == (uint8_t)'<')) {
            start = offset;
            bash_record_heredoc(line, length, &offset, state);
            bash_add_span(
                spans, span_capacity, span_count, start, offset - start,
                TUICON_SYNTAX_PREPROCESSOR);
            continue;
        }
        if (bash_name_start(byte)) {
            TuiconSyntaxStyle style = TUICON_SYNTAX_NORMAL;
            start = offset;
            offset++;
            while (offset < length && bash_name_byte(line[offset])) offset++;
            if (bash_word_in(line + start, offset - start, keywords)) {
                style = TUICON_SYNTAX_KEYWORD;
            } else if (bash_word_in(
                           line + start, offset - start, builtins)) {
                style = TUICON_SYNTAX_BUILTIN;
            } else if (offset < length &&
                       line[offset] == (uint8_t)'=') {
                style = TUICON_SYNTAX_TYPE;
            }
            if (style != TUICON_SYNTAX_NORMAL) {
                bash_add_span(
                    spans, span_capacity, span_count, start, offset - start,
                    style);
            }
            continue;
        }
        if (bash_digit(byte)) {
            start = offset;
            offset++;
            while (offset < length &&
                   (bash_digit(line[offset]) ||
                    line[offset] == (uint8_t)'_')) {
                offset++;
            }
            bash_add_span(
                spans, span_capacity, span_count, start, offset - start,
                TUICON_SYNTAX_NUMBER);
            continue;
        }
        if (bash_operator(byte)) {
            start = offset;
            offset++;
            while (offset < length && bash_operator(line[offset])) offset++;
            bash_add_span(
                spans, span_capacity, span_count, start, offset - start,
                TUICON_SYNTAX_OPERATOR);
            continue;
        }
        offset++;
    }
    return true;
}

const TuiconSyntaxPluginDescriptorV1 *tuicon_syntax_plugin_v1(void);

const TuiconSyntaxPluginDescriptorV1 *tuicon_syntax_plugin_v1(void) {
    static const TuiconSyntaxPluginDescriptorV1 descriptor = {
        .abi_version = TUICON_SYNTAX_PLUGIN_ABI_V1,
        .struct_size = sizeof(descriptor),
        .id = "bash",
        .name = "Bash",
        .extensions = "sh,bash,SH,BASH",
        .filenames = ".bashrc,.bash_profile,.bash_login,.profile",
        .shebang = "sh",
        .max_line_bytes = TUICON_SYNTAX_PLUGIN_MAX_LINE_BYTES,
        .tokenize_line = bash_tokenize_line
    };
    return &descriptor;
}
