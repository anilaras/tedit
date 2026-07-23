#include "tuicon/syntax.h"
#include "tuicon/unicode.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void tuicon_syntax_default(TuiconSyntaxDefinition *definition) {
    memset(definition, 0, sizeof(*definition));
    definition->case_sensitive = true;
    definition->single_quote_strings = true;
    definition->double_quote_strings = true;
    definition->flavor = TUICON_SYNTAX_GENERIC;
}

static void tuicon_syntax_copy(char *destination, size_t capacity, const char *source) {
    size_t length = strlen(source);
    if (length >= capacity) length = capacity - 1U;
    memcpy(destination, source, length); destination[length] = '\0';
}

static bool tuicon_syntax_copy_checked(char *destination, size_t capacity,
                                       const char *source) {
    size_t length = strlen(source);
    if (length >= capacity) return false;
    memcpy(destination, source, length + 1U);
    return true;
}

void tuicon_syntax_builtin_c(TuiconSyntaxDefinition *definition) {
    if (definition == NULL) return;
    tuicon_syntax_default(definition);
    tuicon_syntax_copy(definition->id, sizeof(definition->id), "c");
    tuicon_syntax_copy(definition->name, sizeof(definition->name), "C");
    tuicon_syntax_copy(definition->extensions, sizeof(definition->extensions), "c,h");
    tuicon_syntax_copy(definition->keywords, sizeof(definition->keywords),
                       "auto break case const continue default do else enum extern for goto if inline "
                       "register restrict return sizeof static struct switch typedef union volatile while "
                       "_Alignas _Alignof _Atomic _Bool _Complex _Generic _Imaginary _Noreturn "
                       "_Static_assert _Thread_local");
    tuicon_syntax_copy(definition->types, sizeof(definition->types),
                       "char double float int long short signed unsigned void size_t ssize_t "
                       "int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t bool");
    tuicon_syntax_copy(definition->builtins, sizeof(definition->builtins),
                       "NULL true false stdin stdout stderr");
    tuicon_syntax_copy(definition->line_comment, sizeof(definition->line_comment), "//");
    tuicon_syntax_copy(definition->block_comment_start, sizeof(definition->block_comment_start), "/*");
    tuicon_syntax_copy(definition->block_comment_end, sizeof(definition->block_comment_end), "*/");
    definition->flavor = TUICON_SYNTAX_C; definition->valid = true;
}

void tuicon_syntax_builtin_cpp(TuiconSyntaxDefinition *definition) {
    if (definition == NULL) return;
    tuicon_syntax_builtin_c(definition);
    tuicon_syntax_copy(definition->id, sizeof(definition->id), "cpp");
    tuicon_syntax_copy(definition->name, sizeof(definition->name), "C++");
    tuicon_syntax_copy(definition->extensions, sizeof(definition->extensions),
                       "cc,cpp,cxx,h,hh,hpp,hxx,ipp");
    tuicon_syntax_copy(definition->keywords, sizeof(definition->keywords),
                       "alignas alignof and and_eq asm atomic_cancel atomic_commit atomic_noexcept "
                       "auto bitand bitor bool break case catch char char8_t char16_t char32_t class "
                       "compl concept const consteval constexpr constinit const_cast continue co_await "
                       "co_return co_yield decltype default delete do double dynamic_cast else enum "
                       "explicit export extern false float for friend goto if inline int long mutable "
                       "namespace new noexcept not not_eq nullptr operator or or_eq private protected "
                       "public reflexpr register reinterpret_cast requires return short signed sizeof "
                       "static static_assert static_cast struct switch synchronized template this "
                       "thread_local throw true try typedef typeid typename union unsigned using virtual "
                       "void volatile wchar_t while xor xor_eq");
    tuicon_syntax_copy(definition->types, sizeof(definition->types),
                       "size_t ssize_t string string_view vector array map unordered_map set unique_ptr "
                       "shared_ptr optional variant tuple int8_t int16_t int32_t int64_t uint8_t "
                       "uint16_t uint32_t uint64_t");
    tuicon_syntax_copy(definition->builtins, sizeof(definition->builtins),
                       "std nullptr true false cin cout cerr clog");
    definition->flavor = TUICON_SYNTAX_CPP;
}

