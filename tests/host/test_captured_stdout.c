/*
 * SHELL-02: fd 1 of a captured run. Shipped and compiled here: the loader's
 * captured_stdout.c, the shell's shell_fd_guard.c, captured_state.c (incl. the
 * reclaim loop supervisor.c calls). Modelled, not shipped: ESP-IDF's global
 * lowest-free fd table (devfs/tmpfs capacities, injectable open failures), the
 * supervisor's fd tracking and enter/leave ordering (test_body), shell_cmds.c's
 * file_sink (a copy), and loader.c's acquire/stack-guard wrappers, which need
 * FreeRTOS and cannot be compiled on the host: they return before
 * stdout_run_*() is reached, which test_refused_run_leaves_fd1 shows leaves fd 1
 * alone.
 */

#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "duneos/captured_state.h"
#include "duneos/shellpipe.h"
#include "tassert.h"

typedef int esp_err_t;
#define ESP_OK                  0
#define ESP_FAIL                (-1)
#define ESP_ERR_NO_MEM          0x101
#define ESP_ERR_INVALID_STATE   0x103
#define ESP_ERR_NOT_SUPPORTED   0x106

typedef void *osal_mutex_t;
static osal_mutex_t osal_mutex_create(void) { static int m; return &m; }
static int osal_mutex_lock(osal_mutex_t m)   { (void)m; return 0; }
static int osal_mutex_unlock(osal_mutex_t m) { (void)m; return 0; }

#define DUNEOS_SHELLPIPE_IOC_PROBE 0x5350

#define TAG "test"
#define klog_e(tag, ...) do { (void)(tag); s_klog_e++; } while (0)
#define klog_w(tag, ...) do { (void)(tag); s_klog_w++; } while (0)
static int s_klog_e, s_klog_w;
static bool s_stdout_bound;
static bool s_fd1_closable;

/* ----- the fd table ------------------------------------------------------ */

#define NFDS        64
#define TMPFS_FILES 8

enum kind { K_NONE, K_CONSOLE, K_NULL, K_SHELLPIPE, K_TMP, K_FOREIGN };

static enum kind s_kind[NFDS];
static int       s_file_of[NFDS];
static size_t    s_file_bytes[TMPFS_FILES];
static size_t    s_console_bytes;
static uint64_t  s_mask;               /* the slot's tracked fds, supervisor.c */
static int       s_devfs_cap, s_tmpfs_cap;
static int       s_fail_shellpipe_opens, s_fail_null_opens;
static bool      s_steal_on_close1;
static int       s_loader_closes;
static duneos_captured_state_t s_cap;

static duneos_shell_sink_fn s_sink;
static void                *s_sink_ctx;

void duneos_shellpipe_set_sink(duneos_shell_sink_fn sink, void *ctx)
{
    s_sink = sink;
    s_sink_ctx = ctx;
}

static int count_kind(enum kind k)
{
    int n = 0;
    for (int i = 0; i < NFDS; i++) n += s_kind[i] == k;
    return n;
}

static int occupied(void)
{
    int n = 0;
    for (int i = 0; i < NFDS; i++) n += s_kind[i] != K_NONE;
    return n;
}

static int devfs_used(void)
{
    return count_kind(K_NULL) + count_kind(K_SHELLPIPE) + count_kind(K_CONSOLE);
}

static int lowest_free(void)
{
    for (int i = 0; i < NFDS; i++) if (s_kind[i] == K_NONE) return i;
    return -1;
}

static void boot(void)
{
    memset(s_kind, 0, sizeof(s_kind));
    memset(s_file_of, 0, sizeof(s_file_of));
    memset(s_file_bytes, 0, sizeof(s_file_bytes));
    memset(&s_cap, 0, sizeof(s_cap));
    s_console_bytes = 0;
    s_mask = 0;
    s_devfs_cap = 32;
    s_tmpfs_cap = 16;
    s_fail_shellpipe_opens = s_fail_null_opens = 0;
    s_steal_on_close1 = false;
    s_loader_closes = 0;
    s_stdout_bound = false;
    s_fd1_closable = true;
    s_sink = NULL;
    s_klog_e = s_klog_w = 0;
    s_kind[0] = s_kind[1] = s_kind[2] = K_CONSOLE;
}

