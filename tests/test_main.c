#include <stdbool.h>
#include <stdio.h>

bool test_buffer(void);
bool test_cli(void);
bool test_input_decoder(void);
bool test_serial_config(void);
bool test_terminal_emulator(void);
bool test_text_escape(void);
bool test_ui_layout(void);
bool test_serial_pty(void);

int main(void) {
    bool ok = true;
    if (!test_buffer()) { (void)printf("buffer failed\n"); ok = false; }
    if (!test_cli()) { (void)printf("cli failed\n"); ok = false; }
    if (!test_input_decoder()) { (void)printf("input failed\n"); ok = false; }
    if (!test_serial_config()) { (void)printf("serial config failed\n"); ok = false; }
    if (!test_terminal_emulator()) { (void)printf("terminal emulator failed\n"); ok = false; }
    if (!test_text_escape()) { (void)printf("text escape failed\n"); ok = false; }
    if (!test_ui_layout()) { (void)printf("layout failed\n"); ok = false; }
    if (!test_serial_pty()) { (void)printf("pty failed\n"); ok = false; }
    (void)printf("%s\n", ok ? "all tests passed" : "test failure");
    return ok ? 0 : 1;
}
