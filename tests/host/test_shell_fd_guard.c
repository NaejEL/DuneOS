/*
 * apps/system/shell_core/shell_fd_guard.c — compiled as shipped, against an
 * open/close pair that models ESP-IDF's global lowest-free fd table.
 */

#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/types.h>
#include <unistd.h>

#include "tassert.h"

#define NFDS       16
#define MAX_OPENS  64

static bool s_used[NFDS];
static bool s_null[NFDS];
static bool s_null_fails;
static bool s_target_fails;
static int  s_opens;

static void reset(void)
{
    for (int i = 0; i < NFDS; i++) s_used[i] = s_null[i] = false;
    s_null_fails = s_target_fails = false;
    s_opens = 0;
}

static int stub_open(const char *path, int flags, ...)
{
    (void)flags;
    if (++s_opens > MAX_OPENS) {
        fprintf(stderr, "  FAIL: open() called more than %d times\n", MAX_OPENS);
        exit(1);
    }
    bool is_null = strcmp(path, "/dev/null") == 0;
    if (is_null ? s_null_fails : s_target_fails) return -1;
    for (int i = 0; i < NFDS; i++) {
        if (!s_used[i]) {
            s_used[i] = true;
            s_null[i] = is_null;
            return i;
        }
    }
    return -1;
}

static int stub_close(int fd)
{
    if (fd < 0 || fd >= NFDS || !s_used[fd]) return -1;
    s_used[fd] = s_null[fd] = false;
    return 0;
}

#define open  stub_open
#define close stub_close
#include "../../apps/system/shell_core/shell_fd_guard.c"
#undef open
#undef close

static int nulls_open(void)
{
    int n = 0;
    for (int i = 0; i < NFDS; i++) n += s_null[i];
    return n;
}

static int used_count(void)
{
    int n = 0;
    for (int i = 0; i < NFDS; i++) n += s_used[i];
    return n;
}

#define TARGET "/dev/console"

/* fd 1 free at a shell restart: a failed first bind, or another task closed
 * fd 1 between two captured runs. */
static void test_fd1_free(void)
{
    reset();
    s_used[0] = s_used[2] = true;
    int fd = shell_open_above_stdio(TARGET, O_RDWR, 0);
    CHECK(fd > STDERR_FILENO);
    CHECK(!s_used[1]);
    CHECK_INT(nulls_open(), 0);
}

static void test_all_low_free(void)
{
    reset();
    int fd = shell_open_above_stdio(TARGET, O_RDWR, 0);
    CHECK(fd > STDERR_FILENO);
    CHECK_INT(nulls_open(), 0);
    CHECK_INT(used_count(), 1);
}

static void test_all_low_taken(void)
{
    reset();
    s_used[0] = s_used[1] = s_used[2] = true;
    int fd = shell_open_above_stdio(TARGET, O_RDWR, 0);
    CHECK_INT(fd, 3);
    CHECK_INT(nulls_open(), 0);
    CHECK_INT(used_count(), 4);
}

static void test_target_fails(void)
{
    reset();
    s_used[2] = true;
    s_target_fails = true;
    int fd = shell_open_above_stdio(TARGET, O_RDWR, 0);
    CHECK(fd < 0);
    CHECK_INT(nulls_open(), 0);
    CHECK_INT(used_count(), 1);
}

/* Without /dev/null there is nothing to park with. A target that lands on fd
 * 0-2 is refused rather than handed to the shell (SHELL-02): the helper
 * neither leaks nor retries forever. */
static void test_placeholder_fails(void)
{
    reset();
    s_used[0] = true;
    s_null_fails = true;
    int fd = shell_open_above_stdio(TARGET, O_RDWR, 0);
    CHECK(fd < 0);
    CHECK_INT(nulls_open(), 0);
    CHECK_INT(used_count(), 1);
    CHECK_INT(s_opens, 2);
}

static void test_never_returns_stdio(void)
{
    reset();
    s_null_fails = true;
    int fd = shell_open_above_stdio(TARGET, O_RDWR, 0);
    CHECK(fd < 0 || fd > STDERR_FILENO);
    CHECK(fd != 0 && fd != 1 && fd != 2);
    CHECK_INT(used_count(), 0);

    reset();
    s_null_fails = true;
    s_used[0] = s_used[1] = s_used[2] = true;
    fd = shell_open_above_stdio(TARGET, O_RDWR, 0);
    CHECK_INT(fd, 3);
    CHECK_INT(used_count(), 4);
}

static void test_close_console(void)
{
    reset();
    s_used[0] = s_used[1] = s_used[2] = true;
    int fd = shell_open_above_stdio(TARGET, O_RDWR, 0);
    CHECK_INT(fd, 3);
    shell_set_console(fd, fd);
    shell_close_console();
    CHECK_INT(used_count(), 3);
    shell_close_console();
    CHECK_INT(used_count(), 3);

    int a = shell_open_above_stdio(TARGET, O_RDWR, 0);
    int b = shell_open_above_stdio(TARGET, O_RDWR, 0);
    shell_set_console(a, b);
    shell_close_console();
    CHECK_INT(used_count(), 3);

    shell_set_console(1, 2);
    shell_close_console();
    CHECK_INT(used_count(), 3);
}

int main(void)
{
    test_fd1_free();
    test_all_low_free();
    test_all_low_taken();
    test_target_fails();
    test_placeholder_fails();
    test_never_returns_stdio();
    test_close_console();
    return t_report("test_shell_fd_guard");
}