void tuicon_syntax_builtin_python(TuiconSyntaxDefinition *definition) {
    if (definition == NULL) return;
    tuicon_syntax_default(definition);
    tuicon_syntax_copy(definition->id, sizeof(definition->id), "python");
    tuicon_syntax_copy(definition->name, sizeof(definition->name), "Python");
    tuicon_syntax_copy(definition->extensions, sizeof(definition->extensions), "py,pyw,pyi");
    tuicon_syntax_copy(definition->shebang, sizeof(definition->shebang), "python");
    tuicon_syntax_copy(definition->keywords, sizeof(definition->keywords),
                       "False None True and as assert async await break class continue def del elif "
                       "else except finally for from global if import in is lambda nonlocal not or pass "
                       "raise return try while with yield match case type");
    tuicon_syntax_copy(definition->types, sizeof(definition->types),
                       "bool bytearray bytes complex dict float frozenset int list memoryview object "
                       "range set slice str tuple type");
    tuicon_syntax_copy(definition->builtins, sizeof(definition->builtins),
                       "abs all any ascii bin breakpoint callable chr classmethod compile delattr dir "
                       "divmod enumerate eval exec filter format getattr globals hasattr hash help hex "
                       "id input isinstance issubclass iter len locals map max min next oct open ord "
                       "pow print property repr reversed round setattr sorted staticmethod sum super vars zip");
    tuicon_syntax_copy(definition->line_comment, sizeof(definition->line_comment), "#");
    definition->flavor = TUICON_SYNTAX_PYTHON; definition->valid = true;
}

static bool tuicon_syntax_extension_is(const char *path, const char *extension) {
    const char *dot = strrchr(path, '.');
    return dot != NULL && strcmp(dot + 1, extension) == 0;
}

static bool tuicon_syntax_contains(const uint8_t *data, size_t length,
                                   const char *needle) {
    size_t needle_length = strlen(needle), offset;
    if (needle_length == 0U) return true;
    if (data == NULL || needle_length > length) return false;
    for (offset = 0U; offset <= length - needle_length; offset++) {
        if (memcmp(data + offset, needle, needle_length) == 0) return true;
    }
    return false;
}

static bool tuicon_syntax_list_has_text(const char *list, const char *wanted) {
    const char *position = list;
    size_t wanted_length;
    if (list == NULL || wanted == NULL || wanted[0] == '\0') return false;
    wanted_length = strlen(wanted);
    while (*position != '\0') {
        const char *start;
        size_t length;
        while (*position == ' ' || *position == '\t' || *position == ',') position++;
        start = position;
        while (*position != '\0' && *position != ' ' &&
               *position != '\t' && *position != ',') position++;
        length = (size_t)(position - start);
        if (length == wanted_length && memcmp(start, wanted, length) == 0) return true;
    }
    return false;
}

bool tuicon_syntax_definition_matches(const TuiconSyntaxDefinition *definition,
                                      const char *path, const uint8_t *first_line,
                                      size_t first_line_length) {
    const char *base = path, *slash, *dot;
    if (definition == NULL || !definition->valid) return false;
    if (path != NULL && path[0] != '\0') {
        slash = strrchr(path, '/');
        if (slash != NULL) base = slash + 1;
        if (tuicon_syntax_list_has_text(definition->filenames, base)) return true;
        dot = strrchr(base, '.');
        if (dot != NULL && dot[1] != '\0' &&
            tuicon_syntax_list_has_text(definition->extensions, dot + 1)) return true;
    }
    return definition->shebang[0] != '\0' && first_line != NULL &&
           first_line_length >= 2U && first_line[0] == (uint8_t)'#' &&
           first_line[1] == (uint8_t)'!' &&
           tuicon_syntax_contains(first_line, first_line_length, definition->shebang);
}

