#ifndef TEDIT_SYNTAX_H
#define TEDIT_SYNTAX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TEDIT_SYNTAX_ID_CAPACITY = 32,
    TEDIT_SYNTAX_NAME_CAPACITY = 64,
    TEDIT_SYNTAX_LIST_CAPACITY = 8192,
    TEDIT_SYNTAX_DELIMITER_CAPACITY = 16,
    TEDIT_SYNTAX_MAX_FILE_BYTES = 256U * 1024U,
    TEDIT_SYNTAX_MAX_SPANS = 1024
};

typedef enum TeditSyntaxStyle {
    TEDIT_SYNTAX_NORMAL,
    TEDIT_SYNTAX_KEYWORD,
    TEDIT_SYNTAX_TYPE,
    TEDIT_SYNTAX_BUILTIN,
    TEDIT_SYNTAX_STRING,
    TEDIT_SYNTAX_COMMENT,
    TEDIT_SYNTAX_NUMBER,
    TEDIT_SYNTAX_PREPROCESSOR,
    TEDIT_SYNTAX_OPERATOR,
    TEDIT_SYNTAX_ERROR
} TeditSyntaxStyle;

typedef enum TeditSyntaxFlavor {
    TEDIT_SYNTAX_GENERIC,
    TEDIT_SYNTAX_C,
    TEDIT_SYNTAX_CPP,
    TEDIT_SYNTAX_PYTHON,
    TEDIT_SYNTAX_MARKDOWN
} TeditSyntaxFlavor;

typedef struct TeditSyntaxSpan {
    size_t start;
    size_t length;
    TeditSyntaxStyle style;
} TeditSyntaxSpan;

typedef struct TeditSyntaxState {
    bool in_block_comment;
    bool in_triple_string;
    bool in_markdown_fence;
    uint8_t triple_quote;
    uint8_t markdown_fence_char;
    uint32_t markdown_fence_length;
    uint64_t plugin_state;
} TeditSyntaxState;

typedef struct TeditSyntaxDefinition {
    char id[TEDIT_SYNTAX_ID_CAPACITY];
    char name[TEDIT_SYNTAX_NAME_CAPACITY];
    char extensions[512];
    char filenames[512];
    char shebang[128];
    char keywords[TEDIT_SYNTAX_LIST_CAPACITY];
    char types[TEDIT_SYNTAX_LIST_CAPACITY];
    char builtins[TEDIT_SYNTAX_LIST_CAPACITY];
    char line_comment[TEDIT_SYNTAX_DELIMITER_CAPACITY];
    char block_comment_start[TEDIT_SYNTAX_DELIMITER_CAPACITY];
    char block_comment_end[TEDIT_SYNTAX_DELIMITER_CAPACITY];
    TeditSyntaxFlavor flavor;
    bool case_sensitive;
    bool single_quote_strings;
    bool double_quote_strings;
    bool valid;
} TeditSyntaxDefinition;

void tedit_syntax_builtin_c(TeditSyntaxDefinition *definition);
void tedit_syntax_builtin_cpp(TeditSyntaxDefinition *definition);
void tedit_syntax_builtin_python(TeditSyntaxDefinition *definition);
void tedit_syntax_builtin_markdown(TeditSyntaxDefinition *definition);
bool tedit_syntax_detect(const char *path, const uint8_t *first_line, size_t first_line_length,
                          TeditSyntaxDefinition *definition);
bool tedit_syntax_definition_matches(const TeditSyntaxDefinition *definition,
                                      const char *path, const uint8_t *first_line,
                                      size_t first_line_length);
bool tedit_syntax_definition_load(const char *path, TeditSyntaxDefinition *definition,
                                   char *error, size_t error_capacity);
bool tedit_syntax_definition_parse(const uint8_t *data, size_t length,
                                    TeditSyntaxDefinition *definition,
                                    char *error, size_t error_capacity);
size_t tedit_syntax_tokenize(const TeditSyntaxDefinition *definition,
                              const uint8_t *line, size_t length,
                              TeditSyntaxState *state,
                              TeditSyntaxSpan *spans, size_t span_capacity);

#endif
