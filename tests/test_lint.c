#include "tedit/lint.h"

#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool test_lint(void);

static bool test_lint_write_all(int fd, const uint8_t *data, size_t length) {
    while (length > 0U) {
        ssize_t count = write(fd, data, length);
        if (count <= 0) return false;
        data += (size_t)count; length -= (size_t)count;
    }
    return true;
}

bool test_lint(void) {
    static const uint8_t source[] = "int main(void) {  \nreturn missing;\n}\n";
    static const uint8_t clean_source[] =
        "const char *text = \"([{}])\";\n"
        "/* Delimiters in comments do not count: ([{ */\n"
        "int ok(void) { return 0; }\n";
    static const uint8_t bad_python[] =
        "def value():\n"
        "    text = \"([)]\"\n"
        "  return text\n"
        "name = \"unterminated\n";
    static const uint8_t markdown[] =
        "# Literal 'quotes' and [links](target)\n"
        "An intentional hard break follows.  \n"
        "```c\n"
        "int main(void) { return 0; }\n"
        "```\n";
    static const uint8_t helper[] =
        "#!/bin/sh\n"
        "printf '%s:2:3: error: fake failure\\n' \"$5\"\n"
        "exit 1\n";
    TeditDocument document;
    TeditLintJob job;
    char directory[] = "/tmp/tedit-lint-test-XXXXXX";
    char helper_path[4096] = { 0 };
    char error[160];
    const char *original_path = getenv("PATH");
    char *saved_path = original_path != NULL ? strdup(original_path) : NULL;
    int fd = -1, result;
    size_t attempts;
    bool ok = false;
    if (mkdtemp(directory) == NULL) goto done;
    result = snprintf(helper_path, sizeof(helper_path), "%s/clang", directory);
    if (result < 0 || (size_t)result >= sizeof(helper_path)) goto done;
    fd = open(helper_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
    if (fd < 0 || !test_lint_write_all(fd, helper, sizeof(helper) - 1U) ||
        fchmod(fd, 0700) != 0 || close(fd) != 0) goto done;
    fd = -1;
    if (setenv("PATH", directory, 1) != 0) goto done;
    tedit_document_init(&document, 1024U * 1024U, 1024U * 1024U);
    tedit_lint_init(&job);
    if (!tedit_document_set(&document, source, sizeof(source) - 1U) ||
        !tedit_lint_start(&job, &document, TEDIT_SYNTAX_C,
                           error, sizeof(error)) ||
        job.state != TEDIT_LINT_RUNNING ||
        /* The output pipe must not leak into later helpers. */
        (fcntl(job.output_fd, F_GETFD) & FD_CLOEXEC) == 0) {
        tedit_lint_destroy(&job); tedit_document_destroy(&document); goto done;
    }
    for (attempts = 0U; attempts < 50U && job.state == TEDIT_LINT_RUNNING;
         attempts++) {
        struct pollfd poll_fd = {
            .fd = job.output_fd, .events = POLLIN, .revents = 0
        };
        (void)poll(&poll_fd, 1U, 100);
        (void)tedit_lint_process(&job, poll_fd.revents);
    }
    if (job.state != TEDIT_LINT_COMPLETE || job.diagnostic_count < 2U) {
        tedit_lint_destroy(&job); tedit_document_destroy(&document); goto done;
    }
    {
        bool found = false;
        size_t index;
        for (index = 0U; index < job.diagnostic_count; index++) {
            if (job.diagnostics[index].line == 2U &&
                strstr(job.diagnostics[index].message, "fake failure") != NULL) {
                found = true; break;
            }
        }
        if (!found) {
            tedit_lint_destroy(&job); tedit_document_destroy(&document); goto done;
        }
    }
    if (unlink(helper_path) != 0 ||
        !tedit_document_set(&document, clean_source,
                             sizeof(clean_source) - 1U) ||
        !tedit_lint_start(&job, &document, TEDIT_SYNTAX_C,
                           error, sizeof(error)) ||
        job.state != TEDIT_LINT_COMPLETE || job.diagnostic_count != 0U ||
        !tedit_document_set(&document, bad_python,
                             sizeof(bad_python) - 1U) ||
        !tedit_lint_start(&job, &document, TEDIT_SYNTAX_PYTHON,
                           error, sizeof(error)) ||
        job.state != TEDIT_LINT_COMPLETE || job.diagnostic_count < 2U) {
        tedit_lint_destroy(&job); tedit_document_destroy(&document); goto done;
    }
    {
        bool found_dedent = false, found_string = false;
        size_t index;
        for (index = 0U; index < job.diagnostic_count; index++) {
            found_dedent = found_dedent ||
                           strstr(job.diagnostics[index].message, "dedent") != NULL;
            found_string = found_string ||
                           strstr(job.diagnostics[index].message,
                                  "Unterminated string") != NULL;
        }
        if (!found_dedent || !found_string) {
            tedit_lint_destroy(&job); tedit_document_destroy(&document); goto done;
        }
    }
    if (!tedit_document_set(&document, markdown, sizeof(markdown) - 1U) ||
        !tedit_lint_start(&job, &document, TEDIT_SYNTAX_MARKDOWN,
                           error, sizeof(error)) ||
        job.state != TEDIT_LINT_COMPLETE || job.diagnostic_count != 0U) {
        tedit_lint_destroy(&job); tedit_document_destroy(&document); goto done;
    }
    tedit_lint_invalidate(&job);
    if (job.state != TEDIT_LINT_IDLE || job.diagnostic_count != 0U) {
        tedit_lint_destroy(&job); tedit_document_destroy(&document); goto done;
    }
    tedit_lint_destroy(&job); tedit_document_destroy(&document);
    ok = true;
done:
    if (saved_path != NULL) {
        (void)setenv("PATH", saved_path, 1);
    } else {
        (void)unsetenv("PATH");
    }
    free(saved_path);
    if (fd >= 0) (void)close(fd);
    if (helper_path[0] != '\0') (void)unlink(helper_path);
    (void)rmdir(directory);
    return ok;
}
