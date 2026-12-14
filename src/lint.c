#include "tedit/lint.h"

#include <errno.h>
#include <fcntl.h>
#include "tedit/poll.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#include <unistd.h>

#ifndef _WIN32
static void tedit_lint_error(char *error, size_t capacity, const char *message) {
    if (error != NULL && capacity > 0U) {
        (void)snprintf(error, capacity, "%s", message);
    }
}

#endif

static void tedit_lint_add(TeditLintJob *job, size_t line, size_t column,
                            TeditLintSeverity severity, const char *message) {
    TeditDiagnostic *diagnostic;
    if (job->diagnostic_count >= TEDIT_LINT_MAX_DIAGNOSTICS) return;
    diagnostic = &job->diagnostics[job->diagnostic_count++];
    diagnostic->line = line; diagnostic->column = column;
    diagnostic->severity = severity;
    (void)snprintf(diagnostic->message, sizeof(diagnostic->message), "%s", message);
}

void tedit_lint_init(TeditLintJob *job) {
    if (job == NULL) return;
    memset(job, 0, sizeof(*job)); job->pid = -1; job->output_fd = -1;
}

static void tedit_lint_close_runtime(TeditLintJob *job, bool terminate) {
    if (job->output_fd >= 0) {
        (void)close(job->output_fd); job->output_fd = -1;
    }
#ifndef _WIN32
    if (job->pid > 0) {
        int status;
        if (terminate) (void)kill(job->pid, SIGKILL);
        while (waitpid(job->pid, &status, terminate ? 0 : WNOHANG) < 0 &&
               errno == EINTR) {
        }
        job->pid = -1;
    }
#else
    (void)terminate;
#endif
    if (job->snapshot_path[0] != '\0') {
        (void)unlink(job->snapshot_path); job->snapshot_path[0] = '\0';
    }
}

void tedit_lint_destroy(TeditLintJob *job) {
    if (job == NULL) return;
    tedit_lint_close_runtime(job, true);
    free(job->output);
    memset(job, 0, sizeof(*job)); job->pid = -1; job->output_fd = -1;
}

void tedit_lint_invalidate(TeditLintJob *job) {
    if (job == NULL) return;
    tedit_lint_close_runtime(job, true);
    job->state = TEDIT_LINT_IDLE;
    job->diagnostic_count = 0U;
    job->selected_diagnostic = 0U;
    job->output_length = 0U;
    job->output_truncated = false;
    job->tool[0] = '\0';
}

#ifndef _WIN32
static bool tedit_lint_write_document(int fd, const TeditDocument *document) {
    uint8_t buffer[8192];
    size_t offset = 0U;
    while (offset < document->length) {
        size_t wanted = document->length - offset, copied, written = 0U;
        if (wanted > sizeof(buffer)) wanted = sizeof(buffer);
        copied = tedit_document_copy(document, offset, buffer, wanted);
        if (copied != wanted) return false;
        while (written < copied) {
            ssize_t count = write(fd, buffer + written, copied - written);
            if (count > 0) written += (size_t)count;
            else if (count < 0 && errno == EINTR) continue;
            else return false;
        }
        offset += copied;
    }
    return true;
}

static bool tedit_lint_program_exists(const char *program) {
    const char *path = getenv("PATH"), *position;
    if (path == NULL || program == NULL || strchr(program, '/') != NULL) return false;
    position = path;
    while (true) {
        const char *end = strchr(position, ':');
        size_t directory_length = end != NULL ? (size_t)(end - position) : strlen(position);
        char candidate[4096];
        int result;
        if (directory_length == 0U) {
            result = snprintf(candidate, sizeof(candidate), "./%s", program);
        } else if (directory_length <= 4000U) {
            result = snprintf(candidate, sizeof(candidate), "%.*s/%s",
                              (int)directory_length, position, program);
        } else {
            result = -1;
        }
        if (result > 0 && (size_t)result < sizeof(candidate) &&
            access(candidate, X_OK) == 0) return true;
        if (end == NULL) break;
        position = end + 1;
    }
    return false;
}