static int raw_open(const char *path, int flags, ...)
{
    (void)flags;
    enum kind k;
    int file = 0;
    if (!strcmp(path, "/dev/null")) {
        if (s_fail_null_opens > 0) { s_fail_null_opens--; errno = EMFILE; return -1; }
        k = K_NULL;
    } else if (!strcmp(path, "/dev/shellpipe")) {
        if (s_fail_shellpipe_opens > 0) { s_fail_shellpipe_opens--; errno = ENOMEM; return -1; }
        k = K_SHELLPIPE;
    } else if (!strncmp(path, "/dev/", 5)) {
        k = K_CONSOLE;
    } else {
        k = K_TMP;
        file = path[strlen(path) - 1] % TMPFS_FILES;
    }
    if (k == K_TMP ? count_kind(K_TMP) >= s_tmpfs_cap : devfs_used() >= s_devfs_cap) {
        errno = EMFILE;
        return -1;
    }
    int fd = lowest_free();
    if (fd < 0) { errno = EMFILE; return -1; }
    if (k == K_TMP) s_file_bytes[file] = 0;
    s_kind[fd] = k;
    s_file_of[fd] = file;
    return fd;
}

static int raw_ioctl(int fd, int cmd, ...)
{
    if (fd < 0 || fd >= NFDS || s_kind[fd] == K_NONE) { errno = EBADF; return -1; }
    if (s_kind[fd] == K_SHELLPIPE && cmd == DUNEOS_SHELLPIPE_IOC_PROBE) return 0;
    errno = ENOTTY;
    return -1;
}

static int raw_fstat(int fd, struct stat *st)
{
    (void)st;
    if (fd < 0 || fd >= NFDS || s_kind[fd] == K_NONE) { errno = EBADF; return -1; }
    return 0;
}

static int raw_close(int fd)
{
    if (fd < 0 || fd >= NFDS || s_kind[fd] == K_NONE) { errno = EBADF; return -1; }
    s_kind[fd] = K_NONE;
    if (fd == 1 && s_steal_on_close1) {
        s_steal_on_close1 = false;
        s_kind[1] = K_FOREIGN;
    }
    return 0;
}

static ssize_t stub_write(int fd, const void *buf, size_t len)
{
    if (fd < 0 || fd >= NFDS) { errno = EBADF; return -1; }
    switch (s_kind[fd]) {
    case K_SHELLPIPE: if (s_sink && len) s_sink(buf, (int)len, s_sink_ctx); break;
    case K_TMP:       s_file_bytes[s_file_of[fd]] += len; break;
    case K_CONSOLE:   s_console_bytes += len; break;
    case K_NONE:      errno = EBADF; return -1;
    default:          break;
    }
    return (ssize_t)len;
}

/* The API wrappers an app's open()/close() reach (symbols.c, api.c). */
static int app_open(const char *path, int flags, ...)
{
    int fd = raw_open(path, flags);
    if (fd >= 3) s_mask |= 1ULL << fd;
    return fd;
}

static int app_close(int fd)
{
    int rc = raw_close(fd);
    if (fd >= 3 && fd < 64) s_mask &= ~(1ULL << fd);
    return rc;
}

static int loader_close(int fd)
{
    s_loader_closes++;
    return raw_close(fd);
}

#define open  raw_open
#define close loader_close
#define ioctl raw_ioctl
#define fstat raw_fstat
#include "../../kernel/duneos_loader/src/captured_stdout.c"
#undef open
#undef close
#undef ioctl
#undef fstat

#define open  app_open
#define close app_close
#include "../../apps/system/shell_core/shell_fd_guard.c"
#undef open
#undef close

/* ----- a captured app and the supervisor around it ---------------------- */

static int s_task;
#define TASK ((void *)&s_task)

typedef struct {
    size_t out;          /* bytes written to fd 1 */
    int    leak;         /* fds opened and never closed */
    int    exit_code;    /* >= 0: leave through duneos_exit's longjmp */
    int    opened;       /* result: how many leaks actually opened */
} app_t;

static void app_main_model(app_t *a)
{
    for (int i = 0; i < a->leak; i++)
        if (app_open("/tmp/leak7", O_WRONLY) >= 0) a->opened++;

    char chunk[100];
    size_t pos = 0;
    while (pos < a->out) {
        size_t n = a->out - pos < sizeof(chunk) ? a->out - pos : sizeof(chunk);
        for (size_t j = 0; j < n; j++) chunk[j] = (char)('a' + (pos + j) % 26);
        stub_write(STDOUT_FILENO, chunk, n);
        pos += n;
    }
    if (a->exit_code >= 0) {
        void *cp = duneos_captured_exit(&s_cap, TASK, a->exit_code);
        CHECK(cp != NULL);
        if (cp) longjmp(*(jmp_buf *)cp, 1);
    }
}

