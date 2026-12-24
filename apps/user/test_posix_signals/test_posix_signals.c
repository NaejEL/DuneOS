/*
 * test_posix_signals — board matrix for POSIX-04. One mode per line:
 *
 *   run -b test_posix_signals term   handler on SIGTERM, loop in select; `stop` it
 *   run test_posix_signals int       handler on SIGINT, loop in usleep; press Ctrl-C
 *   run -b test_posix_signals ign    SIG_IGN on SIGTERM, then `stop`: forced
 *   run -b test_posix_signals none   no handler, then `stop`
 *   run test_posix_signals raise     raise(SIGUSR1) with a handler
 *   run test_posix_signals raise-dfl raise(SIGUSR1) with SIG_DFL: exits 128 + SIGUSR1
 *   run test_posix_signals abort     abort(): status 134
 *   run test_posix_signals kill      kill() of a child of its own, and the refusals
 *   run test_posix_signals nosys     sigprocmask and the other ENOSYS calls
 *   run -b test_posix_signals sleep  handler on SIGTERM, in sleep(30); `stop` it
 *   run test_posix_signals           the checks that need no second shell
 */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/libdune.h>

extern int usleep(unsigned int usec);

#define ARGV_MAX         4
#define LINE_MAX_CHARS   120
#define NAME             "test_posix_signals"
#define LOOP_US          100000
#define SLEEP_SECONDS    30
#define SPAWN_WAIT_US    400000
#define WAIT_MS          10000
#define BOGUS_PID_OFFSET 1000

static volatile sig_atomic_t s_caught;
static int s_klog = -1;
static int s_checks;
static int s_failed;

static void say(int fd, const char *text)
{
    write(fd, text, strlen(text));
}

static void check(const char *what, int ok)
{
    char line[LINE_MAX_CHARS];
    s_checks++;
    if (!ok) s_failed++;
    int n = snprintf(line, sizeof(line), "%s %s\r\n", ok ? "ok  " : "FAIL", what);
    write(STDOUT_FILENO, line, (size_t)n);
}

static void on_signal(int sig)
{
    char line[32];
    int n = snprintf(line, sizeof(line), "caught %d\r\n", sig);
    s_caught = sig;
    if (s_klog >= 0) write(s_klog, line, (size_t)n);
    write(STDOUT_FILENO, line, (size_t)n);
}

static void relay(const char *data, int len, void *ctx)
{
    (void)ctx;
    write(STDOUT_FILENO, data, (size_t)len);
}

static void open_klog(void)
{
    s_klog = open("/dev/kmsg", O_WRONLY);
}

static void idle_select(void)
{
    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
    select(0, NULL, NULL, NULL, &tv);
}

static int mode_term(void)
{
    open_klog();
    signal(SIGTERM, on_signal);
    while (!s_caught) idle_select();
    return 0;
}

static int mode_int(void)
{
    signal(SIGINT, on_signal);
    say(STDOUT_FILENO, "waiting: press Ctrl-C\r\n");
    while (!s_caught) usleep(LOOP_US);
    return 0;
}

static int mode_ign(void)
{
    signal(SIGTERM, SIG_IGN);
    for (;;) usleep(LOOP_US);
}

static int mode_none(void)
{
    for (;;) idle_select();
}

static int mode_raise(void)
{
    signal(SIGUSR1, on_signal);
    s_caught = 0;
    int rc = raise(SIGUSR1);
    check("raise returns 0", rc == 0);
    check("the handler ran before raise returned", s_caught == SIGUSR1);
    return s_failed ? 1 : 0;
}

static int mode_raise_dfl(void)
{
    signal(SIGUSR1, SIG_DFL);
    say(STDOUT_FILENO, "raising with SIG_DFL\r\n");
    raise(SIGUSR1);
    say(STDOUT_FILENO, "FAIL raise returned\r\n");
    return 1;
}

static int mode_abort(void)
{
    say(STDOUT_FILENO, "aborting\r\n");
    abort();
}

static int mode_sleep(void)
{
    open_klog();
    signal(SIGTERM, on_signal);
    unsigned left = sleep(SLEEP_SECONDS);
    char line[LINE_MAX_CHARS];
    int n = snprintf(line, sizeof(line), "sleep returned %u\r\n", left);
    write(STDOUT_FILENO, line, (size_t)n);
    if (s_klog >= 0) write(s_klog, line, (size_t)n);
    return 0;
}