static const char *tedit_lint_choose_tool(TeditSyntaxFlavor flavor) {
    static const char *const c_tools[] = { "clang", "cc", "gcc" };
    static const char *const cpp_tools[] = { "clang++", "c++", "g++" };
    static const char *const python_tools[] = { "ruff", "pyflakes" };
    const char *const *tools = NULL;
    size_t count = 0U, index;
    switch (flavor) {
    case TEDIT_SYNTAX_C: tools = c_tools; count = sizeof(c_tools) / sizeof(c_tools[0]); break;
    case TEDIT_SYNTAX_CPP: tools = cpp_tools; count = sizeof(cpp_tools) / sizeof(cpp_tools[0]); break;
    case TEDIT_SYNTAX_PYTHON:
        tools = python_tools; count = sizeof(python_tools) / sizeof(python_tools[0]); break;
    case TEDIT_SYNTAX_MARKDOWN:
    case TEDIT_SYNTAX_GENERIC: break;
    }
    for (index = 0U; index < count; index++) {
        if (tedit_lint_program_exists(tools[index])) return tools[index];
    }
    return NULL;
}

#endif

typedef enum TeditLintScanMode {
    TEDIT_LINT_SCAN_NORMAL,
    TEDIT_LINT_SCAN_BLOCK_COMMENT,
    TEDIT_LINT_SCAN_SINGLE_STRING,
    TEDIT_LINT_SCAN_DOUBLE_STRING,
    TEDIT_LINT_SCAN_TRIPLE_SINGLE,
    TEDIT_LINT_SCAN_TRIPLE_DOUBLE
} TeditLintScanMode;

typedef struct TeditLintDelimiter {
    uint8_t byte;
    size_t line;
    size_t column;
} TeditLintDelimiter;

static bool tedit_lint_byte(const TeditDocument *document, size_t offset,
                             uint8_t *byte) {
    return offset < document->length &&
           tedit_document_byte_at(document, offset, byte);
}

static bool tedit_lint_pair(uint8_t open, uint8_t close) {
    return (open == (uint8_t)'(' && close == (uint8_t)')') ||
           (open == (uint8_t)'[' && close == (uint8_t)']') ||
           (open == (uint8_t)'{' && close == (uint8_t)'}');
}

