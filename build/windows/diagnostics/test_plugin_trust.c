#include <errno.h>
#include "tuicon/plugin_trust.h"

#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool test_plugin_trust(void);

static bool test_plugin_trust_restore_environment(
    const char *saved_xdg, bool had_xdg) {
    if (had_xdg) return setenv("XDG_CONFIG_HOME", saved_xdg, 1) == 0;
    return unsetenv("XDG_CONFIG_HOME") == 0;
}

bool test_plugin_trust(void) {
    char temporary[] = "/tmp/tuicon-plugin-trust-XXXXXX";
    char directory[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY] = "";
    char trust_path[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY] = "";
    char registry_path[TUICON_SYNTAX_PLUGIN_PATH_CAPACITY] = "";
    char paths[16][TUICON_SYNTAX_PLUGIN_PATH_CAPACITY];
    char error[160];
    const char *current_xdg = getenv("XDG_CONFIG_HOME");
    char *saved_xdg = current_xdg != NULL ? strdup(current_xdg) : NULL;
    bool had_xdg = current_xdg != NULL;
    TuiconSyntaxPluginIdentity first = {
        .device = 11U,
        .inode = 22U,
        .size = 33U,
        .mtime_seconds = 44,
        .mtime_nanoseconds = 55
    };
    TuiconSyntaxPluginIdentity second = {
        .device = 66U,
        .inode = 77U,
        .size = 88U,
        .mtime_seconds = 99,
        .mtime_nanoseconds = 111
    };
    TuiconSyntaxPluginIdentity changed;
    struct stat status;
    size_t count = 0U;
    bool trusted = true;
    bool ok = false;
    int result;
    if (had_xdg && saved_xdg == NULL) return false;
    if (mkdtemp(temporary) == NULL ||
        setenv("XDG_CONFIG_HOME", temporary, 1) != 0) {
        (void)rmdir(temporary);
        free(saved_xdg);
        return false;
    }
    (void)snprintf(
        first.real_path, sizeof(first.real_path),
        "/tmp/tuicon-persistent-first.so");
    (void)snprintf(
        second.real_path, sizeof(second.real_path),
        "/tmp/tuicon-persistent-second.so");
    error[0] = '\0';
    if (!tuicon_plugin_trust_contains(
            &first, &trusted, error, sizeof(error)) ||
        trusted ||
        !tuicon_plugin_registry_list(
            paths, sizeof(paths) / sizeof(paths[0]), &count,
            error, sizeof(error)) ||
        count != 0U ||
        !tuicon_plugin_trust_add(
            &first, error, sizeof(error)) ||
        !tuicon_plugin_trust_contains(
            &first, &trusted, error, sizeof(error)) ||
        !trusted ||
        !tuicon_plugin_registry_add(
            &first, error, sizeof(error)) ||
        !tuicon_plugin_registry_add(
            &first, error, sizeof(error)) ||
        !tuicon_plugin_registry_add(
            &second, error, sizeof(error)) ||
        !tuicon_plugin_registry_list(
            paths, sizeof(paths) / sizeof(paths[0]), &count,
            error, sizeof(error)) ||
        count != 2U ||
        strcmp(paths[0], first.real_path) != 0 ||
        strcmp(paths[1], second.real_path) != 0) {
        goto done;
    }
    changed = first;
    changed.mtime_nanoseconds++;
    if (!tuicon_plugin_trust_contains(
            &changed, &trusted, error, sizeof(error)) ||
        trusted) {
        goto done;
    }
    result = snprintf(
        directory, sizeof(directory), "%s/tuicon", temporary);
    if (result < 0 || (size_t)result >= sizeof(directory)) goto done;
    result = snprintf(
        trust_path, sizeof(trust_path),
        "%s/trusted-plugins", directory);
    if (result < 0 || (size_t)result >= sizeof(trust_path)) goto done;
    result = snprintf(
        registry_path, sizeof(registry_path),
        "%s/enabled-plugins", directory);
    if (result < 0 || (size_t)result >= sizeof(registry_path) ||
        stat(trust_path, &status) != 0 ||
        !S_ISREG(status.st_mode) ||
        (status.st_mode & 0077U) != 0U ||
        stat(registry_path, &status) != 0 ||
        !S_ISREG(status.st_mode) ||
        (status.st_mode & 0077U) != 0U) {
        goto done;
    }
    if (unlink(registry_path) != 0 ||
        symlink(trust_path, registry_path) != 0 ||
        tuicon_plugin_registry_list(
            paths, sizeof(paths) / sizeof(paths[0]), &count,
            error, sizeof(error)) ||
        unlink(registry_path) != 0) {
        goto done;
    }
    {
        static const uint8_t truncated[] = "/tmp/truncated-plugin.so";
        int fd = open(
            registry_path,
            O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW,
            0600);
        if (fd < 0) goto done;
        if (write(fd, truncated, sizeof(truncated) - 1U) !=
            (ssize_t)(sizeof(truncated) - 1U)) {
            (void)close(fd);
            goto done;
        }
        if (close(fd) != 0) goto done;
        if (tuicon_plugin_registry_list(
                paths, sizeof(paths) / sizeof(paths[0]), &count,
                error, sizeof(error))) {
            goto done;
        }
    }
    ok = true;
done:
    (void)unlink(registry_path);
    (void)unlink(trust_path);
    (void)rmdir(directory);
    (void)rmdir(temporary);
    if (!test_plugin_trust_restore_environment(
            saved_xdg, had_xdg)) {
        ok = false;
    }
    free(saved_xdg);
    return ok;
}