bool tuicon_syntax_detect(const char *path, const uint8_t *first_line, size_t first_line_length,
                          TuiconSyntaxDefinition *definition) {
    if (definition == NULL) return false;
    if (path != NULL && (tuicon_syntax_extension_is(path, "cpp") ||
        tuicon_syntax_extension_is(path, "cc") || tuicon_syntax_extension_is(path, "cxx") ||
        tuicon_syntax_extension_is(path, "hpp") || tuicon_syntax_extension_is(path, "hh") ||
        tuicon_syntax_extension_is(path, "hxx") || tuicon_syntax_extension_is(path, "ipp"))) {
        tuicon_syntax_builtin_cpp(definition); return true;
    }
    if (path != NULL && (tuicon_syntax_extension_is(path, "c") ||
        tuicon_syntax_extension_is(path, "h"))) {
        tuicon_syntax_builtin_c(definition); return true;
    }
    if (path != NULL && (tuicon_syntax_extension_is(path, "py") ||
        tuicon_syntax_extension_is(path, "pyw") || tuicon_syntax_extension_is(path, "pyi"))) {
        tuicon_syntax_builtin_python(definition); return true;
    }
    if (first_line != NULL && first_line_length >= 2U &&
        first_line[0] == (uint8_t)'#' && first_line[1] == (uint8_t)'!' &&
        tuicon_syntax_contains(first_line, first_line_length, "python")) {
        tuicon_syntax_builtin_python(definition); return true;
    }
    memset(definition, 0, sizeof(*definition)); return false;
}

static void tuicon_syntax_trim(char **text) {
    char *start = *text, *end;
    while (*start == ' ' || *start == '\t') start++;
    end = start + strlen(start);
    while (end > start && (end[-1] == ' ' || end[-1] == '\t' ||
                           end[-1] == '\r' || end[-1] == '\n')) end--;
    *end = '\0'; *text = start;
}

static bool tuicon_syntax_parse_bool(const char *text, bool *value) {
    if (strcmp(text, "true") == 0 || strcmp(text, "yes") == 0 || strcmp(text, "1") == 0) {
        *value = true; return true;
    }
    if (strcmp(text, "false") == 0 || strcmp(text, "no") == 0 || strcmp(text, "0") == 0) {
        *value = false; return true;
    }
    return false;
}

static bool tuicon_syntax_assign(TuiconSyntaxDefinition *definition, const char *key,
                                 const char *value) {
    if (strcmp(key, "id") == 0) return tuicon_syntax_copy_checked(
        definition->id, sizeof(definition->id), value);
    else if (strcmp(key, "name") == 0) return tuicon_syntax_copy_checked(
        definition->name, sizeof(definition->name), value);
    else if (strcmp(key, "extensions") == 0) return tuicon_syntax_copy_checked(
        definition->extensions, sizeof(definition->extensions), value);
    else if (strcmp(key, "filenames") == 0) return tuicon_syntax_copy_checked(
        definition->filenames, sizeof(definition->filenames), value);
    else if (strcmp(key, "shebang") == 0) return tuicon_syntax_copy_checked(
        definition->shebang, sizeof(definition->shebang), value);
    else if (strcmp(key, "keywords") == 0) return tuicon_syntax_copy_checked(
        definition->keywords, sizeof(definition->keywords), value);
    else if (strcmp(key, "types") == 0) return tuicon_syntax_copy_checked(
        definition->types, sizeof(definition->types), value);
    else if (strcmp(key, "builtins") == 0) return tuicon_syntax_copy_checked(
        definition->builtins, sizeof(definition->builtins), value);
    else if (strcmp(key, "line_comment") == 0) return tuicon_syntax_copy_checked(
        definition->line_comment, sizeof(definition->line_comment), value);
    else if (strcmp(key, "block_comment_start") == 0) return tuicon_syntax_copy_checked(
        definition->block_comment_start, sizeof(definition->block_comment_start), value);
    else if (strcmp(key, "block_comment_end") == 0) return tuicon_syntax_copy_checked(
        definition->block_comment_end, sizeof(definition->block_comment_end), value);
    else if (strcmp(key, "case_sensitive") == 0) return tuicon_syntax_parse_bool(value, &definition->case_sensitive);
    else if (strcmp(key, "single_quote_strings") == 0) return tuicon_syntax_parse_bool(value, &definition->single_quote_strings);
    else if (strcmp(key, "double_quote_strings") == 0) return tuicon_syntax_parse_bool(value, &definition->double_quote_strings);
    else return false;
}