static void tedit_lint_builtin(TeditLintJob *job, const TeditDocument *document,
                                TeditSyntaxFlavor flavor) {
    enum { TEDIT_LINT_DELIMITER_LIMIT = 4096, TEDIT_LINT_INDENT_LIMIT = 256 };
    TeditLintDelimiter delimiters[TEDIT_LINT_DELIMITER_LIMIT];
    size_t indentation[TEDIT_LINT_INDENT_LIMIT] = { 0U };
    size_t delimiter_count = 0U, indentation_count = 1U;
    size_t line_count = tedit_document_line_count(document), line;
    size_t construct_line = 1U, construct_column = 1U;
    TeditLintScanMode mode = TEDIT_LINT_SCAN_NORMAL;
    bool previous_python_colon = false, delimiter_overflow_reported = false;
    /* Markdown punctuation and intentional trailing spaces carry semantics. */
    if (flavor == TEDIT_SYNTAX_MARKDOWN) return;
    for (line = 0U; line < line_count; line++) {
        size_t start = tedit_document_line_start(document, line);
        size_t end = tedit_document_line_end(document, line), offset = start;
        size_t indent_width = 0U;
        bool leading_space = false, leading_tab = false;
        bool continuation = delimiter_count > 0U ||
                            mode == TEDIT_LINT_SCAN_TRIPLE_SINGLE ||
                            mode == TEDIT_LINT_SCAN_TRIPLE_DOUBLE;
        bool saw_code = false;
        uint8_t byte = 0U, next = 0U, third = 0U, last = 0U;
        uint8_t last_code = 0U, trailing = 0U;
        while (offset < end && tedit_lint_byte(document, offset, &byte) &&
               (byte == (uint8_t)' ' || byte == (uint8_t)'\t')) {
            if (byte == (uint8_t)' ') {
                leading_space = true; indent_width++;
            } else {
                leading_tab = true;
                indent_width += 8U - indent_width % 8U;
            }
            offset++;
        }
        offset = start;
        while (offset < end && tedit_lint_byte(document, offset, &byte)) {
            bool have_next = tedit_lint_byte(document, offset + 1U, &next);
            bool have_third = tedit_lint_byte(document, offset + 2U, &third);
            last = byte;
            if (mode == TEDIT_LINT_SCAN_BLOCK_COMMENT) {
                if (byte == (uint8_t)'*' && have_next &&
                    next == (uint8_t)'/') {
                    mode = TEDIT_LINT_SCAN_NORMAL; offset += 2U;
                } else {
                    offset++;
                }
                continue;
            }
            if (mode == TEDIT_LINT_SCAN_TRIPLE_SINGLE ||
                mode == TEDIT_LINT_SCAN_TRIPLE_DOUBLE) {
                uint8_t quote = mode == TEDIT_LINT_SCAN_TRIPLE_SINGLE ?
                                (uint8_t)'\'' : (uint8_t)'"';
                if (byte == quote && have_next && have_third &&
                    next == quote && third == quote) {
                    mode = TEDIT_LINT_SCAN_NORMAL; offset += 3U;
                } else {
                    offset++;
                }
                continue;
            }
            if (mode == TEDIT_LINT_SCAN_SINGLE_STRING ||
                mode == TEDIT_LINT_SCAN_DOUBLE_STRING) {
                uint8_t quote = mode == TEDIT_LINT_SCAN_SINGLE_STRING ?
                                (uint8_t)'\'' : (uint8_t)'"';
                if (byte == (uint8_t)'\\') {
                    offset += have_next ? 2U : 1U;
                } else if (byte == quote) {
                    mode = TEDIT_LINT_SCAN_NORMAL; offset++;
                } else {
                    offset++;
                }
                continue;
            }
            if ((flavor == TEDIT_SYNTAX_C || flavor == TEDIT_SYNTAX_CPP) &&
                byte == (uint8_t)'/' && have_next && next == (uint8_t)'/') {
                break;
            }
            if ((flavor == TEDIT_SYNTAX_C || flavor == TEDIT_SYNTAX_CPP) &&
                byte == (uint8_t)'/' && have_next && next == (uint8_t)'*') {
                mode = TEDIT_LINT_SCAN_BLOCK_COMMENT;
                construct_line = line + 1U; construct_column = offset - start + 1U;
                offset += 2U; continue;
            }
            if (flavor == TEDIT_SYNTAX_PYTHON && byte == (uint8_t)'#') break;
            if (flavor == TEDIT_SYNTAX_PYTHON &&
                (byte == (uint8_t)'\'' || byte == (uint8_t)'"') &&
                have_next && have_third && next == byte && third == byte) {
                mode = byte == (uint8_t)'\'' ? TEDIT_LINT_SCAN_TRIPLE_SINGLE :
                                               TEDIT_LINT_SCAN_TRIPLE_DOUBLE;
                construct_line = line + 1U; construct_column = offset - start + 1U;
                saw_code = true; last_code = byte; offset += 3U; continue;
            }
            if (byte == (uint8_t)'\'' || byte == (uint8_t)'"') {
                mode = byte == (uint8_t)'\'' ? TEDIT_LINT_SCAN_SINGLE_STRING :
                                               TEDIT_LINT_SCAN_DOUBLE_STRING;
                construct_line = line + 1U; construct_column = offset - start + 1U;
                saw_code = true; last_code = byte; offset++; continue;
            }
            if (byte != (uint8_t)' ' && byte != (uint8_t)'\t') {
                saw_code = true; last_code = byte;
            }
            if (byte == (uint8_t)'(' || byte == (uint8_t)'[' ||
                byte == (uint8_t)'{') {
                if (delimiter_count < TEDIT_LINT_DELIMITER_LIMIT) {
                    delimiters[delimiter_count++] = (TeditLintDelimiter){
                        .byte = byte, .line = line + 1U,
                        .column = offset - start + 1U
                    };
                } else if (!delimiter_overflow_reported) {
                    tedit_lint_add(job, line + 1U, offset - start + 1U,
                                    TEDIT_LINT_WARNING,
                                    "Delimiter nesting exceeds the built-in lint limit.");
                    delimiter_overflow_reported = true;
                }
            } else if (byte == (uint8_t)')' || byte == (uint8_t)']' ||
                       byte == (uint8_t)'}') {
                if (delimiter_count == 0U ||
                    !tedit_lint_pair(delimiters[delimiter_count - 1U].byte,
                                      byte)) {
                    tedit_lint_add(job, line + 1U, offset - start + 1U,
                                    TEDIT_LINT_ERROR,
                                    "Unmatched or mismatched closing delimiter.");
                    if (delimiter_count > 0U) delimiter_count--;
                } else {
                    delimiter_count--;
                }
            }
            offset++;
        }
        if ((mode == TEDIT_LINT_SCAN_SINGLE_STRING ||
             mode == TEDIT_LINT_SCAN_DOUBLE_STRING) &&
            (end == start || last != (uint8_t)'\\')) {
            tedit_lint_add(job, construct_line, construct_column,
                            TEDIT_LINT_ERROR, "Unterminated string literal.");
            mode = TEDIT_LINT_SCAN_NORMAL;
        }
        if (leading_space && leading_tab) {
            tedit_lint_add(job, line + 1U, 1U, TEDIT_LINT_WARNING,
                            flavor == TEDIT_SYNTAX_PYTHON ?
                            "Mixed indentation can change Python block structure." :
                            "Mixed tabs and spaces in indentation.");
        }
        if (end > start) {
            (void)tedit_document_byte_at(document, end - 1U, &trailing);
        }
        if (end > start &&
            (trailing == (uint8_t)' ' || trailing == (uint8_t)'\t')) {
            tedit_lint_add(job, line + 1U, end - start,
                            TEDIT_LINT_WARNING, "Trailing whitespace.");
        }
        if (flavor == TEDIT_SYNTAX_PYTHON && saw_code && !continuation) {
            size_t current = indentation[indentation_count - 1U];
            if (indent_width > current) {
                if (!previous_python_colon) {
                    tedit_lint_add(job, line + 1U, 1U, TEDIT_LINT_ERROR,
                                    "Unexpected Python indentation.");
                }
                if (indentation_count < TEDIT_LINT_INDENT_LIMIT) {
                    indentation[indentation_count++] = indent_width;
                }
            } else if (indent_width < current) {
                while (indentation_count > 1U &&
                       indent_width < indentation[indentation_count - 1U]) {
                    indentation_count--;
                }
                if (indent_width != indentation[indentation_count - 1U]) {
                    tedit_lint_add(job, line + 1U, 1U, TEDIT_LINT_ERROR,
                                    "Python dedent does not match an outer level.");
                    indentation[indentation_count - 1U] = indent_width;
                }
            }
            previous_python_colon = last_code == (uint8_t)':';
        }
    }
    if (mode == TEDIT_LINT_SCAN_BLOCK_COMMENT) {
        tedit_lint_add(job, construct_line, construct_column,
                        TEDIT_LINT_ERROR, "Unterminated block comment.");
    } else if (mode == TEDIT_LINT_SCAN_TRIPLE_SINGLE ||
               mode == TEDIT_LINT_SCAN_TRIPLE_DOUBLE) {
        tedit_lint_add(job, construct_line, construct_column,
                        TEDIT_LINT_ERROR, "Unterminated triple-quoted string.");
    } else if (mode == TEDIT_LINT_SCAN_SINGLE_STRING ||
               mode == TEDIT_LINT_SCAN_DOUBLE_STRING) {
        tedit_lint_add(job, construct_line, construct_column,
                        TEDIT_LINT_ERROR, "Unterminated string literal.");
    }
    while (delimiter_count > 0U) {
        const TeditLintDelimiter *delimiter = &delimiters[--delimiter_count];
        tedit_lint_add(job, delimiter->line, delimiter->column,
                        TEDIT_LINT_ERROR, "Unmatched opening delimiter.");
    }
}

