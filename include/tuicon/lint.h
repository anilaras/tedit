#ifndef TUICON_LINT_H
#define TUICON_LINT_H

#include "tuicon/document.h"
#include "tuicon/syntax.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

enum {
    TUICON_LINT_MAX_DIAGNOSTICS = 1024,
    TUICON_LINT_MESSAGE_CAPACITY = 256,
    TUICON_LINT_TOOL_CAPACITY = 32,
    TUICON_LINT_OUTPUT_MAX_BYTES = 1024U * 1024U,
    TUICON_LINT_TIMEOUT_SECONDS = 10
};

typedef enum TuiconLintSeverity {
    TUICON_LINT_NOTE,
    TUICON_LINT_WARNING,
    TUICON_LINT_ERROR
} TuiconLintSeverity;

typedef enum TuiconLintState {
    TUICON_LINT_IDLE,
    TUICON_LINT_RUNNING,
    TUICON_LINT_COMPLETE,
    TUICON_LINT_FAILED,
    TUICON_LINT_TIMED_OUT
} TuiconLintState;

typedef struct TuiconDiagnostic {
    size_t line;
    size_t column;
    TuiconLintSeverity severity;
    char message[TUICON_LINT_MESSAGE_CAPACITY];
} TuiconDiagnostic;

typedef struct TuiconLintJob {
    TuiconLintState state;
    pid_t pid;
    int output_fd;
    uint8_t *output;
    size_t output_length;
    size_t output_capacity;
    char snapshot_path[4096];
    char tool[TUICON_LINT_TOOL_CAPACITY];
    struct timespec deadline;
    TuiconDiagnostic diagnostics[TUICON_LINT_MAX_DIAGNOSTICS];
    size_t diagnostic_count;
    size_t selected_diagnostic;
    bool output_truncated;
} TuiconLintJob;

void tuicon_lint_init(TuiconLintJob *job);
void tuicon_lint_destroy(TuiconLintJob *job);
void tuicon_lint_invalidate(TuiconLintJob *job);
bool tuicon_lint_start(TuiconLintJob *job, const TuiconDocument *document,
                       TuiconSyntaxFlavor flavor, char *error, size_t error_capacity);
bool tuicon_lint_process(TuiconLintJob *job, short revents);
void tuicon_lint_select(TuiconLintJob *job, int direction);

#endif
