#include "tuicon/app.h"

int main(int argc, char *argv[]) {
    TuiconAppOptions options;
    char error[TUICON_APP_ERROR_CAPACITY];
    const char *arguments[argc > 0 ? argc : 1];
    int index;
    for (index = 0; index < argc; index++) arguments[index] = argv[index];
    if (!tuicon_app_parse_options(argc, arguments, &options, error, sizeof(error))) {
        (void)fprintf(stderr, "%s\n\n", error);
        tuicon_app_print_usage(argv[0], stderr);
        return 2;
    }
    if (options.show_help) { tuicon_app_print_usage(argv[0], stdout); return 0; }
    if (options.show_version) { (void)puts("tuicon 0.1.0"); return 0; }
    return tuicon_app_run(&options);
}