#ifndef _WIN32
static bool tedit_lint_snapshot(TeditLintJob *job,
                                 const TeditDocument *document,
                                 char *error, size_t error_capacity) {
    char temporary[] = "/tmp/tedit-lint-XXXXXX";
    int fd = mkstemp(temporary);
    if (fd < 0 || fchmod(fd, 0600) != 0 ||
        !tedit_lint_write_document(fd, document) || fsync(fd) != 0 ||
        close(fd) != 0) {
        if (fd >= 0) (void)close(fd);
        (void)unlink(temporary);
        tedit_lint_error(error, error_capacity,
                          "Cannot create secure lint snapshot.");
        return false;
    }
    (void)snprintf(job->snapshot_path, sizeof(job->snapshot_path), "%s", temporary);
    return true;
}

static void tedit_lint_child(TeditLintJob *job, TeditSyntaxFlavor flavor,
                              int write_fd) {
    char syntax_only[] = "-fsyntax-only";
    char no_color[] = "-fno-color-diagnostics";
    char language_option[] = "-x";
    char language_c[] = "c";
    char language_cpp[] = "c++";
    char check[] = "check";
    char output_format[] = "--output-format";
    char concise[] = "concise";
    char no_cache[] = "--no-cache";
    char *arguments[10];
    size_t count = 0U;
    /* The linter must never read the raw terminal; it inherits a default
     * SIGPIPE disposition and signal mask like any other program. */
    int null_fd = open("/dev/null", O_RDONLY | O_NOCTTY);
    sigset_t empty;
    (void)signal(SIGPIPE, SIG_DFL);
    (void)sigemptyset(&empty);
    (void)sigprocmask(SIG_SETMASK, &empty, NULL);
    if (null_fd < 0 || dup2(null_fd, STDIN_FILENO) < 0 ||
        dup2(write_fd, STDOUT_FILENO) < 0 ||
        dup2(write_fd, STDERR_FILENO) < 0) _exit(126);
    if (null_fd > STDERR_FILENO) (void)close(null_fd);
    if (write_fd > STDERR_FILENO) (void)close(write_fd);
    arguments[count++] = job->tool;
    if (flavor == TEDIT_SYNTAX_C || flavor == TEDIT_SYNTAX_CPP) {
        arguments[count++] = syntax_only;
        arguments[count++] = no_color;
        arguments[count++] = language_option;
        arguments[count++] = flavor == TEDIT_SYNTAX_CPP ? language_cpp : language_c;
        arguments[count++] = job->snapshot_path;
    } else if (strcmp(job->tool, "ruff") == 0) {
        arguments[count++] = check;
        arguments[count++] = output_format;
        arguments[count++] = concise;
        arguments[count++] = no_cache;
        arguments[count++] = job->snapshot_path;
    } else {
        arguments[count++] = job->snapshot_path;
    }
    arguments[count] = NULL;
    execvp(job->tool, arguments);
    _exit(errno == ENOENT ? 127 : 126);
}

