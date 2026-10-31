#ifndef TEDIT_LINT_H
#define TEDIT_LINT_H

#include "tedit/document.h"
#include "tedit/syntax.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

enum {
    TEDIT_LINT_MAX_DIAGNOSTICS = 1024,
    TEDIT_LINT_MESSAGE_CAPACITY = 256,
    TEDIT_LINT_TOOL_CAPACITY = 32,
    TEDIT_LINT_OUTPUT_MAX_BYTES = 1024U * 1024U,
    TEDIT_LINT_TIMEOUT_SECONDS = 10
};

typedef enum TeditLintSeverity {
    TEDIT_LINT_NOTE,
    TEDIT_LINT_WARNING,
    TEDIT_LINT_ERROR
} TeditLintSeverity;

typedef enum TeditLintState {
    TEDIT_LINT_IDLE,
    TEDIT_LINT_RUNNING,
    TEDIT_LINT_COMPLETE,
    TEDIT_LINT_FAILED,
    TEDIT_LINT_TIMED_OUT
} TeditLintState;

typedef struct TeditDiagnostic {
    size_t line;
    size_t column;
    TeditLintSeverity severity;
    char message[TEDIT_LINT_MESSAGE_CAPACITY];
} TeditDiagnostic;

typedef struct TeditLintJob {
    TeditLintState state;
    pid_t pid;
    int output_fd;
    uint8_t *output;
    size_t output_length;
    size_t output_capacity;
    char snapshot_path[4096];
    char tool[TEDIT_LINT_TOOL_CAPACITY];
    struct timespec deadline;
    TeditDiagnostic diagnostics[TEDIT_LINT_MAX_DIAGNOSTICS];
    size_t diagnostic_count;
    size_t selected_diagnostic;
    bool output_truncated;
} TeditLintJob;

void tedit_lint_init(TeditLintJob *job);
void tedit_lint_destroy(TeditLintJob *job);
void tedit_lint_invalidate(TeditLintJob *job);
bool tedit_lint_start(TeditLintJob *job, const TeditDocument *document,
                       TeditSyntaxFlavor flavor, char *error, size_t error_capacity);
bool tedit_lint_process(TeditLintJob *job, short revents);
void tedit_lint_select(TeditLintJob *job, int direction);

#endif
