/*
 * test_posix_env — board check for POSIX-04: getenv/setenv/unsetenv, the
 * environment a child inherits, its 512 byte bound, and the allocator.
 *
 *   run test_posix_env            every check, ends with the count
 *   (spawned by itself)           test_posix_env child  — the child side
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/libdune.h>

extern char **environ;

#define ARGV_MAX         4
#define LINE_MAX_CHARS   120
#define NAME             "test_posix_env"
#define CYCLES           100
#define LEAK_SLACK       256
#define BIG_VARS         6
#define BIG_VALUE_LEN    100
#define WAIT_MS          10000
#define CHILD_FAILED     3

static int s_checks;
static int s_failed;

static void check(const char *what, int ok)
{
    char line[LINE_MAX_CHARS];
    s_checks++;
    if (!ok) s_failed++;
    int n = snprintf(line, sizeof(line), "%s %s\r\n", ok ? "ok  " : "FAIL", what);
    write(STDOUT_FILENO, line, (size_t)n);
}

static void relay(const char *data, int len, void *ctx)
{
    (void)ctx;
    write(STDOUT_FILENO, data, (size_t)len);
}

static int write_args(const char *mode)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    int n = snprintf(buf, sizeof(buf), "/sd\n2\n%s\n%s\n", NAME, mode);
    int fd = open(DUNEOS_EXEC_ARGS_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    int w = (int)write(fd, buf, (size_t)n);
    close(fd);
    return w == n ? 0 : -1;
}

/* The app is on the SD card or in a flash bin directory: the first path that
 * loads is it. */
static int spawn_self(const char *mode, int *pid)
{
    static const char *const dirs[] = { "/sd/apps/", "/sd/bin/", "/bin/" };
    int rc = -ENOENT;
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        char path[64];
        snprintf(path, sizeof(path), "%s%s.dap", dirs[i], NAME);
        if (write_args(mode) != 0) return -EIO;
        rc = duneos_child_spawn(path, pid);
        if (rc != -ENOENT) return rc;
    }
    return rc;
}

static uint32_t heap_used(void)
{
    duneos_proc_mem_t mem[16];
    int n = duneos_supervisor_list_mem(mem, 16);
    for (int i = 0; i < n; i++)
        if (!strcmp(mem[i].name, NAME)) return mem[i].heap_used;
    return 0;
}

static int child(void)
{
    const char *foo = getenv("FOO");
    int ok = foo && !strcmp(foo, "bar");
    check("child: FOO is the parent's bar", ok);
    check("child: nothing the parent set after the spawn", getenv("LATE") == NULL);
    check("child: setenv overwrites", setenv("FOO", "baz", 1) == 0 && !strcmp(getenv("FOO"), "baz"));
    return s_failed ? CHILD_FAILED : 0;
}

static void test_inheritance(void)
{
    check("environ[0] is NULL at start", environ && environ[0] == NULL);
    check("getenv of an unset name", getenv("FOO") == NULL);
    check("setenv FOO", setenv("FOO", "bar", 1) == 0);

    int pid = 0;
    int rc = spawn_self("child", &pid);
    check("spawn of the child", rc == 0);
    if (rc != 0) return;
    setenv("LATE", "1", 1);

    int code = -1;
    rc = duneos_child_wait(pid, &code, relay, NULL, WAIT_MS);
    check("the child ran its checks and exited 0", rc == 0 && code == 0);
    check("the parent still reads bar", !strcmp(getenv("FOO"), "bar"));
    unsetenv("LATE");
}

static void test_bound(void)
{
    char name[8];
    char value[BIG_VALUE_LEN + 1];
    memset(value, 'v', BIG_VALUE_LEN);
    value[BIG_VALUE_LEN] = '\0';
    for (int i = 0; i < BIG_VARS; i++) {
        snprintf(name, sizeof(name), "BIG%d", i);
        setenv(name, value, 1);
    }
    int pid = 0;
    int rc = spawn_self("child", &pid);
    check("600 bytes of variables: the spawn is -E2BIG", rc == -E2BIG);
    for (int i = 0; i < BIG_VARS; i++) {
        snprintf(name, sizeof(name), "BIG%d", i);
        unsetenv(name);
    }
    check("the bound lifts once they are unset", spawn_self("noop", &pid) != -E2BIG);
    int code;
    if (pid > 0) duneos_child_wait(pid, &code, NULL, NULL, WAIT_MS);
}

static void test_no_leak(void)
{
    uint32_t before = heap_used();
    for (int i = 0; i < CYCLES; i++) {
        setenv("CYCLE", "value of some length", 1);
        unsetenv("CYCLE");
    }
    uint32_t after = heap_used();
    char what[LINE_MAX_CHARS];
    snprintf(what, sizeof(what), "%d setenv/unsetenv cycles leave the heap within %d B (%u -> %u)",
             CYCLES, LEAK_SLACK, (unsigned)before, (unsigned)after);
    check(what, after <= before + LEAK_SLACK);
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[ARGV_MAX];
    char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, ARGV_MAX);

    if (argc >= 2 && !strcmp(argv[1], "child")) duneos_exit(child());
    if (argc >= 2 && !strcmp(argv[1], "noop")) duneos_exit(0);

    test_inheritance();
    test_bound();
    test_no_leak();

    char line[LINE_MAX_CHARS];
    int n = snprintf(line, sizeof(line), "test_posix_env: %d checks, %d failed\r\n",
                     s_checks, s_failed);
    write(STDOUT_FILENO, line, (size_t)n);
    duneos_exit(s_failed ? 1 : 0);
}
