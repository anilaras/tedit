#include "tedit/app.h"
#include "tedit/file.h"
#include "tedit/serial.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

bool test_serial_pty(void);

/*
 * Whole-application lifecycle tests: tedit_app_run() runs in a forked child
 * whose stdin/stdout are a pseudo-terminal slave.  The parent drains the
 * master, counts alternate-screen enter/leave sequences, and drives signals.
 */
typedef struct TestAppChild {
    pid_t pid;
    int master;
    int slave;
    int error_fd;
    unsigned enters;
    unsigned leaves;
    char tail[8];
    size_t tail_length;
    char errors[4096];
    size_t error_length;
    int status;
    bool exited;
    bool stopped;
} TestAppChild;

static void test_app_scan(TestAppChild *child, const char *data, size_t length) {
    static const char sequence[] = "\033[?1049";
    char window[sizeof(child->tail) + 4096U];
    size_t used = child->tail_length, index;
    if (length > 4096U) length = 4096U;
    memcpy(window, child->tail, child->tail_length);
    memcpy(window + used, data, length);
    used += length;
    for (index = 0U; index + sizeof(sequence) <= used; index++) {
        if (memcmp(window + index, sequence, sizeof(sequence) - 1U) != 0) continue;
        if (window[index + sizeof(sequence) - 1U] == 'h') child->enters++;
        else if (window[index + sizeof(sequence) - 1U] == 'l') child->leaves++;
    }
    child->tail_length = used < sizeof(sequence) - 1U ? used : sizeof(sequence) - 1U;
    memmove(child->tail, window + used - child->tail_length, child->tail_length);
}

static void test_app_pump(TestAppChild *child, int timeout_ms) {
    struct pollfd fds[2];
    nfds_t count = 0U;
    char data[4096];
    ssize_t received;
    if (child->master >= 0) fds[count++] = (struct pollfd){ .fd = child->master, .events = POLLIN, .revents = 0 };
    if (child->error_fd >= 0) fds[count++] = (struct pollfd){ .fd = child->error_fd, .events = POLLIN, .revents = 0 };
    (void)poll(fds, count, timeout_ms);
    if (child->master >= 0) {
        while ((received = read(child->master, data, sizeof(data))) > 0) test_app_scan(child, data, (size_t)received);
    }
    if (child->error_fd >= 0) {
        while ((received = read(child->error_fd, data, sizeof(data))) > 0) {
            size_t keep = sizeof(child->errors) - 1U - child->error_length;
            if ((size_t)received < keep) keep = (size_t)received;
            memcpy(child->errors + child->error_length, data, keep);
            child->error_length += keep; child->errors[child->error_length] = '\0';
        }
    }
    if (child->pid > 0 && !child->exited) {
        int status;
        pid_t result = waitpid(child->pid, &status, WNOHANG | WUNTRACED);
        if (result == child->pid && WIFSTOPPED(status)) child->stopped = true;
        else if (result == child->pid) { child->exited = true; child->status = status; }
    }
}

/* Pumps until *counter reaches target (or the child exits); about 5 s at most. */
static bool test_app_wait_count(TestAppChild *child, const unsigned *counter, unsigned target) {
    unsigned attempts;
    for (attempts = 0U; attempts < 250U && *counter < target && !child->exited; attempts++) test_app_pump(child, 20);
    return *counter >= target;
}

static bool test_app_wait_flag(TestAppChild *child, const bool *flag) {
    unsigned attempts;
    for (attempts = 0U; attempts < 250U && !*flag; attempts++) test_app_pump(child, 20);
    return *flag;
}

