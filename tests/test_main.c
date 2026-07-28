#include <stdbool.h>
#include <stdio.h>

bool test_buffer(void);
bool test_app(void);
bool test_cli(void);
bool test_document(void);
bool test_file(void);
bool test_file_browser(void);
bool test_editor(void);
bool test_editor_ui(void);
bool test_extra_syntax_plugins(void);
bool test_html_syntax_plugin(void);
bool test_syntax(void);
bool test_system_clipboard(void);
bool test_input_decoder(void);
bool test_lint(void);
bool test_plugin_trust(void);
bool test_serial_config(void);
bool test_terminal_emulator(void);
bool test_text_escape(void);
bool test_ui_layout(void);
bool test_serial_pty(void);

int main(void) {
    bool ok = true;
    if (!test_app()) { (void)printf("app startup failed\n"); ok = false; }
    if (!test_buffer()) { (void)printf("buffer failed\n"); ok = false; }
    if (!test_cli()) { (void)printf("cli failed\n"); ok = false; }
    if (!test_document()) { (void)printf("document failed\n"); ok = false; }
    if (!test_file()) { (void)printf("file failed\n"); ok = false; }
    if (!test_file_browser()) { (void)printf("file browser failed\n"); ok = false; }
    if (!test_editor()) { (void)printf("editor failed\n"); ok = false; }
    if (!test_editor_ui()) { (void)printf("editor UI failed\n"); ok = false; }
    if (!test_extra_syntax_plugins()) {
        (void)printf("extra syntax plugins failed\n"); ok = false;
    }
    if (!test_html_syntax_plugin()) {
        (void)printf("HTML syntax plugin failed\n"); ok = false;
    }
    if (!test_syntax()) { (void)printf("syntax failed\n"); ok = false; }
    if (!test_system_clipboard()) { (void)printf("system clipboard failed\n"); ok = false; }
    if (!test_input_decoder()) { (void)printf("input failed\n"); ok = false; }
    if (!test_lint()) { (void)printf("lint failed\n"); ok = false; }
    if (!test_plugin_trust()) {
        (void)printf("plugin trust failed\n"); ok = false;
    }
    if (!test_serial_config()) { (void)printf("serial config failed\n"); ok = false; }
    if (!test_terminal_emulator()) { (void)printf("terminal emulator failed\n"); ok = false; }
    if (!test_text_escape()) { (void)printf("text escape failed\n"); ok = false; }
    if (!test_ui_layout()) { (void)printf("layout failed\n"); ok = false; }
    if (!test_serial_pty()) { (void)printf("pty failed\n"); ok = false; }
    (void)printf("%s\n", ok ? "all tests passed" : "test failure");
    return ok ? 0 : 1;
}
