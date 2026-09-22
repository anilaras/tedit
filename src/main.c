#include "tuicon/app.h"

#include <stdlib.h>
#ifdef _WIN32
#include "windows_internal.h"
#endif

static int tuicon_main(int argc, const char *const argv[]) {
    TuiconAppOptions options;
    char error[TUICON_APP_ERROR_CAPACITY];
    if (!tuicon_app_parse_options(argc, argv, &options, error, sizeof(error))) {
        (void)fprintf(stderr, "%s\n\n", error);
        tuicon_app_print_usage(argv[0], stderr);
        return 2;
    }
    if (options.show_help) { tuicon_app_print_usage(argv[0], stdout); return 0; }
    if (options.show_version) { (void)puts("tuicon 0.1.0"); return 0; }
    return tuicon_app_run(&options);
}

#ifdef _WIN32
int wmain(int argc, wchar_t *argv[]);
int wmain(int argc, wchar_t *argv[]) {
    char **utf8 = calloc((size_t)argc + 1U, sizeof(*utf8));
    int index, result = 1;
    if (utf8 == NULL) return 1;
    for (index = 0; index < argc; index++) {
        utf8[index] = tuicon_windows_utf8(argv[index]);
        if (utf8[index] == NULL) goto cleanup;
    }
    result = tuicon_main(argc, (const char *const *)utf8);
cleanup:
    for (index = 0; index < argc; index++) free(utf8[index]);
    free(utf8);
    return result;
}
#else
int main(int argc, char *argv[]) {
    return tuicon_main(argc, (const char *const *)argv);
}
#endif
