#include "tuicon/app.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static void tuicon_cli_error(char *error, size_t capacity, const char *message) {
    if (error != NULL && capacity > 0U) (void)snprintf(error, capacity, "%s", message);
}

static bool tuicon_cli_unsigned(const char *text, unsigned *value) {
    unsigned result = 0U;
    size_t index;
    if (text == NULL || value == NULL || text[0] == '\0') return false;
    for (index = 0U; text[index] != '\0'; index++) {
        unsigned digit;
        if (text[index] < '0' || text[index] > '9') return false;
        digit = (unsigned)(text[index] - '0');
        if (result > (UINT_MAX - digit) / 10U) return false;
        result = result * 10U + digit;
    }
    *value = result;
    return true;
}

static bool tuicon_cli_boolean(const char *text, bool *value) {
    if (text == NULL || value == NULL) return false;
    if (strcmp(text, "on") == 0 || strcmp(text, "true") == 0 || strcmp(text, "1") == 0) {
        *value = true; return true;
    }
    if (strcmp(text, "off") == 0 || strcmp(text, "false") == 0 || strcmp(text, "0") == 0) {
        *value = false; return true;
    }
    return false;
}

static bool tuicon_cli_value(int argc, const char *const argv[], int *index, const char **value,
                             char *error, size_t error_capacity) {
    if (index == NULL || value == NULL || *index + 1 >= argc) {
        tuicon_cli_error(error, error_capacity, "Option requires a value.");
        return false;
    }
    *value = argv[++*index];
    return true;
}

static bool tuicon_cli_copy(char *destination, size_t capacity, const char *source) {
    size_t length;
    if (destination == NULL || source == NULL || source[0] == '\0') return false;
    length = strlen(source);
    if (length >= capacity) return false;
    memcpy(destination, source, length + 1U);
    return true;
}

static bool tuicon_cli_add_startup(TuiconAppOptions *options, TuiconStartupKind kind,
                                   const char *value, char *error, size_t error_capacity) {
    TuiconStartupItem *item;
    if (options->startup_count >= TUICON_STARTUP_PATH_CAPACITY) {
        tuicon_cli_error(error, error_capacity, "At most 32 startup tabs may be specified.");
        return false;
    }
    item = &options->startup[options->startup_count];
    if (!tuicon_cli_copy(item->value, sizeof(item->value), value)) {
        tuicon_cli_error(error, error_capacity, "Startup value is empty or too long.");
        return false;
    }
    item->kind = kind; options->startup_count++;
    if (kind == TUICON_STARTUP_DEVICE) {
        if (strlen(value) >= TUICON_SERIAL_PATH_CAPACITY) {
            options->startup_count--;
            tuicon_cli_error(error, error_capacity, "Serial device path is too long.");
            return false;
        }
        if (!options->connect_on_start) {
            (void)tuicon_cli_copy(options->device, sizeof(options->device), value);
        }
        options->connect_on_start = true;
    }
    return true;
}

static bool tuicon_cli_add_plugin_path(char paths[][TUICON_FILE_PATH_CAPACITY],
                                       size_t *count, const char *value,
                                       char *error, size_t error_capacity) {
    if (*count >= TUICON_PLUGIN_PATH_CAPACITY) {
        tuicon_cli_error(error, error_capacity, "At most 16 syntax paths may be specified.");
        return false;
    }
    if (!tuicon_cli_copy(paths[*count], TUICON_FILE_PATH_CAPACITY, value)) {
        tuicon_cli_error(error, error_capacity, "Syntax path is empty or too long.");
        return false;
    }
    (*count)++;
    return true;
}

static TuiconStartupKind tuicon_cli_classify_operand(const char *argument) {
    struct stat status;
    if (strncmp(argument, "/dev/tty", 8U) == 0 || tuicon_file_is_tty_device(argument)) {
        return TUICON_STARTUP_DEVICE;
    }
    if (stat(argument, &status) == 0 && S_ISREG(status.st_mode)) return TUICON_STARTUP_FILE;
    if (tuicon_file_is_path_like(argument)) return TUICON_STARTUP_FILE;
    return TUICON_STARTUP_TEXT;
}