#endif

bool tedit_lint_start(TeditLintJob *job, const TeditDocument *document,
                       TeditSyntaxFlavor flavor, char *error, size_t error_capacity) {
#ifndef _WIN32
    const char *tool;
    int pipes[2], flags;
    pid_t child;
#endif
    if (job == NULL || document == NULL) return false;
    tedit_lint_close_runtime(job, true);
    job->state = TEDIT_LINT_IDLE; job->diagnostic_count = 0U;
    job->selected_diagnostic = 0U; job->output_length = 0U;
    job->output_truncated = false; job->tool[0] = '\0';
    tedit_lint_builtin(job, document, flavor);
#ifdef _WIN32
    (void)error; (void)error_capacity;
    job->state = TEDIT_LINT_COMPLETE;
    return true;
#else
    tool = tedit_lint_choose_tool(flavor);
    if (tool == NULL) {
        job->state = TEDIT_LINT_COMPLETE;
        return true;
    }
    (void)snprintf(job->tool, sizeof(job->tool), "%s", tool);
    if (!tedit_lint_snapshot(job, document, error, error_capacity) ||
        pipe(pipes) != 0) {
        pipes[0] = -1; pipes[1] = -1;
    } else if (fcntl(pipes[0], F_SETFD, FD_CLOEXEC) != 0 ||
               fcntl(pipes[1], F_SETFD, FD_CLOEXEC) != 0) {
        /* Close-on-exec keeps this pipe out of later helpers such as a
         * long-lived clipboard daemon. */
        (void)close(pipes[0]); (void)close(pipes[1]);
        pipes[0] = -1; pipes[1] = -1;
    }
    if (pipes[0] < 0) {
        tedit_lint_close_runtime(job, false);
        if (error != NULL && error_capacity > 0U && error[0] == '\0') {
            tedit_lint_error(error, error_capacity, "Cannot start lint output pipe.");
        }
        job->state = TEDIT_LINT_FAILED;
        return false;
    }
    child = fork();
    if (child == 0) {
        (void)close(pipes[0]);
        tedit_lint_child(job, flavor, pipes[1]);
    }
    (void)close(pipes[1]);
    if (child < 0) {
        (void)close(pipes[0]); tedit_lint_close_runtime(job, false);
        tedit_lint_error(error, error_capacity, "Cannot fork linter process.");
        job->state = TEDIT_LINT_FAILED; return false;
    }
    flags = fcntl(pipes[0], F_GETFL, 0);
    if (flags < 0 || fcntl(pipes[0], F_SETFL, flags | O_NONBLOCK) != 0) {
        job->pid = child; job->output_fd = pipes[0];
        tedit_lint_close_runtime(job, true);
        tedit_lint_error(error, error_capacity, "Cannot configure linter output.");
        job->state = TEDIT_LINT_FAILED; return false;
    }
    job->pid = child; job->output_fd = pipes[0]; job->state = TEDIT_LINT_RUNNING;
    if (clock_gettime(CLOCK_MONOTONIC, &job->deadline) != 0) {
        tedit_lint_close_runtime(job, true);
        tedit_lint_error(error, error_capacity, "Cannot start lint timeout clock.");
        job->state = TEDIT_LINT_FAILED; return false;
    }
    job->deadline.tv_sec += TEDIT_LINT_TIMEOUT_SECONDS;
    return true;
#endif
}