static bool tuicon_syntax_id_valid(const char *id) {
    size_t index;
    if (id[0] == '\0') return false;
    for (index = 0U; id[index] != '\0'; index++) {
        unsigned char byte = (unsigned char)id[index];
        if (isalnum((int)byte) == 0 && byte != (unsigned char)'_' &&
            byte != (unsigned char)'-' && byte != (unsigned char)'+') return false;
    }
    return true;
}

static size_t tuicon_syntax_rule_count(const char *list) {
    size_t count = 0U;
    bool in_rule = false;
    while (*list != '\0') {
        bool separator = *list == ' ' || *list == '\t' || *list == ',';
        if (!separator && !in_rule) { count++; in_rule = true; }
        else if (separator) in_rule = false;
        list++;
    }
    return count;
}

bool tuicon_syntax_definition_parse(const uint8_t *data, size_t length,
                                    TuiconSyntaxDefinition *definition,
                                    char *error, size_t error_capacity) {
    char *buffer, *line, *save = NULL;
    bool section = false, ok = true;
    if (definition == NULL || (data == NULL && length != 0U) ||
        length > TUICON_SYNTAX_MAX_FILE_BYTES) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Syntax definition exceeds its bounded input limit.");
        }
        return false;
    }
    if ((length > 0U && memchr(data, '\0', length) != NULL) ||
        !tuicon_utf8_validate(data, length)) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Syntax definition must be valid UTF-8 without NUL bytes.");
        }
        return false;
    }
    buffer = malloc(length + 1U);
    if (buffer == NULL) return false;
    if (length > 0U) memcpy(buffer, data, length);
    buffer[length] = '\0'; tuicon_syntax_default(definition);
    line = strtok_r(buffer, "\n", &save);
    while (line != NULL) {
        char *trimmed = line, *equals;
        tuicon_syntax_trim(&trimmed);
        if (trimmed[0] == '\0' || trimmed[0] == ';' || trimmed[0] == '#') {
            line = strtok_r(NULL, "\n", &save); continue;
        }
        if (trimmed[0] == '[') {
            section = strcmp(trimmed, "[syntax]") == 0;
            if (!section) ok = false;
            line = strtok_r(NULL, "\n", &save); continue;
        }
        equals = strchr(trimmed, '=');
        if (!section || equals == NULL) { ok = false; break; }
        *equals++ = '\0';
        {
            char *key = trimmed, *value = equals;
            tuicon_syntax_trim(&key); tuicon_syntax_trim(&value);
            if (!tuicon_syntax_assign(definition, key, value)) { ok = false; break; }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(buffer);
    definition->valid = ok && tuicon_syntax_id_valid(definition->id) &&
                        definition->name[0] != '\0' &&
                        ((definition->block_comment_start[0] == '\0') ==
                         (definition->block_comment_end[0] == '\0')) &&
                        tuicon_syntax_rule_count(definition->keywords) <= 1024U &&
                        tuicon_syntax_rule_count(definition->types) <= 1024U &&
                        tuicon_syntax_rule_count(definition->builtins) <= 1024U;
    if (!definition->valid && error != NULL && error_capacity > 0U) {
        (void)snprintf(error, error_capacity, "Invalid or unsupported syntax definition field.");
    }
    return definition->valid;
}

bool tuicon_syntax_definition_load(const char *path, TuiconSyntaxDefinition *definition,
                                   char *error, size_t error_capacity) {
    struct stat status;
    uint8_t *buffer = NULL;
    size_t offset = 0U;
    int fd;
    bool parsed;
    if (path == NULL || definition == NULL) return false;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0 || fstat(fd, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_size < 0 ||
        (uintmax_t)status.st_size > TUICON_SYNTAX_MAX_FILE_BYTES) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Cannot open bounded syntax definition.");
        }
        if (fd >= 0) (void)close(fd);
        return false;
    }
    if (status.st_size > 0) {
        buffer = malloc((size_t)status.st_size);
        if (buffer == NULL) { (void)close(fd); return false; }
    }
    while (offset < (size_t)status.st_size) {
        ssize_t count = read(fd, buffer + offset,
                             (size_t)status.st_size - offset);
        if (count > 0) offset += (size_t)count;
        else if (count < 0 && errno == EINTR) continue;
        else {
            free(buffer); (void)close(fd);
            if (error != NULL && error_capacity > 0U) {
                (void)snprintf(error, error_capacity,
                               "Cannot read syntax definition.");
            }
            return false;
        }
    }
    (void)close(fd);
    parsed = tuicon_syntax_definition_parse(
        buffer, offset, definition, error, error_capacity);
    free(buffer);
    return parsed;
}