static bool tuicon_cli_append_literal(char literal[TUICON_FILE_PATH_CAPACITY],
                                      size_t *literal_length, const char *argument,
                                      char *error, size_t error_capacity) {
    size_t length = strlen(argument), separator = *literal_length > 0U ? 1U : 0U;
    if (*literal_length > TUICON_FILE_PATH_CAPACITY - 1U ||
        separator + length > TUICON_FILE_PATH_CAPACITY - 1U - *literal_length) {
        tuicon_cli_error(error, error_capacity, "Direct text exceeds the 4095-byte CLI limit.");
        return false;
    }
    if (separator != 0U) literal[(*literal_length)++] = ' ';
    memcpy(literal + *literal_length, argument, length);
    *literal_length += length; literal[*literal_length] = '\0';
    return true;
}

bool tuicon_app_parse_options(int argc, const char *const argv[], TuiconAppOptions *options,
                              char *error, size_t error_capacity) {
    char literal[TUICON_FILE_PATH_CAPACITY] = { 0 };
    size_t literal_length = 0U;
    bool positional_only = false;
    int index;
    if (options == NULL || argc < 1 || argv == NULL) {
        tuicon_cli_error(error, error_capacity, "Invalid command line.");
        return false;
    }
    memset(options, 0, sizeof(*options));
    tuicon_serial_config_default(&options->serial_config);
    options->cursor_style = TUICON_CURSOR_BLOCK;
    (void)snprintf(options->encoding, sizeof(options->encoding), "auto");
    for (index = 1; index < argc; index++) {
        const char *argument = argv[index];
        const char *value;
        unsigned number;
        if (!positional_only && strcmp(argument, "--") == 0) { positional_only = true; continue; }
        if (!positional_only && (strcmp(argument, "-h") == 0 || strcmp(argument, "--help") == 0)) {
            options->show_help = true; continue;
        }
        if (!positional_only && strcmp(argument, "--version") == 0) {
            options->show_version = true; continue;
        }
        if (!positional_only && (strcmp(argument, "-d") == 0 || strcmp(argument, "--device") == 0)) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity) ||
                !tuicon_cli_add_startup(options, TUICON_STARTUP_DEVICE, value, error, error_capacity)) {
                return false;
            }
            continue;
        }
        if (!positional_only && strcmp(argument, "--file") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity) ||
                !tuicon_cli_add_startup(options, TUICON_STARTUP_FILE, value, error, error_capacity)) {
                return false;
            }
            continue;
        }
        if (!positional_only && strcmp(argument, "--text") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity) ||
                !tuicon_cli_add_startup(options, TUICON_STARTUP_TEXT, value, error, error_capacity)) {
                return false;
            }
            continue;
        }
        if (!positional_only && strcmp(argument, "--encoding") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity) ||
                !tuicon_cli_copy(options->encoding, sizeof(options->encoding), value)) {
                tuicon_cli_error(error, error_capacity, "Encoding name is empty or too long.");
                return false;
            }
            continue;
        }
        if (!positional_only && strcmp(argument, "--syntax-definition") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity) ||
                !tuicon_cli_add_plugin_path(options->syntax_definitions,
                                            &options->syntax_definition_count, value,
                                            error, error_capacity)) return false;
            continue;
        }
        if (!positional_only && strcmp(argument, "--syntax-plugin") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity) ||
                !tuicon_cli_add_plugin_path(options->syntax_plugins,
                                            &options->syntax_plugin_count, value,
                                            error, error_capacity)) return false;
            continue;
        }
        if (!positional_only && (strcmp(argument, "-b") == 0 || strcmp(argument, "--baud") == 0)) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity) ||
                !tuicon_cli_unsigned(value, &number)) {
                tuicon_cli_error(error, error_capacity, "Baud rate must be an unsigned decimal number.");
                return false;
            }
            options->serial_config.baud_rate = number; continue;
        }
        if (!positional_only && strcmp(argument, "--data-bits") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity) ||
                !tuicon_cli_unsigned(value, &number) || number < 5U || number > 8U) {
                tuicon_cli_error(error, error_capacity, "Data bits must be 5, 6, 7, or 8.");
                return false;
            }
            options->serial_config.data_bits = number; continue;
        }
        if (!positional_only && strcmp(argument, "--stop-bits") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity) ||
                !tuicon_cli_unsigned(value, &number) || (number != 1U && number != 2U)) {
                tuicon_cli_error(error, error_capacity, "Stop bits must be 1 or 2.");
                return false;
            }
            options->serial_config.stop_bits = number; continue;
        }
        if (!positional_only && strcmp(argument, "--parity") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity)) return false;
            if (strcmp(value, "none") == 0) options->serial_config.parity = TUICON_PARITY_NONE;
            else if (strcmp(value, "even") == 0) options->serial_config.parity = TUICON_PARITY_EVEN;
            else if (strcmp(value, "odd") == 0) options->serial_config.parity = TUICON_PARITY_ODD;
            else {
                tuicon_cli_error(error, error_capacity, "Parity must be none, even, or odd.");
                return false;
            }
            continue;
        }
        if (!positional_only && strcmp(argument, "--flow") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity)) return false;
            if (strcmp(value, "none") == 0) options->serial_config.flow_control = TUICON_FLOW_NONE;
            else if (strcmp(value, "software") == 0) options->serial_config.flow_control = TUICON_FLOW_SOFTWARE;
            else if (strcmp(value, "hardware") == 0) options->serial_config.flow_control = TUICON_FLOW_HARDWARE;
            else {
                tuicon_cli_error(error, error_capacity, "Flow control must be none, software, or hardware.");
                return false;
            }
            continue;
        }
        if (!positional_only && (strcmp(argument, "--dtr") == 0 || strcmp(argument, "--rts") == 0)) {
            bool enabled;
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity) ||
                !tuicon_cli_boolean(value, &enabled)) {
                tuicon_cli_error(error, error_capacity, "DTR and RTS values must be on or off.");
                return false;
            }
            if (strcmp(argument, "--dtr") == 0) options->serial_config.dtr = enabled;
            else options->serial_config.rts = enabled;
            continue;
        }
        if (!positional_only && strcmp(argument, "--cursor") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error, error_capacity)) return false;
            if (strcmp(value, "block") == 0) options->cursor_style = TUICON_CURSOR_BLOCK;
            else if (strcmp(value, "underline") == 0) options->cursor_style = TUICON_CURSOR_UNDERLINE;
            else {
                tuicon_cli_error(error, error_capacity, "Cursor must be block or underline.");
                return false;
            }
            continue;
        }
        if (!positional_only && strcmp(argument, "--osc52") == 0) {
            if (!tuicon_cli_value(argc, argv, &index, &value, error,
                                  error_capacity) ||
                !tuicon_cli_boolean(value, &options->osc52_enabled)) {
                tuicon_cli_error(error, error_capacity,
                                 "OSC52 must be on or off.");
                return false;
            }
            continue;
        }
        if (!positional_only && argument[0] == '-') {
            if (error != NULL && error_capacity > 0U) {
                (void)snprintf(error, error_capacity, "Unknown option: %s", argument);
            }
            return false;
        }
        {
            TuiconStartupKind kind = tuicon_cli_classify_operand(argument);
            if (kind == TUICON_STARTUP_TEXT) {
                if (!tuicon_cli_append_literal(literal, &literal_length, argument,
                                               error, error_capacity)) return false;
            } else if (!tuicon_cli_add_startup(options, kind, argument, error, error_capacity)) {
                return false;
            }
        }
    }
    if (literal_length > 0U &&
        !tuicon_cli_add_startup(options, TUICON_STARTUP_TEXT, literal, error, error_capacity)) return false;
    if (options->show_help || options->show_version) return true;
    if (!tuicon_serial_config_valid(&options->serial_config)) {
        tuicon_cli_error(error, error_capacity, "Unsupported serial line configuration.");
        return false;
    }
    return true;
}