static void close_fd(int fd)
{
    raw_close(fd);
}

/* captured_body (loader.c) around supervisor.c's enter and leave. */
static void test_body(void *arg)
{
    jmp_buf env;
    duneos_captured_enter(&s_cap, TASK, NULL, &env);
    duneos_captured_fd_snapshot(&s_cap, TASK, s_mask);
    if (setjmp(env) == 0) app_main_model(arg);

    uint64_t leaked = duneos_captured_fd_leaked(&s_cap, TASK, s_mask);
    s_mask &= ~leaked;
    duneos_captured_fd_close(leaked, close_fd);
    duneos_captured_leave(&s_cap, TASK);
}

static esp_err_t run_stream(app_t *a, duneos_shell_sink_fn sink, void *ctx)
{
    CHECK_INT(duneos_captured_acquire(&s_cap, TASK, true), 0);
    esp_err_t e = stdout_run_streamed(test_body, a, sink, ctx);
    duneos_captured_release(&s_cap, TASK);
    return e;
}

static esp_err_t run_buf(app_t *a, char **buf, size_t *len)
{
    *buf = NULL;
    *len = 0;
    CHECK_INT(duneos_captured_acquire(&s_cap, TASK, true), 0);
    esp_err_t e = stdout_run_buffered(test_body, a, buf, len);
    duneos_captured_release(&s_cap, TASK);
    return e;
}

/* shell_cmds.c's file_sink and its re-entry guard. */
static int s_in_sink;
static void file_sink(const char *data, int len, void *ctx)
{
    if (s_in_sink) return;
    s_in_sink = 1;
    int fd = *(int *)ctx;
    if (fd >= 0 && len > 0) stub_write(fd, data, (size_t)len);
    s_in_sink = 0;
}

static void console_sink(const char *data, int len, void *ctx)
{
    stub_write(*(int *)ctx, data, (size_t)len);
}

static bool pattern_ok(const char *buf, size_t len)
{
    for (size_t i = 0; i < len; i++)
        if (buf[i] != (char)('a' + i % 26)) return false;
    return true;
}

/* ----- shell side of a pipeline ------------------------------------------ */

static size_t pipe_run(const char *scratch, size_t bytes)
{
    int fd = shell_open_above_stdio(scratch, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd > STDERR_FILENO);
    if (fd < 0) return 0;
    app_t a = { .out = bytes, .exit_code = -1 };
    CHECK_INT(run_stream(&a, file_sink, &fd), ESP_OK);
    size_t got = s_file_bytes[s_file_of[fd]];
    app_close(fd);
    return got;
}

static size_t console_run(int console, size_t bytes)
{
    size_t before = s_console_bytes;
    app_t a = { .out = bytes, .exit_code = -1 };
    int fd = console;
    CHECK_INT(run_stream(&a, console_sink, &fd), ESP_OK);
    return s_console_bytes - before;
}

static int open_console(const char *path)
{
    int con = shell_open_above_stdio(path, O_RDWR, 0);
    CHECK(con > STDERR_FILENO);
    shell_set_console(con, con);
    return con;
}

/* The supervisor's slot reclaim when the shell exits. */
static int shell_exit(void)
{
    shell_close_console();
    int leaked = 0;
    for (int fd = 3; fd < 64; fd++)
        if (s_mask & (1ULL << fd)) { raw_close(fd); leaked++; }
    s_mask = 0;
    return leaked;
}

/* ----- tests ------------------------------------------------------------- */

/* AC2 (a) and (c): the devfs is full, the tmpfs is shut, 200 runs. */
static void test_fd1_never_free(void)
{
    boot();
    int con = open_console("/dev/ttyUSB0");
    s_devfs_cap = devfs_used();
    s_tmpfs_cap = 0;
    int after_first = 0;

    for (int run = 1; run <= 200; run++) {
        size_t bytes = (size_t)(run * 37 % 500);
        app_t a = { .out = bytes, .exit_code = (run % 3 == 0) ? 5 : -1 };
        esp_err_t e;
        if (run % 2) {
            e = run_stream(&a, console_sink, &con);
        } else {
            char *buf;
            size_t len;
            e = run_buf(&a, &buf, &len);
            CHECK_INT(len, bytes);
            CHECK(buf && buf[len] == '\0' && pattern_ok(buf, len));
            free(buf);
        }
        CHECK_INT(e, ESP_OK);
        CHECK(s_kind[STDOUT_FILENO] == K_SHELLPIPE);
        CHECK(s_kind[con] == K_CONSOLE);
        if (run == 1) after_first = occupied();
    }
    CHECK_INT(occupied(), after_first);
    CHECK_INT(s_loader_closes, 1);
    CHECK_INT(s_klog_e + s_klog_w, 0);
}

