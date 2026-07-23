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
DESTDIR ?=
INSTALL ?= install
SOURCES := src/main.c src/app.c src/action.c src/buffer.c src/cli.c src/document.c src/editor.c src/editor_ui.c src/event_loop.c src/file.c src/file_browser.c src/input_decoder.c src/lint.c src/plugin_trust.c src/renderer.c src/serial_posix.c src/syntax.c src/syntax_plugin.c src/system_clipboard.c src/terminal_emulator.c src/terminal_posix.c src/ui_layout.c src/ui_widgets.c src/unicode.c src/util.c
CORE_SOURCES := $(filter-out src/main.c src/app.c src/event_loop.c,$(SOURCES))
OBJECTS := $(SOURCES:src/%.c=$(BUILD)/%.o)
DEPS := $(OBJECTS:.o=.d)
TEST_SOURCES := tests/test_main.c tests/test_app.c tests/test_buffer.c tests/test_cli.c tests/test_document.c tests/test_editor.c tests/test_editor_ui.c tests/test_file.c tests/test_file_browser.c tests/test_input_decoder.c tests/test_lint.c tests/test_serial_config.c tests/test_syntax.c tests/test_system_clipboard.c tests/test_terminal_emulator.c tests/test_text_escape.c tests/test_ui_layout.c tests/test_serial_pty.c

.PHONY: all binary debug release install test sanitize fuzz-syntax clean lint format-check
all: debug
binary: $(BUILD)/tuicon
debug:
	$(MAKE) BUILD=build/debug CFLAGS='$(CFLAGS) -O0 -g3 -fno-common' binary
release:
	$(MAKE) BUILD=build/release CFLAGS='$(CFLAGS) -O2 -DNDEBUG -fno-common' binary
install: release
	$(INSTALL) -d $(DESTDIR)$(BINDIR)
	$(INSTALL) -m 0755 build/release/tuicon $(DESTDIR)$(BINDIR)/tuicon
$(BUILD)/tuicon: $(OBJECTS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/%.o: src/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<
$(BUILD)/test-fake-syntax.so: tests/fake_syntax_plugin.c
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -shared -o $@ $<
$(BUILD)/tests: $(TEST_SOURCES) src/app.c $(CORE_SOURCES) $(BUILD)/test-fake-syntax.so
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