static bool tuicon_syntax_word_equal(const uint8_t *word, size_t word_length,
                                     const char *candidate, size_t candidate_length,
                                     bool case_sensitive) {
    size_t index;
    if (word_length != candidate_length) return false;
    for (index = 0U; index < word_length; index++) {
        uint8_t left = word[index], right = (uint8_t)candidate[index];
        if (!case_sensitive) {
            left = (uint8_t)tolower((int)left); right = (uint8_t)tolower((int)right);
        }
        if (left != right) return false;
    }
    return true;
}

static bool tuicon_syntax_in_list(const uint8_t *word, size_t word_length,
                                  const char *list, bool case_sensitive) {
    const char *position = list;
    while (*position != '\0') {
        const char *start;
        size_t length;
        while (*position == ' ' || *position == '\t' || *position == ',') position++;
        start = position;
        while (*position != '\0' && *position != ' ' && *position != '\t' && *position != ',') position++;
        length = (size_t)(position - start);
        if (length > 0U && tuicon_syntax_word_equal(word, word_length, start, length, case_sensitive)) return true;
    }
    return false;
}

static void tuicon_syntax_span(TuiconSyntaxSpan *spans, size_t capacity, size_t *count,
                               size_t start, size_t length, TuiconSyntaxStyle style) {
    if (length == 0U || *count >= capacity) return;
    if (*count > 0U && spans[*count - 1U].style == style &&
        spans[*count - 1U].start + spans[*count - 1U].length == start) {
        spans[*count - 1U].length += length; return;
    }
    spans[*count] = (TuiconSyntaxSpan){ .start = start, .length = length, .style = style };
    (*count)++;
}

static bool tuicon_syntax_starts(const uint8_t *line, size_t length, size_t offset,
                                 const char *delimiter) {
    size_t delimiter_length = strlen(delimiter);
    return delimiter_length > 0U && delimiter_length <= length - offset &&
           memcmp(line + offset, delimiter, delimiter_length) == 0;
}