/* AC2 (b): a failed bind, a stolen fd 1, a failing /dev/null. */
static void test_failure_does_not_stick(void)
{
    boot();
    int con = open_console("/dev/ttyUSB0");

    s_fail_shellpipe_opens = 1;
    app_t a = { .out = 50, .exit_code = -1 };
    CHECK_INT(run_stream(&a, console_sink, &con), ESP_FAIL);
    CHECK(s_klog_e > 0);
    CHECK(s_kind[STDOUT_FILENO] == K_NONE);
    CHECK_INT(run_stream(&a, console_sink, &con), ESP_OK);
    CHECK(s_kind[STDOUT_FILENO] == K_SHELLPIPE);
    CHECK_INT(s_loader_closes, 1);

    /* A foreign task takes fd 1 while it is free: the retry must not close it. */
    boot();
    con = open_console("/dev/ttyUSB0");
    s_steal_on_close1 = true;
    char *buf;
    size_t len;
    CHECK_INT(run_buf(&a, &buf, &len), ESP_ERR_NOT_SUPPORTED);
    CHECK(buf == NULL);
    CHECK_INT(run_buf(&a, &buf, &len), ESP_ERR_INVALID_STATE);
    CHECK(buf == NULL);
    CHECK_INT(run_stream(&a, console_sink, &con), ESP_ERR_INVALID_STATE);
    CHECK(s_kind[STDOUT_FILENO] == K_FOREIGN);
    CHECK_INT(s_loader_closes, 2);
    raw_close(STDOUT_FILENO);
    CHECK_INT(run_buf(&a, &buf, &len), ESP_OK);
    CHECK_INT(len, 50);
    CHECK(pattern_ok(buf, len));
    free(buf);
    CHECK(s_kind[STDOUT_FILENO] == K_SHELLPIPE);

    s_fail_null_opens = 10;
    s_fail_shellpipe_opens = 10;
    int y = shell_open_above_stdio("/tmp/y2", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(y > STDERR_FILENO);
    app_t b = { .out = 77, .exit_code = -1 };
    CHECK_INT(run_stream(&b, file_sink, &y), ESP_OK);
    CHECK_INT(s_file_bytes[s_file_of[y]], 77);
}

/* An app that closed or replaced fd 1 gets it back; a healthy fd 1 is never closed. */
static void test_lost_binding_heals(void)
{
    boot();
    int con = open_console("/dev/ttyUSB0");
    app_t a = { .out = 20, .exit_code = -1 };
    for (int i = 0; i < 5; i++) CHECK_INT(run_stream(&a, console_sink, &con), ESP_OK);
    CHECK_INT(s_loader_closes, 1);

    raw_close(STDOUT_FILENO);
    CHECK_INT(run_stream(&a, console_sink, &con), ESP_OK);
    CHECK(s_kind[STDOUT_FILENO] == K_SHELLPIPE);
    CHECK_INT(s_loader_closes, 2);
    CHECK(s_klog_w > 0);

    raw_close(STDOUT_FILENO);
    CHECK_INT(raw_open("/tmp/dup7", O_WRONLY), STDOUT_FILENO);
    char *buf;
    size_t len;
    CHECK_INT(run_buf(&a, &buf, &len), ESP_OK);
    CHECK_INT(len, 20);
    free(buf);
    CHECK(s_kind[STDOUT_FILENO] == K_SHELLPIPE);
    CHECK_INT(count_kind(K_TMP), 0);
    CHECK_INT(s_loader_closes, 3);

    for (int i = 0; i < 5; i++) CHECK_INT(run_stream(&a, console_sink, &con), ESP_OK);
    CHECK_INT(s_loader_closes, 3);
}

/* AC2 (c): a run refused before stdout_run_*() (acquire, stack guard) leaves fd 1 alone. */
static void test_refused_run_leaves_fd1(void)
{
    boot();
    int con = open_console("/dev/ttyUSB0");
    app_t a = { .out = 5, .exit_code = -1 };
    CHECK_INT(run_stream(&a, console_sink, &con), ESP_OK);
    int closes = s_loader_closes, logged = s_klog_e + s_klog_w;

    static int other;
    CHECK_INT(duneos_captured_acquire(&s_cap, &other, true), 0);
    CHECK_INT(duneos_captured_acquire(&s_cap, TASK, true), -EBUSY);
    duneos_captured_release(&s_cap, &other);

    CHECK(s_kind[STDOUT_FILENO] == K_SHELLPIPE);
    CHECK_INT(s_loader_closes, closes);
    CHECK_INT(s_klog_e + s_klog_w, logged);
    CHECK_INT(run_stream(&a, console_sink, &con), ESP_OK);
    CHECK_INT(s_loader_closes, closes);
}

/* AC3 and AC7: sequence T. */
static void test_sequence_T(void)
{
    boot();
    for (int i = 0; i < 4; i++) {
        int con = open_console("/dev/usbserjtag");
        CHECK_INT(pipe_run("/tmp/p0", 393), 393);
        CHECK_INT(console_run(con, 4), 4);
        CHECK(s_kind[con] == K_CONSOLE);
        CHECK(s_kind[STDOUT_FILENO] == K_SHELLPIPE);
        CHECK_INT(shell_exit(), 0);
    }

    int con = open_console("/dev/usbserjtag");
    int y = shell_open_above_stdio("/tmp/y2", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(y > STDERR_FILENO);
    CHECK(y != con);
    app_t ls = { .out = 1234, .exit_code = -1 };
    CHECK_INT(run_stream(&ls, file_sink, &y), ESP_OK);
    CHECK_INT(s_file_bytes[s_file_of[y]], 1234);
    CHECK(s_kind[con] == K_CONSOLE);
    CHECK_INT(s_loader_closes, 1);
    CHECK_INT(s_klog_e + s_klog_w, 0);
}

/* AC4: sequence M. */
static void test_sequence_M(void)
{
    boot();
    int con = open_console("/dev/ttyUSB0");
    for (int i = 1; i <= 9; i++) {
        CHECK_INT(pipe_run("/tmp/p0", 393), 393);
        CHECK_INT(console_run(con, 4), 4);
    }
    CHECK_INT(pipe_run("/tmp/p1", 9668), 9668);
    CHECK_INT(console_run(con, 5), 5);
    CHECK_INT(pipe_run("/tmp/p2", 366), 366);
    CHECK_INT(console_run(con, 4), 4);

    CHECK_INT(shell_exit(), 0);
    con = open_console("/dev/ttyUSB0");
    CHECK_INT(console_run(con, 200), 200);
    CHECK(s_kind[con] == K_CONSOLE);
    CHECK(s_kind[STDOUT_FILENO] == K_SHELLPIPE);
    CHECK_INT(s_loader_closes, 1);
}

/* AC6: what a captured app leaves open is closed, the shell's own fds stay. */
static void test_leaked_fds_reclaimed(void)
{
    boot();
    int con = open_console("/dev/ttyUSB0");
    int y = shell_open_above_stdio("/tmp/y2", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(y > STDERR_FILENO);
    uint64_t shell_fds = s_mask;
    app_t first = { .out = 1, .exit_code = -1 };
    CHECK_INT(run_stream(&first, file_sink, &y), ESP_OK);
    int baseline = occupied();

    for (int run = 0; run < 20; run++) {
        app_t a = { .out = 10, .leak = 2, .exit_code = (run % 2) ? 3 : -1 };
        CHECK_INT(run_stream(&a, file_sink, &y), ESP_OK);
        CHECK_INT(a.opened, 2);
        CHECK_INT(occupied(), baseline);
        CHECK(s_mask == shell_fds);
        CHECK(s_kind[con] == K_CONSOLE);
        CHECK(s_kind[y] == K_TMP);
    }

    CHECK_INT(duneos_captured_fd_leaked(&s_cap, TASK, ~0ULL), 0);
    CHECK_INT(shell_exit(), 1);
}

int main(void)
{
    test_fd1_never_free();
    test_failure_does_not_stick();
    test_lost_binding_heals();
    test_refused_run_leaves_fd1();
    test_sequence_T();
    test_sequence_M();
    test_leaked_fds_reclaimed();
    return t_report("test_captured_stdout");
}
