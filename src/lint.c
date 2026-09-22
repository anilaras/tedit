#include "tuicon/lint.h"

#include <errno.h>
#include <fcntl.h>
#include "tuicon/poll.h"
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
static void tuicon_lint_error(char *error, size_t capacity, const char *message) {
    if (error != NULL && capacity > 0U) {
        (void)snprintf(error, capacity, "%s", message);
    }
}

#endif

static void tuicon_lint_add(TuiconLintJob *job, size_t line, size_t column,
                            TuiconLintSeverity severity, const char *message) {
    TuiconDiagnostic *diagnostic;
    if (job->diagnostic_count >= TUICON_LINT_MAX_DIAGNOSTICS) return;
    diagnostic = &job->diagnostics[job->diagnostic_count++];
    diagnostic->line = line; diagnostic->column = column;
    diagnostic->severity = severity;
    (void)snprintf(diagnostic->message, sizeof(diagnostic->message), "%s", message);
}

void tuicon_lint_init(TuiconLintJob *job) {
    if (job == NULL) return;
    memset(job, 0, sizeof(*job)); job->pid = -1; job->output_fd = -1;
}

static void tuicon_lint_close_runtime(TuiconLintJob *job, bool terminate) {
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

void tuicon_lint_destroy(TuiconLintJob *job) {
    if (job == NULL) return;
    tuicon_lint_close_runtime(job, true);
    free(job->output);
    memset(job, 0, sizeof(*job)); job->pid = -1; job->output_fd = -1;
}

void tuicon_lint_invalidate(TuiconLintJob *job) {
    if (job == NULL) return;
    tuicon_lint_close_runtime(job, true);
    job->state = TUICON_LINT_IDLE;
    job->diagnostic_count = 0U;
    job->selected_diagnostic = 0U;
    job->output_length = 0U;
    job->output_truncated = false;
    job->tool[0] = '\0';
}

#ifndef _WIN32
static bool tuicon_lint_write_document(int fd, const TuiconDocument *document) {
    uint8_t buffer[8192];
    size_t offset = 0U;
    while (offset < document->length) {
        size_t wanted = document->length - offset, copied, written = 0U;
        if (wanted > sizeof(buffer)) wanted = sizeof(buffer);
        copied = tuicon_document_copy(document, offset, buffer, wanted);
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

static bool tuicon_lint_program_exists(const char *program) {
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

static const char *tuicon_lint_choose_tool(TuiconSyntaxFlavor flavor) {
    static const char *const c_tools[] = { "clang", "cc", "gcc" };
    static const char *const cpp_tools[] = { "clang++", "c++", "g++" };
    static const char *const python_tools[] = { "ruff", "pyflakes" };
    const char *const *tools = NULL;
    size_t count = 0U, index;
    switch (flavor) {
    case TUICON_SYNTAX_C: tools = c_tools; count = sizeof(c_tools) / sizeof(c_tools[0]); break;
    case TUICON_SYNTAX_CPP: tools = cpp_tools; count = sizeof(cpp_tools) / sizeof(cpp_tools[0]); break;
    case TUICON_SYNTAX_PYTHON:
        tools = python_tools; count = sizeof(python_tools) / sizeof(python_tools[0]); break;
    case TUICON_SYNTAX_MARKDOWN:
    case TUICON_SYNTAX_GENERIC: break;
    }
    for (index = 0U; index < count; index++) {
        if (tuicon_lint_program_exists(tools[index])) return tools[index];
    }
    return NULL;
}

#endif

typedef enum TuiconLintScanMode {
    TUICON_LINT_SCAN_NORMAL,
    TUICON_LINT_SCAN_BLOCK_COMMENT,
    TUICON_LINT_SCAN_SINGLE_STRING,
    TUICON_LINT_SCAN_DOUBLE_STRING,
    TUICON_LINT_SCAN_TRIPLE_SINGLE,
    TUICON_LINT_SCAN_TRIPLE_DOUBLE
} TuiconLintScanMode;

typedef struct TuiconLintDelimiter {
    uint8_t byte;
    size_t line;
    size_t column;
} TuiconLintDelimiter;

static bool tuicon_lint_byte(const TuiconDocument *document, size_t offset,
                             uint8_t *byte) {
    return offset < document->length &&
           tuicon_document_byte_at(document, offset, byte);
}

static bool tuicon_lint_pair(uint8_t open, uint8_t close) {
    return (open == (uint8_t)'(' && close == (uint8_t)')') ||
           (open == (uint8_t)'[' && close == (uint8_t)']') ||
           (open == (uint8_t)'{' && close == (uint8_t)'}');
}

static void tuicon_lint_builtin(TuiconLintJob *job, const TuiconDocument *document,
                                TuiconSyntaxFlavor flavor) {
    enum { TUICON_LINT_DELIMITER_LIMIT = 4096, TUICON_LINT_INDENT_LIMIT = 256 };
    TuiconLintDelimiter delimiters[TUICON_LINT_DELIMITER_LIMIT];
    size_t indentation[TUICON_LINT_INDENT_LIMIT] = { 0U };
    size_t delimiter_count = 0U, indentation_count = 1U;
    size_t line_count = tuicon_document_line_count(document), line;
    size_t construct_line = 1U, construct_column = 1U;
    TuiconLintScanMode mode = TUICON_LINT_SCAN_NORMAL;
    bool previous_python_colon = false, delimiter_overflow_reported = false;
    /* Markdown punctuation and intentional trailing spaces carry semantics. */
    if (flavor == TUICON_SYNTAX_MARKDOWN) return;
    for (line = 0U; line < line_count; line++) {
        size_t start = tuicon_document_line_start(document, line);
        size_t end = tuicon_document_line_end(document, line), offset = start;
        size_t indent_width = 0U;
        bool leading_space = false, leading_tab = false;
        bool continuation = delimiter_count > 0U ||
                            mode == TUICON_LINT_SCAN_TRIPLE_SINGLE ||
                            mode == TUICON_LINT_SCAN_TRIPLE_DOUBLE;
        bool saw_code = false;
        uint8_t byte = 0U, next = 0U, third = 0U, last = 0U;
        uint8_t last_code = 0U, trailing = 0U;
        while (offset < end && tuicon_lint_byte(document, offset, &byte) &&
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
        while (offset < end && tuicon_lint_byte(document, offset, &byte)) {
            bool have_next = tuicon_lint_byte(document, offset + 1U, &next);
            bool have_third = tuicon_lint_byte(document, offset + 2U, &third);
            last = byte;
            if (mode == TUICON_LINT_SCAN_BLOCK_COMMENT) {
                if (byte == (uint8_t)'*' && have_next &&
                    next == (uint8_t)'/') {
                    mode = TUICON_LINT_SCAN_NORMAL; offset += 2U;
                } else {
                    offset++;
                }
                continue;
            }
            if (mode == TUICON_LINT_SCAN_TRIPLE_SINGLE ||
                mode == TUICON_LINT_SCAN_TRIPLE_DOUBLE) {
                uint8_t quote = mode == TUICON_LINT_SCAN_TRIPLE_SINGLE ?
                                (uint8_t)'\'' : (uint8_t)'"';
                if (byte == quote && have_next && have_third &&
                    next == quote && third == quote) {
                    mode = TUICON_LINT_SCAN_NORMAL; offset += 3U;
                } else {
                    offset++;
                }
                continue;
            }
            if (mode == TUICON_LINT_SCAN_SINGLE_STRING ||
                mode == TUICON_LINT_SCAN_DOUBLE_STRING) {
                uint8_t quote = mode == TUICON_LINT_SCAN_SINGLE_STRING ?
                                (uint8_t)'\'' : (uint8_t)'"';
                if (byte == (uint8_t)'\\') {
                    offset += have_next ? 2U : 1U;
                } else if (byte == quote) {
                    mode = TUICON_LINT_SCAN_NORMAL; offset++;
                } else {
                    offset++;
                }
                continue;
            }
            if ((flavor == TUICON_SYNTAX_C || flavor == TUICON_SYNTAX_CPP) &&
                byte == (uint8_t)'/' && have_next && next == (uint8_t)'/') {
                break;
            }
            if ((flavor == TUICON_SYNTAX_C || flavor == TUICON_SYNTAX_CPP) &&
                byte == (uint8_t)'/' && have_next && next == (uint8_t)'*') {
                mode = TUICON_LINT_SCAN_BLOCK_COMMENT;
                construct_line = line + 1U; construct_column = offset - start + 1U;
                offset += 2U; continue;
            }
            if (flavor == TUICON_SYNTAX_PYTHON && byte == (uint8_t)'#') break;
            if (flavor == TUICON_SYNTAX_PYTHON &&
                (byte == (uint8_t)'\'' || byte == (uint8_t)'"') &&
                have_next && have_third && next == byte && third == byte) {
                mode = byte == (uint8_t)'\'' ? TUICON_LINT_SCAN_TRIPLE_SINGLE :
                                               TUICON_LINT_SCAN_TRIPLE_DOUBLE;
                construct_line = line + 1U; construct_column = offset - start + 1U;
                saw_code = true; last_code = byte; offset += 3U; continue;
            }
            if (byte == (uint8_t)'\'' || byte == (uint8_t)'"') {
                mode = byte == (uint8_t)'\'' ? TUICON_LINT_SCAN_SINGLE_STRING :
                                               TUICON_LINT_SCAN_DOUBLE_STRING;
                construct_line = line + 1U; construct_column = offset - start + 1U;
                saw_code = true; last_code = byte; offset++; continue;
            }
            if (byte != (uint8_t)' ' && byte != (uint8_t)'\t') {
                saw_code = true; last_code = byte;
            }
            if (byte == (uint8_t)'(' || byte == (uint8_t)'[' ||
                byte == (uint8_t)'{') {
                if (delimiter_count < TUICON_LINT_DELIMITER_LIMIT) {
                    delimiters[delimiter_count++] = (TuiconLintDelimiter){
                        .byte = byte, .line = line + 1U,
                        .column = offset - start + 1U
                    };
                } else if (!delimiter_overflow_reported) {
                    tuicon_lint_add(job, line + 1U, offset - start + 1U,
                                    TUICON_LINT_WARNING,
                                    "Delimiter nesting exceeds the built-in lint limit.");
                    delimiter_overflow_reported = true;
                }
            } else if (byte == (uint8_t)')' || byte == (uint8_t)']' ||
                       byte == (uint8_t)'}') {
                if (delimiter_count == 0U ||
                    !tuicon_lint_pair(delimiters[delimiter_count - 1U].byte,
                                      byte)) {
                    tuicon_lint_add(job, line + 1U, offset - start + 1U,
                                    TUICON_LINT_ERROR,
                                    "Unmatched or mismatched closing delimiter.");
                    if (delimiter_count > 0U) delimiter_count--;
                } else {
                    delimiter_count--;
                }
            }
            offset++;
        }
        if ((mode == TUICON_LINT_SCAN_SINGLE_STRING ||
             mode == TUICON_LINT_SCAN_DOUBLE_STRING) &&
            (end == start || last != (uint8_t)'\\')) {
            tuicon_lint_add(job, construct_line, construct_column,
                            TUICON_LINT_ERROR, "Unterminated string literal.");
            mode = TUICON_LINT_SCAN_NORMAL;
        }
        if (leading_space && leading_tab) {
            tuicon_lint_add(job, line + 1U, 1U, TUICON_LINT_WARNING,
                            flavor == TUICON_SYNTAX_PYTHON ?
                            "Mixed indentation can change Python block structure." :
                            "Mixed tabs and spaces in indentation.");
        }
        if (end > start) {
            (void)tuicon_document_byte_at(document, end - 1U, &trailing);
        }
        if (end > start &&
            (trailing == (uint8_t)' ' || trailing == (uint8_t)'\t')) {
            tuicon_lint_add(job, line + 1U, end - start,
                            TUICON_LINT_WARNING, "Trailing whitespace.");
        }
        if (flavor == TUICON_SYNTAX_PYTHON && saw_code && !continuation) {
            size_t current = indentation[indentation_count - 1U];
            if (indent_width > current) {
                if (!previous_python_colon) {
                    tuicon_lint_add(job, line + 1U, 1U, TUICON_LINT_ERROR,
                                    "Unexpected Python indentation.");
                }
                if (indentation_count < TUICON_LINT_INDENT_LIMIT) {
                    indentation[indentation_count++] = indent_width;
                }
            } else if (indent_width < current) {
                while (indentation_count > 1U &&
                       indent_width < indentation[indentation_count - 1U]) {
                    indentation_count--;
                }
                if (indent_width != indentation[indentation_count - 1U]) {
                    tuicon_lint_add(job, line + 1U, 1U, TUICON_LINT_ERROR,
                                    "Python dedent does not match an outer level.");
                    indentation[indentation_count - 1U] = indent_width;
                }
            }
            previous_python_colon = last_code == (uint8_t)':';
        }
    }
    if (mode == TUICON_LINT_SCAN_BLOCK_COMMENT) {
        tuicon_lint_add(job, construct_line, construct_column,
                        TUICON_LINT_ERROR, "Unterminated block comment.");
    } else if (mode == TUICON_LINT_SCAN_TRIPLE_SINGLE ||
               mode == TUICON_LINT_SCAN_TRIPLE_DOUBLE) {
        tuicon_lint_add(job, construct_line, construct_column,
                        TUICON_LINT_ERROR, "Unterminated triple-quoted string.");
    } else if (mode == TUICON_LINT_SCAN_SINGLE_STRING ||
               mode == TUICON_LINT_SCAN_DOUBLE_STRING) {
        tuicon_lint_add(job, construct_line, construct_column,
                        TUICON_LINT_ERROR, "Unterminated string literal.");
    }
    while (delimiter_count > 0U) {
        const TuiconLintDelimiter *delimiter = &delimiters[--delimiter_count];
        tuicon_lint_add(job, delimiter->line, delimiter->column,
                        TUICON_LINT_ERROR, "Unmatched opening delimiter.");
    }
}

#ifndef _WIN32
static bool tuicon_lint_snapshot(TuiconLintJob *job,
                                 const TuiconDocument *document,
                                 char *error, size_t error_capacity) {
    char temporary[] = "/tmp/tuicon-lint-XXXXXX";
    int fd = mkstemp(temporary);
    if (fd < 0 || fchmod(fd, 0600) != 0 ||
        !tuicon_lint_write_document(fd, document) || fsync(fd) != 0 ||
        close(fd) != 0) {
        if (fd >= 0) (void)close(fd);
        (void)unlink(temporary);
        tuicon_lint_error(error, error_capacity,
                          "Cannot create secure lint snapshot.");
        return false;
    }
    (void)snprintf(job->snapshot_path, sizeof(job->snapshot_path), "%s", temporary);
    return true;
}

static void tuicon_lint_child(TuiconLintJob *job, TuiconSyntaxFlavor flavor,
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
    if (dup2(write_fd, STDOUT_FILENO) < 0 ||
        dup2(write_fd, STDERR_FILENO) < 0) _exit(126);
    (void)close(write_fd);
    arguments[count++] = job->tool;
    if (flavor == TUICON_SYNTAX_C || flavor == TUICON_SYNTAX_CPP) {
        arguments[count++] = syntax_only;
        arguments[count++] = no_color;
        arguments[count++] = language_option;
        arguments[count++] = flavor == TUICON_SYNTAX_CPP ? language_cpp : language_c;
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

bool tuicon_lint_start(TuiconLintJob *job, const TuiconDocument *document,
                       TuiconSyntaxFlavor flavor, char *error, size_t error_capacity) {
#ifndef _WIN32
    const char *tool;
    int pipes[2], flags;
    pid_t child;
#endif
    if (job == NULL || document == NULL) return false;
    tuicon_lint_close_runtime(job, true);
    job->state = TUICON_LINT_IDLE; job->diagnostic_count = 0U;
    job->selected_diagnostic = 0U; job->output_length = 0U;
    job->output_truncated = false; job->tool[0] = '\0';
    tuicon_lint_builtin(job, document, flavor);
#ifdef _WIN32
    (void)error; (void)error_capacity;
    job->state = TUICON_LINT_COMPLETE;
    return true;
#else
    tool = tuicon_lint_choose_tool(flavor);
    if (tool == NULL) {
        job->state = TUICON_LINT_COMPLETE;
        return true;
    }
    (void)snprintf(job->tool, sizeof(job->tool), "%s", tool);
    if (!tuicon_lint_snapshot(job, document, error, error_capacity) ||
        pipe(pipes) != 0) {
        tuicon_lint_close_runtime(job, false);
        if (error != NULL && error_capacity > 0U && error[0] == '\0') {
            tuicon_lint_error(error, error_capacity, "Cannot start lint output pipe.");
        }
        job->state = TUICON_LINT_FAILED;
        return false;
    }
    child = fork();
    if (child == 0) {
        (void)close(pipes[0]);
        tuicon_lint_child(job, flavor, pipes[1]);
    }
    (void)close(pipes[1]);
    if (child < 0) {
        (void)close(pipes[0]); tuicon_lint_close_runtime(job, false);
        tuicon_lint_error(error, error_capacity, "Cannot fork linter process.");
        job->state = TUICON_LINT_FAILED; return false;
    }
    flags = fcntl(pipes[0], F_GETFL, 0);
    if (flags < 0 || fcntl(pipes[0], F_SETFL, flags | O_NONBLOCK) != 0) {
        job->pid = child; job->output_fd = pipes[0];
        tuicon_lint_close_runtime(job, true);
        tuicon_lint_error(error, error_capacity, "Cannot configure linter output.");
        job->state = TUICON_LINT_FAILED; return false;
    }
    job->pid = child; job->output_fd = pipes[0]; job->state = TUICON_LINT_RUNNING;
    if (clock_gettime(CLOCK_MONOTONIC, &job->deadline) != 0) {
        tuicon_lint_close_runtime(job, true);
        tuicon_lint_error(error, error_capacity, "Cannot start lint timeout clock.");
        job->state = TUICON_LINT_FAILED; return false;
    }
    job->deadline.tv_sec += TUICON_LINT_TIMEOUT_SECONDS;
    return true;
#endif
}

#ifndef _WIN32
static bool tuicon_lint_reserve_output(TuiconLintJob *job, size_t wanted) {
    uint8_t *output;
    size_t next = job->output_capacity > 0U ? job->output_capacity : 4096U;
    if (wanted <= job->output_capacity) return true;
    if (wanted > TUICON_LINT_OUTPUT_MAX_BYTES) return false;
    while (next < wanted) {
        if (next > TUICON_LINT_OUTPUT_MAX_BYTES / 2U) {
            next = TUICON_LINT_OUTPUT_MAX_BYTES; break;
        }
        next *= 2U;
    }
    output = realloc(job->output, next);
    if (output == NULL) return false;
    job->output = output; job->output_capacity = next; return true;
}

static bool tuicon_lint_parse_size(const uint8_t *text, size_t length,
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

static void tuicon_lint_parse_line(TuiconLintJob *job,
                                   const uint8_t *line, size_t length) {
    size_t first = 0U, second, third, line_number, column_number;
    const uint8_t *message;
    size_t message_length;
    char copied[TUICON_LINT_MESSAGE_CAPACITY];
    TuiconLintSeverity severity = TUICON_LINT_ERROR;
    while (first < length && line[first] != (uint8_t)':') first++;
    if (first == length) return;
    second = first + 1U;
    while (second < length && line[second] != (uint8_t)':') second++;
    if (second == length ||
        !tuicon_lint_parse_size(line + first + 1U, second - first - 1U,
                                &line_number)) return;
    third = second + 1U;
    while (third < length && line[third] != (uint8_t)':') third++;
    if (third == length ||
        !tuicon_lint_parse_size(line + second + 1U, third - second - 1U,
                                &column_number)) {
        column_number = 1U; third = second;
    }
    message = line + third + 1U; message_length = length - third - 1U;
    while (message_length > 0U && (*message == (uint8_t)' ' ||
           *message == (uint8_t)'\t')) {
        message++; message_length--;
    }
    if (message_length >= 8U && memcmp(message, "warning:", 8U) == 0) {
        severity = TUICON_LINT_WARNING;
    } else if (message_length >= 5U && memcmp(message, "note:", 5U) == 0) {
        severity = TUICON_LINT_NOTE;
    }
    if (message_length >= sizeof(copied)) message_length = sizeof(copied) - 1U;
    memcpy(copied, message, message_length); copied[message_length] = '\0';
    tuicon_lint_add(job, line_number, column_number, severity, copied);
}

static void tuicon_lint_parse_output(TuiconLintJob *job) {
    size_t offset = 0U;
    while (offset < job->output_length) {
        size_t end = offset;
        while (end < job->output_length && job->output[end] != (uint8_t)'\n') end++;
        if (end > offset) tuicon_lint_parse_line(job, job->output + offset, end - offset);
        offset = end < job->output_length ? end + 1U : end;
    }
    if (job->output_truncated) {
        tuicon_lint_add(job, 1U, 1U, TUICON_LINT_WARNING,
                        "External linter output exceeded 1 MiB and was truncated.");
    }
}

static void tuicon_lint_read_output(TuiconLintJob *job) {
    uint8_t buffer[8192];
    while (job->output_fd >= 0) {
        ssize_t count = read(job->output_fd, buffer, sizeof(buffer));
        if (count > 0) {
            size_t available = TUICON_LINT_OUTPUT_MAX_BYTES - job->output_length;
            size_t keep = (size_t)count < available ? (size_t)count : available;
            if (keep > 0U &&
                tuicon_lint_reserve_output(job, job->output_length + keep)) {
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

bool tuicon_lint_process(TuiconLintJob *job, short revents) {
    struct timespec now;
    int status;
    pid_t result;
    if (job == NULL || job->state != TUICON_LINT_RUNNING) return false;
    if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) tuicon_lint_read_output(job);
    result = waitpid(job->pid, &status, WNOHANG);
    if (result == job->pid) {
        job->pid = -1; tuicon_lint_read_output(job);
        if (job->output_fd >= 0) {
            (void)close(job->output_fd); job->output_fd = -1;
        }
        if (job->snapshot_path[0] != '\0') {
            (void)unlink(job->snapshot_path); job->snapshot_path[0] = '\0';
        }
        tuicon_lint_parse_output(job);
        job->state = WIFEXITED(status) && WEXITSTATUS(status) != 126 &&
                     WEXITSTATUS(status) != 127 ?
                     TUICON_LINT_COMPLETE : TUICON_LINT_FAILED;
        return true;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0 &&
        (now.tv_sec > job->deadline.tv_sec ||
         (now.tv_sec == job->deadline.tv_sec &&
          now.tv_nsec >= job->deadline.tv_nsec))) {
        tuicon_lint_close_runtime(job, true);
        job->state = TUICON_LINT_TIMED_OUT;
        tuicon_lint_add(job, 1U, 1U, TUICON_LINT_ERROR,
                        "External linter exceeded the 10 second timeout.");
        return true;
    }
    return false;
}

#else
bool tuicon_lint_process(TuiconLintJob *job, short revents) {
    (void)job; (void)revents;
    return false; /* Native builds complete the built-in checks synchronously. */
}
#endif

void tuicon_lint_select(TuiconLintJob *job, int direction) {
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
