#include "tedit/syntax.h"
#include "tedit/unicode.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void tedit_syntax_default(TeditSyntaxDefinition *definition) {
    memset(definition, 0, sizeof(*definition));
    definition->case_sensitive = true;
    definition->single_quote_strings = true;
    definition->double_quote_strings = true;
    definition->flavor = TEDIT_SYNTAX_GENERIC;
}

static void tedit_syntax_copy(char *destination, size_t capacity, const char *source) {
    size_t length = strlen(source);
    if (length >= capacity) length = capacity - 1U;
    memcpy(destination, source, length); destination[length] = '\0';
}

static bool tedit_syntax_copy_checked(char *destination, size_t capacity,
                                       const char *source) {
    size_t length = strlen(source);
    if (length >= capacity) return false;
    memcpy(destination, source, length + 1U);
    return true;
}

void tedit_syntax_builtin_c(TeditSyntaxDefinition *definition) {
    if (definition == NULL) return;
    tedit_syntax_default(definition);
    tedit_syntax_copy(definition->id, sizeof(definition->id), "c");
    tedit_syntax_copy(definition->name, sizeof(definition->name), "C");
    tedit_syntax_copy(definition->extensions, sizeof(definition->extensions), "c,h");
    tedit_syntax_copy(definition->keywords, sizeof(definition->keywords),
                       "auto break case const continue default do else enum extern for goto if inline "
                       "register restrict return sizeof static struct switch typedef union volatile while "
                       "_Alignas _Alignof _Atomic _Bool _Complex _Generic _Imaginary _Noreturn "
                       "_Static_assert _Thread_local");
    tedit_syntax_copy(definition->types, sizeof(definition->types),
                       "char double float int long short signed unsigned void size_t ssize_t "
                       "int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t bool");
    tedit_syntax_copy(definition->builtins, sizeof(definition->builtins),
                       "NULL true false stdin stdout stderr");
    tedit_syntax_copy(definition->line_comment, sizeof(definition->line_comment), "//");
    tedit_syntax_copy(definition->block_comment_start, sizeof(definition->block_comment_start), "/*");
    tedit_syntax_copy(definition->block_comment_end, sizeof(definition->block_comment_end), "*/");
    definition->flavor = TEDIT_SYNTAX_C; definition->valid = true;
}