static bool test_app_start(TestAppChild *child, const char *home, const char *text) {
    const char *argv[] = { "tedit", "--text", text };
    char state[512], config[512];
    const char *name;
    int errors[2];
    memset(child, 0, sizeof(*child));
    child->pid = -1; child->master = -1; child->slave = -1; child->error_fd = -1;
    if (snprintf(state, sizeof(state), "%s/state", home) <= 0 ||
        snprintf(config, sizeof(config), "%s/config", home) <= 0) return false;
    child->master = posix_openpt(O_RDWR | O_NOCTTY);
    if (child->master < 0 || grantpt(child->master) != 0 || unlockpt(child->master) != 0 ||
        (name = ptsname(child->master)) == NULL) return false;
    child->slave = open(name, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (child->slave < 0) return false;
    {
        struct winsize size;
        memset(&size, 0, sizeof(size)); size.ws_row = 24; size.ws_col = 80;
        (void)ioctl(child->master, TIOCSWINSZ, &size);
    }
    if (pipe(errors) != 0) return false;
    (void)fflush(stdout); (void)fflush(stderr);
    child->pid = fork();
    if (child->pid == 0) {
        TeditAppOptions options;
        char error[TEDIT_APP_ERROR_CAPACITY];
        if (dup2(child->slave, STDIN_FILENO) < 0 || dup2(child->slave, STDOUT_FILENO) < 0 ||
            dup2(errors[1], STDERR_FILENO) < 0) _exit(90);
        (void)close(child->master); (void)close(child->slave);
        (void)close(errors[0]); (void)close(errors[1]);
        if (setenv("HOME", home, 1) != 0 || setenv("XDG_STATE_HOME", state, 1) != 0 ||
            setenv("XDG_CONFIG_HOME", config, 1) != 0) _exit(91);
        if (!tedit_app_parse_options(3, argv, &options, error, sizeof(error))) _exit(92);
        _exit(tedit_app_run(&options));
    }
    (void)close(errors[1]);
    child->error_fd = errors[0];
    if (child->pid < 0) return false;
    (void)fcntl(child->error_fd, F_SETFL, fcntl(child->error_fd, F_GETFL, 0) | O_NONBLOCK);
    (void)fcntl(child->master, F_SETFL, fcntl(child->master, F_GETFL, 0) | O_NONBLOCK);
    return test_app_wait_count(child, &child->enters, 1U);
}

static void test_app_finish(TestAppChild *child) {
    if (child->pid > 0 && !child->exited) {
        int status;
        (void)kill(child->pid, SIGKILL);
        while (waitpid(child->pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
    if (child->master >= 0) (void)close(child->master);
    if (child->slave >= 0) (void)close(child->slave);
    if (child->error_fd >= 0) (void)close(child->error_fd);
    child->pid = -1; child->master = -1; child->slave = -1; child->error_fd = -1;
}

static int test_app_remove_entry(const char *path, const struct stat *status, int type, struct FTW *walk) {
    (void)status; (void)type; (void)walk;
    return remove(path);
}

static void test_app_remove_tree(const char *path) {
    (void)nftw(path, test_app_remove_entry, 16, FTW_DEPTH | FTW_PHYS);
}

/* Exactly one private recovery file with the expected bytes must exist. */
static bool test_app_recovery_matches(const char *home, const char *expected) {
    char directory[512], path[1024], data[256];
    struct stat status;
    struct dirent *entry;
    DIR *listing;
    size_t found = 0U;
    bool ok = true;
    if (snprintf(directory, sizeof(directory), "%s/state/tedit/recovery", home) <= 0 ||
        lstat(directory, &status) != 0 || !S_ISDIR(status.st_mode) || (status.st_mode & 0777U) != 0700U) {
        return false;
    }
    listing = opendir(directory);
    if (listing == NULL) return false;
    while ((entry = readdir(listing)) != NULL) {
        ssize_t length;
        int fd;
        if (entry->d_name[0] == '.') continue;
        found++;
        if (strncmp(entry->d_name, "untitled.", 9U) != 0 ||
            strstr(entry->d_name, ".tedit-recovery") == NULL ||
            snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name) <= 0 ||
            lstat(path, &status) != 0 || !S_ISREG(status.st_mode) || (status.st_mode & 0777U) != 0600U) {
            ok = false; continue;
        }
        fd = open(path, O_RDONLY | O_CLOEXEC);
        length = fd >= 0 ? read(fd, data, sizeof(data)) : -1;
        if (fd >= 0) (void)close(fd);
        if (length != (ssize_t)strlen(expected) || memcmp(data, expected, (size_t)length) != 0) ok = false;
    }
    (void)closedir(listing);
    return ok && found == 1U;
}

/* Capture logs: safe open (0600, no symlink, no FIFO) and complete HEX records. */
static bool test_capture_log(void) {
    char directory[] = "/tmp/tedit-capture-XXXXXX";
    char path[256], link_path[256], fifo_path[256], text[16384];
    uint8_t data[4096];
    struct stat status;
    size_t index, tokens = 0U, lines = 0U;
    ssize_t count;
    int fd = -1;
    bool ok = false;
    if (mkdtemp(directory) == NULL) return false;
    (void)snprintf(path, sizeof(path), "%s/capture.log", directory);
    (void)snprintf(link_path, sizeof(link_path), "%s/link.log", directory);
    (void)snprintf(fifo_path, sizeof(fifo_path), "%s/fifo.log", directory);
    for (index = 0U; index < sizeof(data); index++) data[index] = (uint8_t)index;
    if (symlink(path, link_path) != 0 || mkfifo(fifo_path, 0600) != 0 ||
        tedit_app_capture_log_open(link_path) >= 0 || tedit_app_capture_log_open(fifo_path) >= 0 ||
        lstat(path, &status) == 0) goto done;
    fd = tedit_app_capture_log_open(path);
    if (fd < 0 || fstat(fd, &status) != 0 || (status.st_mode & 0777U) != 0600U ||
        (fcntl(fd, F_GETFL) & O_NONBLOCK) != 0 ||
        !tedit_app_capture_log_hex(fd, "RX", data, sizeof(data))) goto done;
    (void)close(fd);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) goto done;
    count = read(fd, text, sizeof(text) - 1U);
    if (count <= 0) goto done;
    text[count] = '\0';
    /* 4096 bytes = 8 lines of "RX " + 512 * "XX " + "\n"; nothing dropped. */
    for (index = 0U; index < (size_t)count; index++) {
        if (text[index] == '\n') lines++;
        if (index > 0U && text[index - 1U] == ' ' && text[index] != '\n') tokens++;
    }
    ok = (size_t)count == 8U * 3U + sizeof(data) * 3U + 8U && tokens == sizeof(data) && lines == 8U &&
         strncmp(text, "RX 00 01 02 ", 12U) == 0 && strstr(text, " FF \n") != NULL;
done:
    if (fd >= 0) (void)close(fd);
    (void)unlink(path); (void)unlink(link_path); (void)unlink(fifo_path);
    (void)rmdir(directory);
    return ok;
}

/* SIGTERM with a dirty tab: recovery copy, restored terminal, report on stderr. */
static bool test_app_terminate_writes_recovery(void) {
    char home[] = "/tmp/tedit-app-term-XXXXXX";
    TestAppChild child;
    bool ok = false;
    if (mkdtemp(home) == NULL) return false;
    if (!test_app_start(&child, home, "unsaved by SIGTERM")) goto done;
    test_app_pump(&child, 100);
    if (kill(child.pid, SIGTERM) != 0 || !test_app_wait_flag(&child, &child.exited)) goto done;
    ok = child.leaves >= 1U && WIFEXITED(child.status) && WEXITSTATUS(child.status) == 1 &&
         strstr(child.errors, "were written to") != NULL &&
         test_app_recovery_matches(home, "unsaved by SIGTERM");
done:
    test_app_finish(&child);
    test_app_remove_tree(home);
    return ok;
}

/* Terminal hangup (master closed) must not lose the dirty tab either. */
static bool test_app_hangup_writes_recovery(void) {
    char home[] = "/tmp/tedit-app-hup-XXXXXX";
    TestAppChild child;
    bool ok = false;
    if (mkdtemp(home) == NULL) return false;
    if (!test_app_start(&child, home, "unsaved at hangup")) goto done;
    test_app_pump(&child, 100);
    (void)close(child.master); child.master = -1;
    if (!test_app_wait_flag(&child, &child.exited)) goto done;
    ok = WIFEXITED(child.status) && WEXITSTATUS(child.status) == 1 &&
         test_app_recovery_matches(home, "unsaved at hangup");
done:
    test_app_finish(&child);
    test_app_remove_tree(home);
    return ok;
}

static bool test_app_terminal_raw(int fd, bool *raw) {
    struct termios state;
    if (tcgetattr(fd, &state) != 0) return false;
    *raw = (state.c_lflag & (tcflag_t)(ECHO | ICANON)) == 0U;
    return true;
}

/* kill -TSTP restores the terminal before stopping; SIGCONT re-enters raw mode. */
static bool test_app_suspend_and_resume(void) {
    char home[] = "/tmp/tedit-app-tstp-XXXXXX";
    TestAppChild child;
    bool ok = false, raw = false;
    if (mkdtemp(home) == NULL) return false;
    if (!test_app_start(&child, home, "suspend")) goto done;
    test_app_pump(&child, 100);
    if (!test_app_terminal_raw(child.slave, &raw) || !raw) goto done;
    if (kill(child.pid, SIGTSTP) != 0 || !test_app_wait_flag(&child, &child.stopped)) goto done;
    test_app_pump(&child, 50);
    if (child.leaves < 1U || !test_app_terminal_raw(child.slave, &raw) || raw) goto done;
    if (kill(child.pid, SIGCONT) != 0 || !test_app_wait_count(&child, &child.enters, 2U)) goto done;
    test_app_pump(&child, 100);
    if (!test_app_terminal_raw(child.slave, &raw) || !raw) goto done;
    if (kill(child.pid, SIGTERM) != 0 || !test_app_wait_flag(&child, &child.exited)) goto done;
    ok = child.leaves >= 2U && WIFEXITED(child.status);
done:
    test_app_finish(&child);
    test_app_remove_tree(home);
    return ok;
}

typedef struct TestReceive {
    uint8_t data[32];
    size_t length;
} TestReceive;

static void test_serial_pty_receive(void *context, const uint8_t *data, size_t length) {
    TestReceive *received = context;
    if (received == NULL || data == NULL || length > sizeof(received->data) - received->length) return;
    memcpy(received->data + received->length, data, length);
    received->length += length;
}

static bool test_serial_pty_open(int *master, char path[TEDIT_SERIAL_PATH_CAPACITY]) {
    char *slave_name;
    *master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (*master < 0 || grantpt(*master) != 0 || unlockpt(*master) != 0 || (slave_name = ptsname(*master)) == NULL) return false;
    return snprintf(path, TEDIT_SERIAL_PATH_CAPACITY, "%s", slave_name) > 0;
}

bool test_serial_pty(void) {
    int first_master = -1, second_master = -1;
    char first_path[TEDIT_SERIAL_PATH_CAPACITY], second_path[TEDIT_SERIAL_PATH_CAPACITY];
    TeditSerial first, second;
    TeditSerialConfig first_config, second_config;
    uint8_t first_bytes[] = { 0U, 0x1bU, 0xffU, '\r', '\n' };
    uint8_t second_bytes[] = { 't', 'w', 'o' };
    uint8_t received[sizeof(first_bytes)];
    TestReceive first_received = { 0 };
    struct pollfd serial_fds[2];
    bool ok = false;
    memset(&first, 0, sizeof(first)); memset(&second, 0, sizeof(second));
    if (!test_serial_pty_open(&first_master, first_path) || !test_serial_pty_open(&second_master, second_path)) goto cleanup;
    tedit_serial_init(&first); tedit_serial_init(&second);
    tedit_serial_config_default(&first_config); tedit_serial_config_default(&second_config);
    second_config.baud_rate = 9600U; second_config.parity = TEDIT_PARITY_EVEN;
    if (!tedit_serial_open(&first, first_path, &first_config, NULL, 0U) || !tedit_serial_open(&second, second_path, &second_config, NULL, 0U)) goto cleanup;
    if (tedit_buffer_write(&first.rx, first_bytes, sizeof(first_bytes)) != sizeof(first_bytes) ||
        !tedit_serial_queue(&first, first_bytes, sizeof(first_bytes)) ||
        !tedit_serial_open(&first, first_path, &first_config, NULL, 0U) || first.rx.length != 0U ||
        first.tx.length != 0U || first.rx_total != 0U || first.tx_total != 0U) goto cleanup;
    if (second.config.baud_rate != 9600U || second.config.parity != TEDIT_PARITY_EVEN) goto cleanup;
    /* Modem lines are applied on every reconfigure; a pty has none to deassert. */
    if (!tedit_serial_reconfigure(&first, &first_config, NULL, 0U)) goto cleanup;
    /* CLI classification uses metadata only (no open, so no DTR pulse). */
    if (!tedit_file_is_tty_device(first_path) || tedit_file_is_tty_device("/dev/null") ||
        tedit_file_is_tty_device("/") || tedit_file_is_tty_device("/nonexistent/ttyUSB0")) goto cleanup;
    if (write(first_master, first_bytes, sizeof(first_bytes)) != (ssize_t)sizeof(first_bytes) || write(second_master, second_bytes, sizeof(second_bytes)) != (ssize_t)sizeof(second_bytes)) goto cleanup;
    serial_fds[0] = (struct pollfd){ .fd = first.fd, .events = POLLIN, .revents = 0 };
    serial_fds[1] = (struct pollfd){ .fd = second.fd, .events = POLLIN, .revents = 0 };
    if (poll(serial_fds, 2U, 1000) != 2 || !tedit_serial_read_available(&first, test_serial_pty_receive, &first_received, NULL, 0U) || !tedit_serial_read_available(&second, NULL, NULL, NULL, 0U)) goto cleanup;
    if (first.rx.length != sizeof(first_bytes) || second.rx.length != sizeof(second_bytes)) goto cleanup;
    if (first_received.length != sizeof(first_bytes) || memcmp(first_received.data, first_bytes, sizeof(first_bytes)) != 0) goto cleanup;
    if (!tedit_serial_queue(&first, first_bytes, sizeof(first_bytes)) || !tedit_serial_queue(&second, second_bytes, sizeof(second_bytes)) || !tedit_serial_flush(&first, NULL, 0U) || !tedit_serial_flush(&second, NULL, 0U)) goto cleanup;
    { struct pollfd master_fd = { .fd = first_master, .events = POLLIN, .revents = 0 };
      if (poll(&master_fd, 1U, 1000) != 1 || read(first_master, received, sizeof(received)) != (ssize_t)sizeof(first_bytes) || memcmp(first_bytes, received, sizeof(first_bytes)) != 0) goto cleanup; }
    (void)close(first_master); first_master = -1;
    { struct pollfd serial_fd = { .fd = first.fd, .events = POLLIN, .revents = 0 };
      if (poll(&serial_fd, 1U, 1000) <= 0 || (serial_fd.revents & (POLLHUP | POLLERR)) == 0) goto cleanup; }
    if (write(second_master, second_bytes, sizeof(second_bytes)) != (ssize_t)sizeof(second_bytes)) goto cleanup;
    { struct pollfd serial_fd = { .fd = second.fd, .events = POLLIN, .revents = 0 };
      if (poll(&serial_fd, 1U, 1000) != 1 || !tedit_serial_read_available(&second, NULL, NULL, NULL, 0U)) goto cleanup; }
    ok = true;
cleanup:
    if (first_master >= 0) (void)close(first_master);
    if (second_master >= 0) (void)close(second_master);
    tedit_serial_destroy(&first); tedit_serial_destroy(&second);
    if (ok && !test_capture_log()) { (void)printf("pty: capture log failed\n"); ok = false; }
    if (ok && !test_app_terminate_writes_recovery()) { (void)printf("pty: SIGTERM recovery failed\n"); ok = false; }
    if (ok && !test_app_hangup_writes_recovery()) { (void)printf("pty: hangup recovery failed\n"); ok = false; }
    if (ok && !test_app_suspend_and_resume()) { (void)printf("pty: SIGTSTP/SIGCONT failed\n"); ok = false; }
    return ok;
}
