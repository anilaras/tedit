#include "tuicon/buffer.h"
#include "tuicon/terminal.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

bool test_text_escape(void);

bool test_text_escape(void) {
    TuiconBuffer buffer; uint8_t bytes[] = { 0U, 0x1bU, 0xffU, '\r', '\n' }; uint8_t copy[5];
    int pipe_fds[2];
    TuiconTerminal terminal = { 0 };
    char output[16];
    static const char expected[] = "\033]52;c;QQ==\a";
    if (!tuicon_buffer_init(&buffer, 8U)) return false;
    if (tuicon_buffer_write(&buffer, bytes, sizeof(bytes)) != sizeof(bytes) || tuicon_buffer_peek(&buffer, 0U, copy, sizeof(copy)) != sizeof(copy)) return false;
    tuicon_buffer_destroy(&buffer);
    if (copy[0] != 0U || copy[1] != 0x1bU || copy[2] != 0xffU || pipe(pipe_fds) != 0) return false;
    terminal.output_fd = pipe_fds[1]; terminal.active = true;
    if (!tuicon_terminal_copy_to_clipboard(&terminal, (const uint8_t *)"A", 1U) ||
        read(pipe_fds[0], output, sizeof(output)) != (ssize_t)(sizeof(expected) - 1U)) {
        (void)close(pipe_fds[0]); (void)close(pipe_fds[1]); return false;
    }
    (void)close(pipe_fds[0]); (void)close(pipe_fds[1]);
    return memcmp(output, expected, sizeof(expected) - 1U) == 0;
}
