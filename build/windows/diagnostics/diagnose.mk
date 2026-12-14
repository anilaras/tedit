include Makefile
TEST_SOURCES := $(subst tests/test_file.c,build/windows/diagnostics/test_file.c,$(TEST_SOURCES))
TEST_SOURCES := $(subst tests/test_plugin_trust.c,build/windows/diagnostics/test_plugin_trust.c,$(TEST_SOURCES))
TEST_SOURCES := $(subst tests/test_serial_pty.c,build/windows/diagnostics/test_serial_pty.c,$(TEST_SOURCES))