void tedit_syntax_builtin_cpp(TeditSyntaxDefinition *definition) {
    if (definition == NULL) return;
    tedit_syntax_builtin_c(definition);
    tedit_syntax_copy(definition->id, sizeof(definition->id), "cpp");
    tedit_syntax_copy(definition->name, sizeof(definition->name), "C++");
    tedit_syntax_copy(definition->extensions, sizeof(definition->extensions),
                       "cc,cpp,cxx,h,hh,hpp,hxx,ipp");
    tedit_syntax_copy(definition->keywords, sizeof(definition->keywords),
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
    tedit_syntax_copy(definition->types, sizeof(definition->types),
                       "size_t ssize_t string string_view vector array map unordered_map set unique_ptr "
                       "shared_ptr optional variant tuple int8_t int16_t int32_t int64_t uint8_t "
                       "uint16_t uint32_t uint64_t");
    tedit_syntax_copy(definition->builtins, sizeof(definition->builtins),
                       "std nullptr true false cin cout cerr clog");
    definition->flavor = TEDIT_SYNTAX_CPP;
}

void tedit_syntax_builtin_python(TeditSyntaxDefinition *definition) {
    if (definition == NULL) return;
    tedit_syntax_default(definition);
    tedit_syntax_copy(definition->id, sizeof(definition->id), "python");
    tedit_syntax_copy(definition->name, sizeof(definition->name), "Python");
    tedit_syntax_copy(definition->extensions, sizeof(definition->extensions), "py,pyw,pyi");
    tedit_syntax_copy(definition->shebang, sizeof(definition->shebang), "python");
    tedit_syntax_copy(definition->keywords, sizeof(definition->keywords),
                       "False None True and as assert async await break class continue def del elif "
                       "else except finally for from global if import in is lambda nonlocal not or pass "
                       "raise return try while with yield match case type");
    tedit_syntax_copy(definition->types, sizeof(definition->types),
                       "bool bytearray bytes complex dict float frozenset int list memoryview object "
                       "range set slice str tuple type");
    tedit_syntax_copy(definition->builtins, sizeof(definition->builtins),
                       "abs all any ascii bin breakpoint callable chr classmethod compile delattr dir "
                       "divmod enumerate eval exec filter format getattr globals hasattr hash help hex "
                       "id input isinstance issubclass iter len locals map max min next oct open ord "
                       "pow print property repr reversed round setattr sorted staticmethod sum super vars zip");
    tedit_syntax_copy(definition->line_comment, sizeof(definition->line_comment), "#");
    definition->flavor = TEDIT_SYNTAX_PYTHON; definition->valid = true;
}

void tedit_syntax_builtin_markdown(TeditSyntaxDefinition *definition) {
    if (definition == NULL) return;
    tedit_syntax_default(definition);
    tedit_syntax_copy(definition->id, sizeof(definition->id), "markdown");
    tedit_syntax_copy(definition->name, sizeof(definition->name), "Markdown");
    tedit_syntax_copy(definition->extensions, sizeof(definition->extensions),
                       "md,markdown");
    tedit_syntax_copy(definition->block_comment_start,
                       sizeof(definition->block_comment_start), "<!--");
    tedit_syntax_copy(definition->block_comment_end,
                       sizeof(definition->block_comment_end), "-->");
    definition->single_quote_strings = false;
    definition->double_quote_strings = false;
    definition->flavor = TEDIT_SYNTAX_MARKDOWN;
    definition->valid = true;
}

static bool tedit_syntax_extension_is(const char *path, const char *extension) {
    const char *dot = strrchr(path, '.');
    return dot != NULL && strcmp(dot + 1, extension) == 0;
}

static bool tedit_syntax_contains(const uint8_t *data, size_t length,
                                   const char *needle) {
    size_t needle_length = strlen(needle), offset;
    if (needle_length == 0U) return true;
    if (data == NULL || needle_length > length) return false;
    for (offset = 0U; offset <= length - needle_length; offset++) {
        if (memcmp(data + offset, needle, needle_length) == 0) return true;
    }
    return false;
}

static bool tedit_syntax_list_has_text(const char *list, const char *wanted) {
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

bool tedit_syntax_definition_matches(const TeditSyntaxDefinition *definition,
                                      const char *path, const uint8_t *first_line,
                                      size_t first_line_length) {
    const char *base = path, *slash, *dot;
    if (definition == NULL || !definition->valid) return false;
    if (path != NULL && path[0] != '\0') {
        slash = strrchr(path, '/');
        if (slash != NULL) base = slash + 1;
        if (tedit_syntax_list_has_text(definition->filenames, base)) return true;
        dot = strrchr(base, '.');
        if (dot != NULL && dot[1] != '\0' &&
            tedit_syntax_list_has_text(definition->extensions, dot + 1)) return true;
    }
    return definition->shebang[0] != '\0' && first_line != NULL &&
           first_line_length >= 2U && first_line[0] == (uint8_t)'#' &&
           first_line[1] == (uint8_t)'!' &&
           tedit_syntax_contains(first_line, first_line_length, definition->shebang);
}

bool tedit_syntax_detect(const char *path, const uint8_t *first_line, size_t first_line_length,
                          TeditSyntaxDefinition *definition) {
    if (definition == NULL) return false;
    if (path != NULL && (tedit_syntax_extension_is(path, "cpp") ||
        tedit_syntax_extension_is(path, "cc") || tedit_syntax_extension_is(path, "cxx") ||
        tedit_syntax_extension_is(path, "hpp") || tedit_syntax_extension_is(path, "hh") ||
        tedit_syntax_extension_is(path, "hxx") || tedit_syntax_extension_is(path, "ipp"))) {
        tedit_syntax_builtin_cpp(definition); return true;
    }
    if (path != NULL && (tedit_syntax_extension_is(path, "c") ||
        tedit_syntax_extension_is(path, "h"))) {
        tedit_syntax_builtin_c(definition); return true;
    }
    if (path != NULL && (tedit_syntax_extension_is(path, "py") ||
        tedit_syntax_extension_is(path, "pyw") || tedit_syntax_extension_is(path, "pyi"))) {
        tedit_syntax_builtin_python(definition); return true;
    }
    if (path != NULL && (tedit_syntax_extension_is(path, "md") ||
        tedit_syntax_extension_is(path, "markdown"))) {
        tedit_syntax_builtin_markdown(definition); return true;
    }
    if (first_line != NULL && first_line_length >= 2U &&
        first_line[0] == (uint8_t)'#' && first_line[1] == (uint8_t)'!' &&
        tedit_syntax_contains(first_line, first_line_length, "python")) {
        tedit_syntax_builtin_python(definition); return true;
    }
    memset(definition, 0, sizeof(*definition)); return false;
}

static void tedit_syntax_trim(char **text) {
    char *start = *text, *end;
    while (*start == ' ' || *start == '\t') start++;
    end = start + strlen(start);
    while (end > start && (end[-1] == ' ' || end[-1] == '\t' ||
                           end[-1] == '\r' || end[-1] == '\n')) end--;
    *end = '\0'; *text = start;
}

static bool tedit_syntax_parse_bool(const char *text, bool *value) {
    if (strcmp(text, "true") == 0 || strcmp(text, "yes") == 0 || strcmp(text, "1") == 0) {
        *value = true; return true;
    }
    if (strcmp(text, "false") == 0 || strcmp(text, "no") == 0 || strcmp(text, "0") == 0) {
        *value = false; return true;
    }
    return false;
}

static bool tedit_syntax_assign(TeditSyntaxDefinition *definition, const char *key,
                                 const char *value) {
    if (strcmp(key, "id") == 0) return tedit_syntax_copy_checked(
        definition->id, sizeof(definition->id), value);
    else if (strcmp(key, "name") == 0) return tedit_syntax_copy_checked(
        definition->name, sizeof(definition->name), value);
    else if (strcmp(key, "extensions") == 0) return tedit_syntax_copy_checked(
        definition->extensions, sizeof(definition->extensions), value);
    else if (strcmp(key, "filenames") == 0) return tedit_syntax_copy_checked(
        definition->filenames, sizeof(definition->filenames), value);
    else if (strcmp(key, "shebang") == 0) return tedit_syntax_copy_checked(
        definition->shebang, sizeof(definition->shebang), value);
    else if (strcmp(key, "keywords") == 0) return tedit_syntax_copy_checked(
        definition->keywords, sizeof(definition->keywords), value);
    else if (strcmp(key, "types") == 0) return tedit_syntax_copy_checked(
        definition->types, sizeof(definition->types), value);
    else if (strcmp(key, "builtins") == 0) return tedit_syntax_copy_checked(
        definition->builtins, sizeof(definition->builtins), value);
    else if (strcmp(key, "line_comment") == 0) return tedit_syntax_copy_checked(
        definition->line_comment, sizeof(definition->line_comment), value);
    else if (strcmp(key, "block_comment_start") == 0) return tedit_syntax_copy_checked(
        definition->block_comment_start, sizeof(definition->block_comment_start), value);
    else if (strcmp(key, "block_comment_end") == 0) return tedit_syntax_copy_checked(
        definition->block_comment_end, sizeof(definition->block_comment_end), value);
    else if (strcmp(key, "case_sensitive") == 0) return tedit_syntax_parse_bool(value, &definition->case_sensitive);
    else if (strcmp(key, "single_quote_strings") == 0) return tedit_syntax_parse_bool(value, &definition->single_quote_strings);
    else if (strcmp(key, "double_quote_strings") == 0) return tedit_syntax_parse_bool(value, &definition->double_quote_strings);
    else return false;
}

static bool tedit_syntax_id_valid(const char *id) {
    size_t index;
    if (id[0] == '\0') return false;
    for (index = 0U; id[index] != '\0'; index++) {
        unsigned char byte = (unsigned char)id[index];
        if (isalnum((int)byte) == 0 && byte != (unsigned char)'_' &&
            byte != (unsigned char)'-' && byte != (unsigned char)'+') return false;
    }
    return true;
}

static size_t tedit_syntax_rule_count(const char *list) {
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

bool tedit_syntax_definition_parse(const uint8_t *data, size_t length,
                                    TeditSyntaxDefinition *definition,
                                    char *error, size_t error_capacity) {
    char *buffer, *line, *save = NULL;
    bool section = false, ok = true;
    if (definition == NULL || (data == NULL && length != 0U) ||
        length > TEDIT_SYNTAX_MAX_FILE_BYTES) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Syntax definition exceeds its bounded input limit.");
        }
        return false;
    }
    if ((length > 0U && memchr(data, '\0', length) != NULL) ||
        !tedit_utf8_validate(data, length)) {
        if (error != NULL && error_capacity > 0U) {
            (void)snprintf(error, error_capacity,
                           "Syntax definition must be valid UTF-8 without NUL bytes.");
        }
        return false;
    }
    buffer = malloc(length + 1U);
    if (buffer == NULL) return false;
    if (length > 0U) memcpy(buffer, data, length);
    buffer[length] = '\0'; tedit_syntax_default(definition);
    line = strtok_r(buffer, "\n", &save);
    while (line != NULL) {
        char *trimmed = line, *equals;
        tedit_syntax_trim(&trimmed);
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
            tedit_syntax_trim(&key); tedit_syntax_trim(&value);
            if (!tedit_syntax_assign(definition, key, value)) { ok = false; break; }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(buffer);
    definition->valid = ok && tedit_syntax_id_valid(definition->id) &&
                        definition->name[0] != '\0' &&
                        ((definition->block_comment_start[0] == '\0') ==
                         (definition->block_comment_end[0] == '\0')) &&
                        tedit_syntax_rule_count(definition->keywords) <= 1024U &&
                        tedit_syntax_rule_count(definition->types) <= 1024U &&
                        tedit_syntax_rule_count(definition->builtins) <= 1024U;
    if (!definition->valid && error != NULL && error_capacity > 0U) {
        (void)snprintf(error, error_capacity, "Invalid or unsupported syntax definition field.");
    }
    return definition->valid;
}

bool tedit_syntax_definition_load(const char *path, TeditSyntaxDefinition *definition,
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
        (uintmax_t)status.st_size > TEDIT_SYNTAX_MAX_FILE_BYTES) {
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
    parsed = tedit_syntax_definition_parse(
        buffer, offset, definition, error, error_capacity);
    free(buffer);
    return parsed;
}

static bool tedit_syntax_word_equal(const uint8_t *word, size_t word_length,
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

static bool tedit_syntax_in_list(const uint8_t *word, size_t word_length,
                                  const char *list, bool case_sensitive) {
    const char *position = list;
    while (*position != '\0') {
        const char *start;
        size_t length;
        while (*position == ' ' || *position == '\t' || *position == ',') position++;
        start = position;
        while (*position != '\0' && *position != ' ' && *position != '\t' && *position != ',') position++;
        length = (size_t)(position - start);
        if (length > 0U && tedit_syntax_word_equal(word, word_length, start, length, case_sensitive)) return true;
    }
    return false;
}

static void tedit_syntax_span(TeditSyntaxSpan *spans, size_t capacity, size_t *count,
                               size_t start, size_t length, TeditSyntaxStyle style) {
    if (length == 0U || *count >= capacity) return;
    if (*count > 0U && spans[*count - 1U].style == style &&
        spans[*count - 1U].start + spans[*count - 1U].length == start) {
        spans[*count - 1U].length += length; return;
    }
    spans[*count] = (TeditSyntaxSpan){ .start = start, .length = length, .style = style };
    (*count)++;
}

static bool tedit_syntax_starts(const uint8_t *line, size_t length, size_t offset,
                                 const char *delimiter) {
    size_t delimiter_length = strlen(delimiter);
    return delimiter_length > 0U && delimiter_length <= length - offset &&
           memcmp(line + offset, delimiter, delimiter_length) == 0;
}

static bool tedit_syntax_markdown_space(uint8_t byte) {
    return byte == (uint8_t)' ' || byte == (uint8_t)'\t';
}

static size_t tedit_syntax_markdown_indent(const uint8_t *line, size_t length) {
    size_t offset = 0U;
    while (offset < length && offset < 3U && line[offset] == (uint8_t)' ') offset++;
    return offset;
}

static size_t tedit_syntax_markdown_run(const uint8_t *line, size_t length,
                                         size_t offset, uint8_t byte) {
    size_t start = offset;
    while (offset < length && line[offset] == byte) offset++;
    return offset - start;
}

static bool tedit_syntax_markdown_only_space(const uint8_t *line, size_t length,
                                              size_t offset) {
    while (offset < length) {
        if (!tedit_syntax_markdown_space(line[offset])) return false;
        offset++;
    }
    return true;
}

static bool tedit_syntax_markdown_fence(const uint8_t *line, size_t length,
                                         size_t *start, uint8_t *character,
                                         size_t *run_length) {
    size_t offset = tedit_syntax_markdown_indent(line, length), run;
    uint8_t byte;
    if (offset >= length) return false;
    byte = line[offset];
    if (byte != (uint8_t)'`' && byte != (uint8_t)'~') return false;
    run = tedit_syntax_markdown_run(line, length, offset, byte);
    if (run < 3U) return false;
    *start = offset;
    *character = byte;
    *run_length = run;
    return true;
}

static bool tedit_syntax_markdown_thematic(const uint8_t *line, size_t length,
                                            size_t offset) {
    uint8_t marker;
    size_t count = 0U;
    if (offset >= length) return false;
    marker = line[offset];
    if (marker != (uint8_t)'*' && marker != (uint8_t)'-' &&
        marker != (uint8_t)'_') return false;
    while (offset < length) {
        if (line[offset] == marker) {
            count++;
        } else if (!tedit_syntax_markdown_space(line[offset])) {
            return false;
        }
        offset++;
    }
    return count >= 3U;
}

static size_t tedit_syntax_markdown_closing_bracket(const uint8_t *line,
                                                     size_t length,
                                                     size_t opening,
                                                     size_t *scan_budget) {
    size_t offset = opening + 1U, depth = 1U;
    while (offset < length && *scan_budget > 0U) {
        if (line[offset] == (uint8_t)'\\' && offset + 1U < length) {
            *scan_budget = *scan_budget > 1U ? *scan_budget - 2U : 0U;
            offset += 2U;
            continue;
        }
        (*scan_budget)--;
        if (line[offset] == (uint8_t)'[') {
            depth++;
        } else if (line[offset] == (uint8_t)']') {
            depth--;
            if (depth == 0U) return offset;
        }
        offset++;
    }
    return SIZE_MAX;
}

static size_t tedit_syntax_markdown_link_end(const uint8_t *line, size_t length,
                                              size_t opening,
                                              size_t *scan_budget) {
    size_t offset = opening + 1U, depth = 1U;
    while (offset < length && *scan_budget > 0U) {
        if (line[offset] == (uint8_t)'\\' && offset + 1U < length) {
            *scan_budget = *scan_budget > 1U ? *scan_budget - 2U : 0U;
            offset += 2U;
            continue;
        }
        (*scan_budget)--;
        if (line[offset] == (uint8_t)'(') {
            depth++;
        } else if (line[offset] == (uint8_t)')') {
            depth--;
            if (depth == 0U) return offset + 1U;
        }
        offset++;
    }
    return SIZE_MAX;
}

static bool tedit_syntax_markdown_entity(const uint8_t *line, size_t length,
                                          size_t offset, size_t *end) {
    size_t cursor = offset + 1U;
    if (cursor >= length) return false;
    if (line[cursor] == (uint8_t)'#') cursor++;
    if (cursor < length && (line[cursor] == (uint8_t)'x' ||
                            line[cursor] == (uint8_t)'X')) cursor++;
    if (cursor >= length || isalnum((int)line[cursor]) == 0) return false;
    while (cursor < length && cursor - offset <= 32U &&
           isalnum((int)line[cursor]) != 0) cursor++;
    if (cursor < length && line[cursor] == (uint8_t)';') {
        *end = cursor + 1U;
        return true;
    }
    return false;
}

static size_t tedit_syntax_markdown_emphasis_end(const uint8_t *line,
                                                  size_t length,
                                                  size_t opening,
                                                  uint8_t delimiter,
                                                  size_t delimiter_length,
                                                  size_t *scan_budget) {
    size_t offset = opening + delimiter_length;
    while (offset < length && *scan_budget > 0U) {
        size_t run;
        if (line[offset] == (uint8_t)'\\' && offset + 1U < length) {
            *scan_budget = *scan_budget > 1U ? *scan_budget - 2U : 0U;
            offset += 2U;
            continue;
        }
        if (line[offset] != delimiter) {
            (*scan_budget)--;
            offset++;
            continue;
        }
        run = tedit_syntax_markdown_run(line, length, offset, delimiter);
        *scan_budget = run < *scan_budget ? *scan_budget - run : 0U;
        if (run >= delimiter_length && offset > opening + delimiter_length &&
            !tedit_syntax_markdown_space(line[offset - 1U])) {
            return offset + delimiter_length;
        }
        offset += run;
    }
    return SIZE_MAX;
}

static void tedit_syntax_markdown_inline(
    const uint8_t *line, size_t length, size_t offset,
    TeditSyntaxState *state, TeditSyntaxSpan *spans, size_t span_capacity,
    size_t *count, TeditSyntaxStyle plain_style) {
    size_t scan_budget = length > SIZE_MAX / 4U ? SIZE_MAX : length * 4U;
    size_t angle_unclosed_until = 0U;
    while (offset < length) {
        size_t start = offset, end;
        uint8_t byte = line[offset];
        if (state->in_block_comment) {
            while (offset < length &&
                   !tedit_syntax_starts(line, length, offset, "-->")) offset++;
            if (offset < length) {
                offset += 3U;
                state->in_block_comment = false;
            }
            tedit_syntax_span(spans, span_capacity, count, start, offset - start,
                               TEDIT_SYNTAX_COMMENT);
            continue;
        }
        if (tedit_syntax_starts(line, length, offset, "<!--")) {
            offset += 4U;
            while (offset < length &&
                   !tedit_syntax_starts(line, length, offset, "-->")) offset++;
            if (offset < length) {
                offset += 3U;
            } else {
                state->in_block_comment = true;
            }
            tedit_syntax_span(spans, span_capacity, count, start, offset - start,
                               TEDIT_SYNTAX_COMMENT);
            continue;
        }
        if (byte == (uint8_t)'\\' && offset + 1U < length) {
            offset += 2U;
            if (plain_style != TEDIT_SYNTAX_NORMAL) {
                tedit_syntax_span(spans, span_capacity, count, start, 2U,
                                   plain_style);
            }
            continue;
        }
        if (byte == (uint8_t)'`') {
            size_t delimiter_length = tedit_syntax_markdown_run(
                line, length, offset, byte);
            size_t cursor = offset + delimiter_length;
            end = SIZE_MAX;
            while (cursor < length && scan_budget > 0U) {
                size_t run;
                if (line[cursor] != byte) {
                    scan_budget--;
                    cursor++;
                    continue;
                }
                run = tedit_syntax_markdown_run(line, length, cursor, byte);
                scan_budget = run < scan_budget ? scan_budget - run : 0U;
                if (run == delimiter_length) {
                    end = cursor + run;
                    break;
                }
                cursor += run;
            }
            if (end != SIZE_MAX) {
                tedit_syntax_span(spans, span_capacity, count, offset,
                                   end - offset, TEDIT_SYNTAX_STRING);
                offset = end;
            } else {
                offset += delimiter_length;
                if (plain_style != TEDIT_SYNTAX_NORMAL) {
                    tedit_syntax_span(spans, span_capacity, count, start,
                                       delimiter_length, plain_style);
                }
            }
            continue;
        }
        if (byte == (uint8_t)'[' && offset + 2U < length &&
            (line[offset + 1U] == (uint8_t)' ' ||
             line[offset + 1U] == (uint8_t)'x' ||
             line[offset + 1U] == (uint8_t)'X') &&
            line[offset + 2U] == (uint8_t)']') {
            tedit_syntax_span(spans, span_capacity, count, offset, 3U,
                               TEDIT_SYNTAX_BUILTIN);
            offset += 3U;
            continue;
        }
        if (byte == (uint8_t)'[' ||
            (byte == (uint8_t)'!' && offset + 1U < length &&
             line[offset + 1U] == (uint8_t)'[')) {
            size_t opening = byte == (uint8_t)'!' ? offset + 1U : offset;
            size_t closing = tedit_syntax_markdown_closing_bracket(
                line, length, opening, &scan_budget);
            if (closing != SIZE_MAX && closing + 1U < length &&
                line[closing + 1U] == (uint8_t)'(') {
                end = tedit_syntax_markdown_link_end(
                    line, length, closing + 1U, &scan_budget);
                if (end != SIZE_MAX) {
                    tedit_syntax_span(spans, span_capacity, count, offset,
                                       closing + 1U - offset,
                                       TEDIT_SYNTAX_BUILTIN);
                    tedit_syntax_span(spans, span_capacity, count,
                                       closing + 1U, end - closing - 1U,
                                       TEDIT_SYNTAX_STRING);
                    offset = end;
                    continue;
                }
            } else if (closing != SIZE_MAX && closing + 1U < length &&
                       line[closing + 1U] == (uint8_t)'[') {
                end = tedit_syntax_markdown_closing_bracket(
                    line, length, closing + 1U, &scan_budget);
                if (end != SIZE_MAX) {
                    tedit_syntax_span(spans, span_capacity, count, offset,
                                       closing + 1U - offset,
                                       TEDIT_SYNTAX_BUILTIN);
                    tedit_syntax_span(spans, span_capacity, count,
                                       closing + 1U, end - closing,
                                       TEDIT_SYNTAX_STRING);
                    offset = end + 1U;
                    continue;
                }
            }
        }
        if (byte == (uint8_t)'*' || byte == (uint8_t)'_' ||
            byte == (uint8_t)'~') {
            size_t delimiter_length = tedit_syntax_markdown_run(
                line, length, offset, byte);
            bool inside_word = byte == (uint8_t)'_' && offset > 0U &&
                               offset + delimiter_length < length &&
                               isalnum((int)line[offset - 1U]) != 0 &&
                               isalnum((int)line[offset + delimiter_length]) != 0;
            if (byte == (uint8_t)'~' && delimiter_length < 2U) {
                delimiter_length = 0U;
            }
            if (delimiter_length > 0U && !inside_word &&
                offset + delimiter_length < length &&
                !tedit_syntax_markdown_space(
                    line[offset + delimiter_length])) {
                end = tedit_syntax_markdown_emphasis_end(
                    line, length, offset, byte, delimiter_length,
                    &scan_budget);
                if (end != SIZE_MAX) {
                    TeditSyntaxStyle style = byte == (uint8_t)'~' ?
                        TEDIT_SYNTAX_COMMENT : delimiter_length > 1U ?
                        TEDIT_SYNTAX_KEYWORD : TEDIT_SYNTAX_TYPE;
                    tedit_syntax_span(spans, span_capacity, count, offset,
                                       end - offset, style);
                    offset = end;
                    continue;
                }
            }
        }
        if (byte == (uint8_t)'&' &&
            tedit_syntax_markdown_entity(line, length, offset, &end)) {
            tedit_syntax_span(spans, span_capacity, count, offset,
                               end - offset, TEDIT_SYNTAX_BUILTIN);
            offset = end;
            continue;
        }
        /*
         * A failed scan for '>' stops at the same terminator for every later
         * '<' before it, so remember that point and keep the scan linear.
         */
        if (byte == (uint8_t)'<' && offset >= angle_unclosed_until) {
            end = offset + 1U;
            while (end < length && line[end] != (uint8_t)'>' &&
                   line[end] != (uint8_t)'\r' && line[end] != (uint8_t)'\n') end++;
            if (end < length && line[end] == (uint8_t)'>') {
                end++;
                tedit_syntax_span(spans, span_capacity, count, offset,
                                   end - offset, TEDIT_SYNTAX_BUILTIN);
                offset = end;
                continue;
            }
            angle_unclosed_until = end;
        }
        offset++;
        if (plain_style != TEDIT_SYNTAX_NORMAL) {
            tedit_syntax_span(spans, span_capacity, count, start, 1U,
                               plain_style);
        }
    }
}

static size_t tedit_syntax_markdown_tokenize(
    const uint8_t *line, size_t length, TeditSyntaxState *state,
    TeditSyntaxSpan *spans, size_t span_capacity) {
    size_t count = 0U, offset, fence_start, fence_length;
    size_t scan_budget = length > SIZE_MAX / 4U ? SIZE_MAX : length * 4U;
    uint8_t fence_character;
    if (state->in_block_comment) {
        tedit_syntax_markdown_inline(
            line, length, 0U, state, spans, span_capacity, &count,
            TEDIT_SYNTAX_NORMAL);
        return count;
    }
    if (tedit_syntax_markdown_fence(
            line, length, &fence_start, &fence_character, &fence_length)) {
        if (state->in_markdown_fence) {
            if (fence_character == state->markdown_fence_char &&
                fence_length >= (size_t)state->markdown_fence_length &&
                tedit_syntax_markdown_only_space(
                    line, length, fence_start + fence_length)) {
                state->in_markdown_fence = false;
                state->markdown_fence_char = 0U;
                state->markdown_fence_length = 0U;
                tedit_syntax_span(spans, span_capacity, &count, fence_start,
                                   length - fence_start,
                                   TEDIT_SYNTAX_PREPROCESSOR);
            } else {
                tedit_syntax_span(spans, span_capacity, &count, 0U, length,
                                   TEDIT_SYNTAX_STRING);
            }
            return count;
        }
        state->in_markdown_fence = true;
        state->markdown_fence_char = fence_character;
        state->markdown_fence_length = fence_length > UINT32_MAX ?
                                       UINT32_MAX : (uint32_t)fence_length;
        tedit_syntax_span(spans, span_capacity, &count, fence_start,
                           length - fence_start, TEDIT_SYNTAX_PREPROCESSOR);
        return count;
    }
    if (state->in_markdown_fence) {
        tedit_syntax_span(spans, span_capacity, &count, 0U, length,
                           TEDIT_SYNTAX_STRING);
        return count;
    }
    offset = tedit_syntax_markdown_indent(line, length);
    while (offset < length && line[offset] == (uint8_t)'>') {
        tedit_syntax_span(spans, span_capacity, &count, offset, 1U,
                           TEDIT_SYNTAX_OPERATOR);
        offset++;
        if (offset < length && tedit_syntax_markdown_space(line[offset])) offset++;
    }
    if (offset < length && line[offset] == (uint8_t)'#') {
        size_t marker_length = tedit_syntax_markdown_run(
            line, length, offset, (uint8_t)'#');
        if (marker_length <= 6U &&
            (offset + marker_length == length ||
             tedit_syntax_markdown_space(line[offset + marker_length]))) {
            tedit_syntax_span(spans, span_capacity, &count, offset,
                               marker_length, TEDIT_SYNTAX_PREPROCESSOR);
            tedit_syntax_markdown_inline(
                line, length, offset + marker_length, state, spans,
                span_capacity, &count, TEDIT_SYNTAX_TYPE);
            return count;
        }
    }
    if (tedit_syntax_markdown_thematic(line, length, offset)) {
        tedit_syntax_span(spans, span_capacity, &count, offset,
                           length - offset, TEDIT_SYNTAX_KEYWORD);
        return count;
    }
    if (offset < length && (line[offset] == (uint8_t)'=' ||
                            line[offset] == (uint8_t)'-')) {
        size_t marker_length = tedit_syntax_markdown_run(
            line, length, offset, line[offset]);
        if (tedit_syntax_markdown_only_space(
                line, length, offset + marker_length)) {
            tedit_syntax_span(spans, span_capacity, &count, offset,
                               marker_length, TEDIT_SYNTAX_KEYWORD);
            return count;
        }
    }
    if (offset < length && line[offset] == (uint8_t)'[') {
        size_t closing = tedit_syntax_markdown_closing_bracket(
            line, length, offset, &scan_budget);
        if (closing != SIZE_MAX && closing + 1U < length &&
            line[closing + 1U] == (uint8_t)':') {
            size_t destination = closing + 2U;
            while (destination < length &&
                   tedit_syntax_markdown_space(line[destination])) destination++;
            tedit_syntax_span(spans, span_capacity, &count, offset,
                               closing + 1U - offset,
                               TEDIT_SYNTAX_BUILTIN);
            tedit_syntax_span(spans, span_capacity, &count, closing + 1U,
                               1U, TEDIT_SYNTAX_OPERATOR);
            tedit_syntax_span(spans, span_capacity, &count, destination,
                               length - destination, TEDIT_SYNTAX_STRING);
            return count;
        }
    }
    if (offset < length && (line[offset] == (uint8_t)'-' ||
                            line[offset] == (uint8_t)'+' ||
                            line[offset] == (uint8_t)'*') &&
        offset + 1U < length &&
        tedit_syntax_markdown_space(line[offset + 1U])) {
        tedit_syntax_span(spans, span_capacity, &count, offset, 1U,
                           TEDIT_SYNTAX_OPERATOR);
        offset++;
    } else if (offset < length && isdigit((int)line[offset]) != 0) {
        size_t marker_end = offset;
        while (marker_end < length && marker_end - offset < 9U &&
               isdigit((int)line[marker_end]) != 0) marker_end++;
        if (marker_end < length &&
            (line[marker_end] == (uint8_t)'.' ||
             line[marker_end] == (uint8_t)')') &&
            marker_end + 1U < length &&
            tedit_syntax_markdown_space(line[marker_end + 1U])) {
            marker_end++;
            tedit_syntax_span(spans, span_capacity, &count, offset,
                               marker_end - offset, TEDIT_SYNTAX_NUMBER);
            offset = marker_end;
        }
    }
    tedit_syntax_markdown_inline(
        line, length, offset, state, spans, span_capacity, &count,
        TEDIT_SYNTAX_NORMAL);
    return count;
}

size_t tedit_syntax_tokenize(const TeditSyntaxDefinition *definition,
                              const uint8_t *line, size_t length,
                              TeditSyntaxState *state,
                              TeditSyntaxSpan *spans, size_t span_capacity) {
    size_t offset = 0U, count = 0U;
    TeditSyntaxState local = { 0 };
    if (definition == NULL || !definition->valid || line == NULL || spans == NULL) return 0U;
    if (state == NULL) state = &local;
    if (definition->flavor == TEDIT_SYNTAX_MARKDOWN) {
        return tedit_syntax_markdown_tokenize(
            line, length, state, spans, span_capacity);
    }
    while (offset < length) {
        size_t start = offset;
        uint8_t byte = line[offset];
        if (state->in_block_comment) {
            while (offset < length &&
                   !tedit_syntax_starts(line, length, offset, definition->block_comment_end)) offset++;
            if (offset < length) {
                offset += strlen(definition->block_comment_end); state->in_block_comment = false;
            }
            tedit_syntax_span(spans, span_capacity, &count, start, offset - start, TEDIT_SYNTAX_COMMENT);
            continue;
        }
        if (state->in_triple_string) {
            while (offset + 2U < length &&
                   !(line[offset] == state->triple_quote &&
                     line[offset + 1U] == state->triple_quote &&
                     line[offset + 2U] == state->triple_quote)) offset++;
            if (offset + 2U < length) { offset += 3U; state->in_triple_string = false; }
            else offset = length;
            tedit_syntax_span(spans, span_capacity, &count, start, offset - start, TEDIT_SYNTAX_STRING);
            continue;
        }
        if (tedit_syntax_starts(line, length, offset, definition->line_comment)) {
            tedit_syntax_span(spans, span_capacity, &count, offset, length - offset, TEDIT_SYNTAX_COMMENT);
            break;
        }
        if (tedit_syntax_starts(line, length, offset, definition->block_comment_start)) {
            offset += strlen(definition->block_comment_start);
            while (offset < length &&
                   !tedit_syntax_starts(line, length, offset,
                                         definition->block_comment_end)) offset++;
            if (offset < length) {
                offset += strlen(definition->block_comment_end);
            } else {
                state->in_block_comment = true;
            }
            tedit_syntax_span(spans, span_capacity, &count, start, offset - start,
                               TEDIT_SYNTAX_COMMENT);
            continue;
        }
        if (definition->flavor == TEDIT_SYNTAX_PYTHON && offset + 2U < length &&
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
            tedit_syntax_span(spans, span_capacity, &count, start, offset - start,
                               TEDIT_SYNTAX_STRING);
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
            tedit_syntax_span(spans, span_capacity, &count, start, offset - start, TEDIT_SYNTAX_STRING);
            continue;
        }
        if ((definition->flavor == TEDIT_SYNTAX_C || definition->flavor == TEDIT_SYNTAX_CPP) &&
            byte == (uint8_t)'#') {
            size_t prefix = 0U;
            while (prefix < offset && (line[prefix] == (uint8_t)' ' || line[prefix] == (uint8_t)'\t')) prefix++;
            if (prefix == offset) {
                tedit_syntax_span(spans, span_capacity, &count, offset, length - offset,
                                   TEDIT_SYNTAX_PREPROCESSOR);
                break;
            }
        }
        if ((byte >= (uint8_t)'0' && byte <= (uint8_t)'9') ||
            (byte == (uint8_t)'.' && offset + 1U < length &&
             line[offset + 1U] >= (uint8_t)'0' && line[offset + 1U] <= (uint8_t)'9')) {
            offset++;
            while (offset < length && (isalnum((int)line[offset]) != 0 ||
                   line[offset] == (uint8_t)'.' || line[offset] == (uint8_t)'_')) offset++;
            tedit_syntax_span(spans, span_capacity, &count, start, offset - start, TEDIT_SYNTAX_NUMBER);
            continue;
        }
        if (isalpha((int)byte) != 0 || byte == (uint8_t)'_' || byte >= 0x80U) {
            TeditSyntaxStyle style = TEDIT_SYNTAX_NORMAL;
            offset++;
            while (offset < length && (isalnum((int)line[offset]) != 0 ||
                   line[offset] == (uint8_t)'_' || line[offset] >= 0x80U)) offset++;
            if (tedit_syntax_in_list(line + start, offset - start, definition->keywords,
                                      definition->case_sensitive)) style = TEDIT_SYNTAX_KEYWORD;
            else if (tedit_syntax_in_list(line + start, offset - start, definition->types,
                                           definition->case_sensitive)) style = TEDIT_SYNTAX_TYPE;
            else if (tedit_syntax_in_list(line + start, offset - start, definition->builtins,
                                           definition->case_sensitive)) style = TEDIT_SYNTAX_BUILTIN;
            tedit_syntax_span(spans, span_capacity, &count, start, offset - start, style);
            continue;
        }
        offset++;
        tedit_syntax_span(spans, span_capacity, &count, start, 1U,
                           strchr("+-*/%=!<>|&^~?:.,;()[]{}", (int)byte) != NULL ?
                           TEDIT_SYNTAX_OPERATOR : TEDIT_SYNTAX_NORMAL);
    }
    return count;
}
