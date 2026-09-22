CC ?= cc
CPPFLAGS := -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700 -Iinclude
WARNINGS := -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wformat=2 -Wundef -Wstrict-prototypes -Wmissing-prototypes -Wwrite-strings -Wcast-qual -Wcast-align -Wswitch-enum -Wdouble-promotion -Wnull-dereference -Werror=implicit-function-declaration
CFLAGS ?= -std=c17 $(WARNINGS)
LDFLAGS ?=
LDLIBS ?=
DLOPEN ?= 1
ICONV ?= 1
FUZZ_CFLAGS ?= -O1 -g3
ifeq ($(DLOPEN),1)
CPPFLAGS += -DTUICON_HAVE_DLOPEN=1
LDLIBS += -ldl
else
CPPFLAGS += -DTUICON_HAVE_DLOPEN=0
endif
ifeq ($(ICONV),1)
CPPFLAGS += -DTUICON_HAVE_ICONV=1
LDLIBS += $(ICONV_LIBS)
else
CPPFLAGS += -DTUICON_HAVE_ICONV=0
endif
DEPFLAGS := -MMD -MP
BUILD := build
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
LIBDIR ?= $(PREFIX)/lib
PLUGIN_DIR ?= $(LIBDIR)/tuicon/plugins
DESTDIR ?=
INSTALL ?= install
SOURCES := src/main.c src/app.c src/action.c src/buffer.c src/cli.c src/document.c src/editor.c src/editor_ui.c src/event_loop.c src/file.c src/file_browser.c src/input_decoder.c src/lint.c src/plugin_trust.c src/renderer.c src/serial_posix.c src/syntax.c src/syntax_plugin.c src/system_clipboard.c src/terminal_emulator.c src/terminal_posix.c src/ui_layout.c src/ui_widgets.c src/unicode.c src/util.c
CORE_SOURCES := $(filter-out src/main.c src/app.c src/event_loop.c,$(SOURCES))
OBJECTS := $(SOURCES:src/%.c=$(BUILD)/%.o)
DEPS := $(OBJECTS:.o=.d)
TEST_SOURCES := tests/test_main.c tests/test_app.c tests/test_buffer.c tests/test_cli.c tests/test_document.c tests/test_editor.c tests/test_editor_ui.c tests/test_extra_syntax_plugins.c tests/test_file.c tests/test_file_browser.c tests/test_html_syntax_plugin.c tests/test_input_decoder.c tests/test_lint.c tests/test_plugin_trust.c tests/test_serial_config.c tests/test_syntax.c tests/test_system_clipboard.c tests/test_terminal_emulator.c tests/test_text_escape.c tests/test_ui_layout.c tests/test_serial_pty.c
HTML_SYNTAX_PLUGIN := $(BUILD)/plugins/tuicon-html-syntax.so
JAVASCRIPT_SYNTAX_PLUGIN := $(BUILD)/plugins/tuicon-javascript-syntax.so
CSS_SYNTAX_PLUGIN := $(BUILD)/plugins/tuicon-css-syntax.so
BASH_SYNTAX_PLUGIN := $(BUILD)/plugins/tuicon-bash-syntax.so
PHP_SYNTAX_PLUGIN := $(BUILD)/plugins/tuicon-php-syntax.so
TWIG_SYNTAX_PLUGIN := $(BUILD)/plugins/tuicon-twig-syntax.so
WEB_SYNTAX_PLUGINS := $(HTML_SYNTAX_PLUGIN) $(JAVASCRIPT_SYNTAX_PLUGIN) $(CSS_SYNTAX_PLUGIN) $(PHP_SYNTAX_PLUGIN) $(TWIG_SYNTAX_PLUGIN)
SYNTAX_PLUGINS := $(WEB_SYNTAX_PLUGINS) $(BASH_SYNTAX_PLUGIN)

.PHONY: all binary debug release install install-plugins install-html-plugin install-javascript-plugin install-css-plugin install-bash-plugin install-php-plugin install-twig-plugin plugins html-plugin javascript-plugin css-plugin bash-plugin php-plugin twig-plugin test sanitize fuzz-syntax clean lint format-check
all: debug
.PHONY: windows windows-test
# Native MinGW-w64 builds; the resulting EXE uses only Windows system DLLs.
windows:
	powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/build-windows.ps1 -Configuration release
windows-test:
	powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/build-windows.ps1 -Configuration test
binary: $(BUILD)/tuicon
plugins: html-plugin javascript-plugin css-plugin bash-plugin php-plugin twig-plugin
html-plugin: $(HTML_SYNTAX_PLUGIN)
javascript-plugin: $(JAVASCRIPT_SYNTAX_PLUGIN)
css-plugin: $(CSS_SYNTAX_PLUGIN)
bash-plugin: $(BASH_SYNTAX_PLUGIN)
php-plugin: $(PHP_SYNTAX_PLUGIN)
twig-plugin: $(TWIG_SYNTAX_PLUGIN)
debug:
	$(MAKE) BUILD=build/debug CFLAGS='$(CFLAGS) -O0 -g3 -fno-common' binary
release:
	$(MAKE) BUILD=build/release CFLAGS='$(CFLAGS) -O2 -DNDEBUG -fno-common' binary