static int mode_nosys(void)
{
    sigset_t set;
    sigemptyset(&set);
    int sig = 0;

    errno = 0;
    check("sigprocmask: -1/ENOSYS", sigprocmask(SIG_BLOCK, &set, NULL) == -1 && errno == ENOSYS);
    errno = 0;
    check("sigpending: -1/ENOSYS", sigpending(&set) == -1 && errno == ENOSYS);
    errno = 0;
    check("sigsuspend: -1/ENOSYS", sigsuspend(&set) == -1 && errno == ENOSYS);
    check("sigwait: ENOSYS", sigwait(&set, &sig) == ENOSYS);
    errno = 0;
    check("sigtimedwait: -1/ENOSYS", sigtimedwait(&set, NULL, NULL) == -1 && errno == ENOSYS);
    errno = 0;
    check("sigwaitinfo: -1/ENOSYS", sigwaitinfo(&set, NULL) == -1 && errno == ENOSYS);
    errno = 0;
    check("sigqueue: -1/ENOSYS", sigqueue(0, SIGTERM, (union sigval){ .sival_int = 0 }) == -1 &&
                                     errno == ENOSYS);
    return s_failed ? 1 : 0;
}

static void test_sets_and_table(void)
{
    sigset_t set;
    check("sigemptyset", sigemptyset(&set) == 0 && sigismember(&set, SIGTERM) == 0);
    check("sigaddset", sigaddset(&set, SIGTERM) == 0 && sigismember(&set, SIGTERM) == 1);
    check("sigdelset", sigdelset(&set, SIGTERM) == 0 && sigismember(&set, SIGTERM) == 0);
    check("sigfillset", sigfillset(&set) == 0 && sigismember(&set, SIGINT) == 1);

    errno = 0;
    check("signal(SIGKILL): SIG_ERR/EINVAL", signal(SIGKILL, on_signal) == SIG_ERR && errno == EINVAL);

    struct sigaction act;
    memset(&act, 0, sizeof(act));
    act.sa_handler = on_signal;
    act.sa_flags = SA_RESTART;
    errno = 0;
    check("sigaction(SA_RESTART): -1/EINVAL", sigaction(SIGUSR1, &act, NULL) == -1 && errno == EINVAL);
    act.sa_flags = SA_RESETHAND;
    check("sigaction(SA_RESETHAND)", sigaction(SIGUSR1, &act, NULL) == 0);
    s_caught = 0;
    raise(SIGUSR1);
    check("SA_RESETHAND: the handler ran", s_caught == SIGUSR1);
    struct sigaction old;
    check("SA_RESETHAND: the table is reset", sigaction(SIGUSR1, NULL, &old) == 0 &&
                                                  old.sa_handler == SIG_DFL);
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

static int mode_kill(void)
{
    int pid = 0;
    int rc = spawn_self("term", &pid);
    check("spawn of a child with a SIGTERM handler", rc == 0);
    if (rc != 0) return 1;
    usleep(SPAWN_WAIT_US);

    check("kill(child, 0) probes a live child", kill(pid, 0) == 0);
    errno = 0;
    check("kill(child, SIGUSR1): -1/EINVAL", kill(pid, SIGUSR1) == -1 && errno == EINVAL);
    errno = 0;
    check("kill(child + 1000, 0): -1/ESRCH", kill(pid + BOGUS_PID_OFFSET, 0) == -1 && errno == ESRCH);
    errno = 0;
    check("kill(0, 0): -1/ESRCH", kill(0, 0) == -1 && errno == ESRCH);
    errno = 0;
    check("kill(-1, 0): -1/ESRCH", kill(-1, 0) == -1 && errno == ESRCH);

    check("kill(child, SIGTERM)", kill(pid, SIGTERM) == 0);
    int code = -1;
    rc = duneos_child_wait(pid, &code, relay, NULL, WAIT_MS);
    check("the child's wait reports 143", rc == 0 && code == 143);
    errno = 0;
    check("kill of the reaped child: -1/ESRCH", kill(pid, 0) == -1 && errno == ESRCH);
    return s_failed ? 1 : 0;
}

static int mode_default(void)
{
    test_sets_and_table();
    mode_nosys();
    return s_failed ? 1 : 0;
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[ARGV_MAX];
    char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, ARGV_MAX);
    const char *mode = argc >= 2 ? argv[1] : "";
    int code;

    if      (!strcmp(mode, "term"))      code = mode_term();
    else if (!strcmp(mode, "int"))       code = mode_int();
    else if (!strcmp(mode, "ign"))       code = mode_ign();
    else if (!strcmp(mode, "none"))      code = mode_none();
    else if (!strcmp(mode, "raise"))     code = mode_raise();
    else if (!strcmp(mode, "raise-dfl")) code = mode_raise_dfl();
    else if (!strcmp(mode, "abort"))     code = mode_abort();
    else if (!strcmp(mode, "kill"))      code = mode_kill();
    else if (!strcmp(mode, "nosys"))     code = mode_nosys();
    else if (!strcmp(mode, "sleep"))     code = mode_sleep();
    else                                 code = mode_default();

    if (s_checks) {
        char line[LINE_MAX_CHARS];
        int n = snprintf(line, sizeof(line), "test_posix_signals: %d checks, %d failed\r\n",
                         s_checks, s_failed);
        write(STDOUT_FILENO, line, (size_t)n);
    }
    duneos_exit(code);
}