void tuicon_app_print_usage(const char *program, FILE *stream) {
    const char *name = program != NULL && program[0] != '\0' ? program : "tuicon";
    FILE *output = stream != NULL ? stream : stdout;
    (void)fprintf(output,
                  "Usage: %s [options] [file|device|text ...]\n"
                  "\n"
                  "      --file PATH         Open PATH in text/HEX editor (repeatable)\n"
                  "      --text TEXT         Open literal text in an unsaved tab (repeatable)\n"
                  "      --encoding NAME     Encoding for ambiguous text files\n"
                  "      --syntax-definition PATH  Load declarative syntax definition\n"
                  "      --syntax-plugin PATH      Request native syntax plugin\n"
                  "  -d, --device PATH       Open serial PATH immediately (repeatable)\n"
                  "  -b, --baud RATE         Set baud rate (default: 115200)\n"
                  "      --data-bits N        5, 6, 7, or 8\n"
                  "      --stop-bits N        1 or 2\n"
                  "      --parity MODE        none, even, or odd\n"
                  "      --flow MODE          none, software, or hardware\n"
                  "      --dtr STATE          on or off\n"
                  "      --rts STATE          on or off\n"
                  "      --cursor STYLE       block or underline\n"
                  "      --osc52 STATE        terminal clipboard copy, on or off (default: off)\n"
                  "  -h, --help               Show this help\n"
                  "      --version            Show the version\n",
                  name);
}