#ifndef _WIN32
static bool tedit_lint_reserve_output(TeditLintJob *job, size_t wanted) {
    uint8_t *output;
    size_t next = job->output_capacity > 0U ? job->output_capacity : 4096U;
    if (wanted <= job->output_capacity) return true;
    if (wanted > TEDIT_LINT_OUTPUT_MAX_BYTES) return false;
    while (next < wanted) {
        if (next > TEDIT_LINT_OUTPUT_MAX_BYTES / 2U) {
            next = TEDIT_LINT_OUTPUT_MAX_BYTES; break;
        }
        next *= 2U;
    }
    output = realloc(job->output, next);
    if (output == NULL) return false;
    job->output = output; job->output_capacity = next; return true;
}

static bool tedit_lint_parse_size(const uint8_t *text, size_t length,
                                   size_t *value) {
    size_t result = 0U, index;
    if (length == 0U) return false;
    for (index = 0U; index < length; index++) {
        size_t digit;
        if (text[index] < (uint8_t)'0' || text[index] > (uint8_t)'9') return false;
        digit = (size_t)(text[index] - (uint8_t)'0');
        if (result > (SIZE_MAX - digit) / 10U) return false;
        result = result * 10U + digit;
    }
    *value = result; return true;
}

static void tedit_lint_parse_line(TeditLintJob *job,
                                   const uint8_t *line, size_t length) {
    size_t first = 0U, second, third, line_number, column_number;
    const uint8_t *message;
    size_t message_length;
    char copied[TEDIT_LINT_MESSAGE_CAPACITY];
    TeditLintSeverity severity = TEDIT_LINT_ERROR;
    while (first < length && line[first] != (uint8_t)':') first++;
    if (first == length) return;
    second = first + 1U;
    while (second < length && line[second] != (uint8_t)':') second++;
    if (second == length ||
        !tedit_lint_parse_size(line + first + 1U, second - first - 1U,
                                &line_number)) return;
    third = second + 1U;
    while (third < length && line[third] != (uint8_t)':') third++;
    if (third == length ||
        !tedit_lint_parse_size(line + second + 1U, third - second - 1U,
                                &column_number)) {
        column_number = 1U; third = second;
    }
    message = line + third + 1U; message_length = length - third - 1U;
    while (message_length > 0U && (*message == (uint8_t)' ' ||
           *message == (uint8_t)'\t')) {
        message++; message_length--;
    }
    if (message_length >= 8U && memcmp(message, "warning:", 8U) == 0) {
        severity = TEDIT_LINT_WARNING;
    } else if (message_length >= 5U && memcmp(message, "note:", 5U) == 0) {
        severity = TEDIT_LINT_NOTE;
    }
    if (message_length >= sizeof(copied)) message_length = sizeof(copied) - 1U;
    memcpy(copied, message, message_length); copied[message_length] = '\0';
    tedit_lint_add(job, line_number, column_number, severity, copied);
}