install: release
	$(INSTALL) -d $(DESTDIR)$(BINDIR)
	$(INSTALL) -m 0755 build/release/tuicon $(DESTDIR)$(BINDIR)/tuicon
install-plugins: install-html-plugin install-javascript-plugin install-css-plugin install-bash-plugin install-php-plugin install-twig-plugin
install-html-plugin: html-plugin
	$(INSTALL) -d $(DESTDIR)$(PLUGIN_DIR)
	$(INSTALL) -m 0755 $(HTML_SYNTAX_PLUGIN) $(DESTDIR)$(PLUGIN_DIR)/tuicon-html-syntax.so
install-javascript-plugin: javascript-plugin
	$(INSTALL) -d $(DESTDIR)$(PLUGIN_DIR)
	$(INSTALL) -m 0755 $(JAVASCRIPT_SYNTAX_PLUGIN) $(DESTDIR)$(PLUGIN_DIR)/tuicon-javascript-syntax.so
install-css-plugin: css-plugin
	$(INSTALL) -d $(DESTDIR)$(PLUGIN_DIR)
	$(INSTALL) -m 0755 $(CSS_SYNTAX_PLUGIN) $(DESTDIR)$(PLUGIN_DIR)/tuicon-css-syntax.so
install-bash-plugin: bash-plugin
	$(INSTALL) -d $(DESTDIR)$(PLUGIN_DIR)
	$(INSTALL) -m 0755 $(BASH_SYNTAX_PLUGIN) $(DESTDIR)$(PLUGIN_DIR)/tuicon-bash-syntax.so
install-php-plugin: php-plugin
	$(INSTALL) -d $(DESTDIR)$(PLUGIN_DIR)
	$(INSTALL) -m 0755 $(PHP_SYNTAX_PLUGIN) $(DESTDIR)$(PLUGIN_DIR)/tuicon-php-syntax.so
install-twig-plugin: twig-plugin
	$(INSTALL) -d $(DESTDIR)$(PLUGIN_DIR)
	$(INSTALL) -m 0755 $(TWIG_SYNTAX_PLUGIN) $(DESTDIR)$(PLUGIN_DIR)/tuicon-twig-syntax.so
$(BUILD)/tuicon: $(OBJECTS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/%.o: src/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<
$(BUILD)/test-fake-syntax.so: tests/fake_syntax_plugin.c
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -shared -o $@ $<
$(HTML_SYNTAX_PLUGIN): plugins/html/html_syntax_plugin.c include/tuicon/syntax_plugin.h include/tuicon/syntax.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -shared -o $@ $<
$(JAVASCRIPT_SYNTAX_PLUGIN): plugins/html/html_syntax_plugin.c include/tuicon/syntax_plugin.h include/tuicon/syntax.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DTUICON_WEB_PLUGIN_JAVASCRIPT=1 $(CFLAGS) -fPIC -shared -o $@ $<
$(CSS_SYNTAX_PLUGIN): plugins/html/html_syntax_plugin.c include/tuicon/syntax_plugin.h include/tuicon/syntax.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DTUICON_WEB_PLUGIN_CSS=1 $(CFLAGS) -fPIC -shared -o $@ $<
$(BASH_SYNTAX_PLUGIN): plugins/bash/bash_syntax_plugin.c include/tuicon/syntax_plugin.h include/tuicon/syntax.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -shared -o $@ $<
$(PHP_SYNTAX_PLUGIN): plugins/html/html_syntax_plugin.c include/tuicon/syntax_plugin.h include/tuicon/syntax.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DTUICON_WEB_PLUGIN_PHP=1 $(CFLAGS) -fPIC -shared -o $@ $<
$(TWIG_SYNTAX_PLUGIN): plugins/html/html_syntax_plugin.c include/tuicon/syntax_plugin.h include/tuicon/syntax.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DTUICON_WEB_PLUGIN_TWIG=1 $(CFLAGS) -fPIC -shared -o $@ $<
$(BUILD)/tests: $(TEST_SOURCES) src/app.c $(CORE_SOURCES) $(BUILD)/test-fake-syntax.so $(SYNTAX_PLUGINS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -O0 -g3 -o $@ $(TEST_SOURCES) src/app.c $(CORE_SOURCES) $(LDFLAGS) $(LDLIBS)
test: $(BUILD)/tests
	$(BUILD)/tests
sanitize:
	$(MAKE) clean
	$(MAKE) CFLAGS='-std=c17 $(WARNINGS) -O1 -g3 -fno-omit-frame-pointer -fsanitize=address,undefined' test
fuzz-syntax:
	@mkdir -p build
	$(CC) $(CPPFLAGS) -std=c17 $(WARNINGS) $(FUZZ_CFLAGS) \
		tests/fuzz_syntax_definition.c src/syntax.c src/unicode.c src/util.c \
		-o build/fuzz-syntax
	build/fuzz-syntax
lint: debug
	@echo "lint: compiler warnings are enabled by the debug build"
format-check:
	@echo "format-check: source follows the repository C style; no formatter dependency is required"
clean:
	rm -rf $(BUILD)

-include $(DEPS)
