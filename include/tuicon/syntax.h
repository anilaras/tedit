#ifndef TUICON_SYNTAX_H
#define TUICON_SYNTAX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TUICON_SYNTAX_ID_CAPACITY = 32,
    TUICON_SYNTAX_NAME_CAPACITY = 64,
    TUICON_SYNTAX_LIST_CAPACITY = 8192,
    TUICON_SYNTAX_DELIMITER_CAPACITY = 16,
    TUICON_SYNTAX_MAX_FILE_BYTES = 256U * 1024U,
    TUICON_SYNTAX_MAX_SPANS = 1024
};

typedef enum TuiconSyntaxStyle {
    TUICON_SYNTAX_NORMAL,
    TUICON_SYNTAX_KEYWORD,
    TUICON_SYNTAX_TYPE,
    TUICON_SYNTAX_BUILTIN,
    TUICON_SYNTAX_STRING,
    TUICON_SYNTAX_COMMENT,
    TUICON_SYNTAX_NUMBER,
    TUICON_SYNTAX_PREPROCESSOR,
    TUICON_SYNTAX_OPERATOR,
    TUICON_SYNTAX_ERROR
} TuiconSyntaxStyle;

typedef enum TuiconSyntaxFlavor {
    TUICON_SYNTAX_GENERIC,
    TUICON_SYNTAX_C,
    TUICON_SYNTAX_CPP,
    TUICON_SYNTAX_PYTHON,
    TUICON_SYNTAX_MARKDOWN
} TuiconSyntaxFlavor;

typedef struct TuiconSyntaxSpan {
    size_t start;
    size_t length;
    TuiconSyntaxStyle style;
} TuiconSyntaxSpan;

typedef struct TuiconSyntaxState {
    bool in_block_comment;
    bool in_triple_string;
    bool in_markdown_fence;
    uint8_t triple_quote;
    uint8_t markdown_fence_char;
    uint32_t markdown_fence_length;
    uint64_t plugin_state;
} TuiconSyntaxState;

typedef struct TuiconSyntaxDefinition {
    char id[TUICON_SYNTAX_ID_CAPACITY];
    char name[TUICON_SYNTAX_NAME_CAPACITY];
    char extensions[512];
    char filenames[512];
    char shebang[128];
    char keywords[TUICON_SYNTAX_LIST_CAPACITY];
    char types[TUICON_SYNTAX_LIST_CAPACITY];
    char builtins[TUICON_SYNTAX_LIST_CAPACITY];
    char line_comment[TUICON_SYNTAX_DELIMITER_CAPACITY];
    char block_comment_start[TUICON_SYNTAX_DELIMITER_CAPACITY];
    char block_comment_end[TUICON_SYNTAX_DELIMITER_CAPACITY];
    TuiconSyntaxFlavor flavor;
    bool case_sensitive;
    bool single_quote_strings;
    bool double_quote_strings;
    bool valid;
} TuiconSyntaxDefinition;

void tuicon_syntax_builtin_c(TuiconSyntaxDefinition *definition);
void tuicon_syntax_builtin_cpp(TuiconSyntaxDefinition *definition);
void tuicon_syntax_builtin_python(TuiconSyntaxDefinition *definition);
void tuicon_syntax_builtin_markdown(TuiconSyntaxDefinition *definition);
bool tuicon_syntax_detect(const char *path, const uint8_t *first_line, size_t first_line_length,
                          TuiconSyntaxDefinition *definition);
bool tuicon_syntax_definition_matches(const TuiconSyntaxDefinition *definition,
                                      const char *path, const uint8_t *first_line,
                                      size_t first_line_length);
bool tuicon_syntax_definition_load(const char *path, TuiconSyntaxDefinition *definition,
                                   char *error, size_t error_capacity);
bool tuicon_syntax_definition_parse(const uint8_t *data, size_t length,
                                    TuiconSyntaxDefinition *definition,
                                    char *error, size_t error_capacity);
size_t tuicon_syntax_tokenize(const TuiconSyntaxDefinition *definition,
                              const uint8_t *line, size_t length,
                              TuiconSyntaxState *state,
                              TuiconSyntaxSpan *spans, size_t span_capacity);

#endif