static void tedit_lint_parse_output(TeditLintJob *job) {
    size_t offset = 0U;
    while (offset < job->output_length) {
        size_t end = offset;
        while (end < job->output_length && job->output[end] != (uint8_t)'\n') end++;
        if (end > offset) tedit_lint_parse_line(job, job->output + offset, end - offset);
        offset = end < job->output_length ? end + 1U : end;
    }
    if (job->output_truncated) {
        tedit_lint_add(job, 1U, 1U, TEDIT_LINT_WARNING,
                        "External linter output exceeded 1 MiB and was truncated.");
    }
}

static void tedit_lint_read_output(TeditLintJob *job) {
    uint8_t buffer[8192];
    while (job->output_fd >= 0) {
        ssize_t count = read(job->output_fd, buffer, sizeof(buffer));
        if (count > 0) {
            size_t available = TEDIT_LINT_OUTPUT_MAX_BYTES - job->output_length;
            size_t keep = (size_t)count < available ? (size_t)count : available;
            if (keep > 0U &&
                tedit_lint_reserve_output(job, job->output_length + keep)) {
                memcpy(job->output + job->output_length, buffer, keep);
                job->output_length += keep;
            } else if (keep > 0U) {
                job->output_truncated = true;
            }
            if (keep < (size_t)count) job->output_truncated = true;
        } else if (count < 0 && errno == EINTR) {
            continue;
        } else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        } else {
            (void)close(job->output_fd); job->output_fd = -1; break;
        }
    }
}

bool tedit_lint_process(TeditLintJob *job, short revents) {
    struct timespec now;
    int status;
    pid_t result;
    if (job == NULL || job->state != TEDIT_LINT_RUNNING) return false;
    if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) tedit_lint_read_output(job);
    result = waitpid(job->pid, &status, WNOHANG);
    if (result == job->pid) {
        job->pid = -1; tedit_lint_read_output(job);
        if (job->output_fd >= 0) {
            (void)close(job->output_fd); job->output_fd = -1;
        }
        if (job->snapshot_path[0] != '\0') {
            (void)unlink(job->snapshot_path); job->snapshot_path[0] = '\0';
        }
        tedit_lint_parse_output(job);
        job->state = WIFEXITED(status) && WEXITSTATUS(status) != 126 &&
                     WEXITSTATUS(status) != 127 ?
                     TEDIT_LINT_COMPLETE : TEDIT_LINT_FAILED;
        return true;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0 &&
        (now.tv_sec > job->deadline.tv_sec ||
         (now.tv_sec == job->deadline.tv_sec &&
          now.tv_nsec >= job->deadline.tv_nsec))) {
        tedit_lint_close_runtime(job, true);
        job->state = TEDIT_LINT_TIMED_OUT;
        tedit_lint_add(job, 1U, 1U, TEDIT_LINT_ERROR,
                        "External linter exceeded the 10 second timeout.");
        return true;
    }
    return false;
}

#else
bool tedit_lint_process(TeditLintJob *job, short revents) {
    (void)job; (void)revents;
    return false; /* Native builds complete the built-in checks synchronously. */
}
#endif

void tedit_lint_select(TeditLintJob *job, int direction) {
    if (job == NULL || job->diagnostic_count == 0U) return;
    if (direction > 0) {
        job->selected_diagnostic =
            (job->selected_diagnostic + 1U) % job->diagnostic_count;
    } else {
        job->selected_diagnostic = job->selected_diagnostic == 0U ?
                                   job->diagnostic_count - 1U :
                                   job->selected_diagnostic - 1U;
    }
}