size_t tuicon_syntax_tokenize(const TuiconSyntaxDefinition *definition,
                              const uint8_t *line, size_t length,
                              TuiconSyntaxState *state,
                              TuiconSyntaxSpan *spans, size_t span_capacity) {
    size_t offset = 0U, count = 0U;
    TuiconSyntaxState local = { 0 };
    if (definition == NULL || !definition->valid || line == NULL || spans == NULL) return 0U;
    if (state == NULL) state = &local;
    while (offset < length) {
        size_t start = offset;
        uint8_t byte = line[offset];
        if (state->in_block_comment) {
            while (offset < length &&
                   !tuicon_syntax_starts(line, length, offset, definition->block_comment_end)) offset++;
            if (offset < length) {
                offset += strlen(definition->block_comment_end); state->in_block_comment = false;
            }
            tuicon_syntax_span(spans, span_capacity, &count, start, offset - start, TUICON_SYNTAX_COMMENT);
            continue;
        }
        if (state->in_triple_string) {
            while (offset + 2U < length &&
                   !(line[offset] == state->triple_quote &&
                     line[offset + 1U] == state->triple_quote &&
                     line[offset + 2U] == state->triple_quote)) offset++;
            if (offset + 2U < length) { offset += 3U; state->in_triple_string = false; }
            else offset = length;
            tuicon_syntax_span(spans, span_capacity, &count, start, offset - start, TUICON_SYNTAX_STRING);
            continue;
        }
        if (tuicon_syntax_starts(line, length, offset, definition->line_comment)) {
            tuicon_syntax_span(spans, span_capacity, &count, offset, length - offset, TUICON_SYNTAX_COMMENT);
            break;
        }
        if (tuicon_syntax_starts(line, length, offset, definition->block_comment_start)) {
            offset += strlen(definition->block_comment_start);
            while (offset < length &&
                   !tuicon_syntax_starts(line, length, offset,
                                         definition->block_comment_end)) offset++;
            if (offset < length) {
                offset += strlen(definition->block_comment_end);
            } else {
                state->in_block_comment = true;
            }
            tuicon_syntax_span(spans, span_capacity, &count, start, offset - start,
                               TUICON_SYNTAX_COMMENT);
            continue;
        }
        if (definition->flavor == TUICON_SYNTAX_PYTHON && offset + 2U < length &&
            (byte == (uint8_t)'\'' || byte == (uint8_t)'"') &&
            line[offset + 1U] == byte && line[offset + 2U] == byte) {
            offset += 3U;
            while (offset + 2U < length &&
                   !(line[offset] == byte && line[offset + 1U] == byte &&
                     line[offset + 2U] == byte)) offset++;
            if (offset + 2U < length) {
                offset += 3U;
            } else {
                offset = length;
                state->in_triple_string = true; state->triple_quote = byte;
            }
            tuicon_syntax_span(spans, span_capacity, &count, start, offset - start,
                               TUICON_SYNTAX_STRING);
            continue;
        }
        if ((byte == (uint8_t)'\'' && definition->single_quote_strings) ||
            (byte == (uint8_t)'"' && definition->double_quote_strings)) {
            uint8_t quote = byte;
            offset++;
            while (offset < length) {
                if (line[offset] == (uint8_t)'\\' && offset + 1U < length) { offset += 2U; continue; }
                if (line[offset++] == quote) break;
            }
            tuicon_syntax_span(spans, span_capacity, &count, start, offset - start, TUICON_SYNTAX_STRING);
            continue;
        }
        if ((definition->flavor == TUICON_SYNTAX_C || definition->flavor == TUICON_SYNTAX_CPP) &&
            byte == (uint8_t)'#') {
            size_t prefix = 0U;
            while (prefix < offset && (line[prefix] == (uint8_t)' ' || line[prefix] == (uint8_t)'\t')) prefix++;
            if (prefix == offset) {
                tuicon_syntax_span(spans, span_capacity, &count, offset, length - offset,
                                   TUICON_SYNTAX_PREPROCESSOR);
                break;
            }
        }
        if ((byte >= (uint8_t)'0' && byte <= (uint8_t)'9') ||
            (byte == (uint8_t)'.' && offset + 1U < length &&
             line[offset + 1U] >= (uint8_t)'0' && line[offset + 1U] <= (uint8_t)'9')) {
            offset++;
            while (offset < length && (isalnum((int)line[offset]) != 0 ||
                   line[offset] == (uint8_t)'.' || line[offset] == (uint8_t)'_')) offset++;
            tuicon_syntax_span(spans, span_capacity, &count, start, offset - start, TUICON_SYNTAX_NUMBER);
            continue;
        }
        if (isalpha((int)byte) != 0 || byte == (uint8_t)'_' || byte >= 0x80U) {
            TuiconSyntaxStyle style = TUICON_SYNTAX_NORMAL;
            offset++;
            while (offset < length && (isalnum((int)line[offset]) != 0 ||
                   line[offset] == (uint8_t)'_' || line[offset] >= 0x80U)) offset++;
            if (tuicon_syntax_in_list(line + start, offset - start, definition->keywords,
                                      definition->case_sensitive)) style = TUICON_SYNTAX_KEYWORD;
            else if (tuicon_syntax_in_list(line + start, offset - start, definition->types,
                                           definition->case_sensitive)) style = TUICON_SYNTAX_TYPE;
            else if (tuicon_syntax_in_list(line + start, offset - start, definition->builtins,
                                           definition->case_sensitive)) style = TUICON_SYNTAX_BUILTIN;
            tuicon_syntax_span(spans, span_capacity, &count, start, offset - start, style);
            continue;
        }
        offset++;
        tuicon_syntax_span(spans, span_capacity, &count, start, 1U,
                           strchr("+-*/%=!<>|&^~?:.,;()[]{}", (int)byte) != NULL ?
                           TUICON_SYNTAX_OPERATOR : TUICON_SYNTAX_NORMAL);
    }
    return count;
}
