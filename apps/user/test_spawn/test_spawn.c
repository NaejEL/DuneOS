/*
 * test_spawn — board check for POSIX-05. `test_spawn` runs every check,
 * prints one line each and ends with the count; it spawns itself in child mode:
 *
 *   test_spawn child <code>   print pid and ppid, exit(code)
 *   test_spawn child sleep    print, sleep 500 ms, exit(5)
 *   test_spawn child long     print, sleep until killed
 *   test_spawn child flood    write 1500 bytes to fd 1, exit(0)
 *   test_spawn child crash    print, then fault
 *   test_spawn child ill      an illegal instruction (Xtensa, Arm); `div` divides by zero (Xtensa)
 *   test_spawn child stdin    read fd 0, print what it got
 *   test_spawn child env      print two environment variables
 *   test_spawn child io       write to fd 1 and read fd 0 (closed by its parent)
 *
 * After the run: `ls /tmp` shows no .exec_args.* file, `ps` only the resident
 * services, `free` within 1 KiB of its value before.
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <duneos/bin_args.h>

extern int usleep(unsigned int usec);
extern char **environ;

#define ARGV_MAX        8
#define LINE_MAX_CHARS  160
#define NAME            "test_spawn"
#define OUT_FILE        "/tmp/test_spawn.out"
#define IN_FILE         "/tmp/test_spawn.in"
#define LS_FILE         "/tmp/test_spawn.ls"
#define SLEEP_US        500000
#define SETTLE_US       200000
#define FLOOD_WINDOW_US 1500000
#define FLOOD_BYTES     1500
#define BIG_ARG         600
#define LONG_ITERS      600
#define MAX_KIDS        8
#define SLOT_BUF        256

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

static void say(const char *text)
{
    write(STDOUT_FILENO, text, strlen(text));
}

/* ----- child side --------------------------------------------------------- */

static void child_line(void)
{
    char line[SLOT_BUF];
    int n = snprintf(line, sizeof(line), "child pid=%d ppid=%d\r\n", (int)getpid(), (int)getppid());
    write(STDOUT_FILENO, line, (size_t)n);
}

static int child_main(const char *mode)
{
    if (mode[0] >= '0' && mode[0] <= '9') {
        child_line();
        exit(atoi(mode));
    }
    if (strcmp(mode, "sleep") == 0) {
        child_line();
        usleep(SLEEP_US);
        exit(5);
    }
    if (strcmp(mode, "long") == 0) {
        child_line();
        for (int i = 0; i < LONG_ITERS; i++) usleep(100000);
        exit(0);
    }
    if (strcmp(mode, "flood") == 0) {
        char line[100];
        memset(line, 'x', sizeof(line));
        line[sizeof(line) - 2] = '\r';
        line[sizeof(line) - 1] = '\n';
        for (int sent = 0; sent < FLOOD_BYTES; sent += (int)sizeof(line))
            write(STDOUT_FILENO, line, sizeof(line));
        exit(0);
    }
#if defined(__XTENSA__) || defined(__arm__)
    if (strcmp(mode, "ill") == 0) {
#ifdef __arm__
        __asm__ volatile("udf #0");
#else
        __asm__ volatile("ill");
#endif
        exit(0);
    }
#endif
    if (strcmp(mode, "div") == 0) {
        volatile int one = 1, zero = 0;     /* `1 / zero` with a constant is compiled to a comparison */
        exit(one / zero);
    }
    if (strcmp(mode, "crash") == 0) {
        child_line();
        /* No board has memory there. Not address 0: it is ROM on an Arm chip, and the compiler
         * puts an illegal instruction in the place of that store. */
        (void)*(volatile int *)0xF0000000u;
        exit(0);
    }
    if (strcmp(mode, "stdin") == 0) {
        char in[32] = { 0 };
        int n = (int)read(0, in, sizeof(in) - 1);
        char line[SLOT_BUF];
        int m = snprintf(line, sizeof(line), "stdin=%.*s\r\n", n > 0 ? n : 0, in);
        write(STDOUT_FILENO, line, (size_t)m);
        exit(0);
    }
    if (strcmp(mode, "env") == 0) {
        const char *k = getenv("SPAWN_K");
        const char *h = getenv("SPAWN_INH");
        char line[SLOT_BUF];
        int n = snprintf(line, sizeof(line), "K=%s INH=%s\r\n", k ? k : "(none)", h ? h : "(none)");
        write(STDOUT_FILENO, line, (size_t)n);
        exit(0);
    }
    if (strcmp(mode, "io") == 0) {
        int code = 0;
        errno = 0;
        if (write(1, "x", 1) < 0 && errno == EBADF) code |= 1;
        char c;
        if (read(0, &c, 1) == 0) code |= 2;
        exit(code);
    }
    exit(99);
}

/* ----- parent side -------------------------------------------------------- */

static int slurp(const char *path, char *buf, size_t n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int got = (int)read(fd, buf, n - 1);
    close(fd);
    if (got < 0) got = 0;
    buf[got] = '\0';
    return got;
}

static void put_file(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    write(fd, text, strlen(text));
    close(fd);
}

/* A child of this app with `mode`, its fd 1 on OUT_FILE through adddup2. */
static int spawn_out(const char *mode, pid_t *pid, char *const *envp,
                     const posix_spawn_file_actions_t *extra)
{
    int fd = open(OUT_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return errno;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fd, 1);
    (void)extra;
    char *argv[] = { (char *)NAME, "child", (char *)mode, NULL };
    int rc = posix_spawnp(pid, NAME, &fa, NULL, argv, envp ? envp : environ);
    posix_spawn_file_actions_destroy(&fa);
    close(fd);
    return rc;
}

static void reap_all(void)
{
    int st;
    while (waitpid(-1, &st, 0) > 0) { }
}

static void check_exit_and_ids(void)
{
    pid_t pid = 0;
    check("getpid is an app pid, never the boot context's", getpid() > 1);
    check("getppid is a pid", getppid() >= 1);

    int rc = spawn_out("7", &pid, NULL, NULL);
    check("posix_spawnp finds this app and spawns it", rc == 0 && pid > 1);
    int st = -1;
    check("waitpid returns the spawned pid", waitpid(pid, &st, 0) == pid);
    check("the child exited normally with its code", WIFEXITED(st) && WEXITSTATUS(st) == 7);

    char text[SLOT_BUF], want[SLOT_BUF];
    slurp(OUT_FILE, text, sizeof(text));
    snprintf(want, sizeof(want), "child pid=%d ppid=%d", (int)pid, (int)getpid());
    check("the child's getpid and getppid match the parent's view",
          strncmp(text, want, strlen(want)) == 0);
    check("the status is delivered once", waitpid(pid, &st, 0) == -1 && errno == ECHILD);

    errno = 0;
    check("waitpid(-1) with no child is ECHILD", waitpid(-1, &st, 0) == -1 && errno == ECHILD);
    check("waitpid(0) is EINVAL", waitpid(0, &st, 0) == -1 && errno == EINVAL);
    check("waitpid with an unknown option is EINVAL", waitpid(-1, &st, 0x40) == -1 && errno == EINVAL);
}

static void check_wnohang(void)
{
    pid_t pid = 0;
    int st = -1;
    check("spawn a child that sleeps", spawn_out("sleep", &pid, NULL, NULL) == 0);
    check("WNOHANG on a running child returns 0", waitpid(pid, &st, WNOHANG) == 0);
    usleep(SETTLE_US);
    check("WNOHANG still 0 while it sleeps", waitpid(-1, &st, WNOHANG) == 0);
    check("waitpid(-1) reaps it", waitpid(-1, &st, 0) == pid);
    check("exit code 5", WIFEXITED(st) && WEXITSTATUS(st) == 5);
    check("wait with no child is ECHILD", wait(&st) == -1 && errno == ECHILD);
}

static void check_stdout_flows(void)
{
    pid_t pid = 0;
    int st = -1;
    int rc = posix_spawnp(&pid, NAME, NULL, NULL,
                          (char *[]){ (char *)NAME, "child", "flood", NULL }, environ);
    check("spawn a child that writes more than the relay holds", rc == 0);
    say("-- the flood lines above come from the child while this app sleeps --\r\n");
    usleep(FLOOD_WINDOW_US);
    check("it ended while its parent sat in usleep, not in waitpid",
          waitpid(pid, &st, WNOHANG) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

static void check_file_actions(void)
{
    pid_t pid = 0;
    int st = -1;
    char text[SLOT_BUF];

    put_file(IN_FILE, "hello");
    int fd = open(OUT_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    check("addopen of fd 0 is accepted", posix_spawn_file_actions_addopen(&fa, 0, IN_FILE, O_RDONLY, 0) == 0);
    check("adddup2 of fd 1 is accepted", posix_spawn_file_actions_adddup2(&fa, fd, 1) == 0);
    check("a target above fd 2 is EBADF", posix_spawn_file_actions_addclose(&fa, 3) == EBADF);
    check("addopen of fd 7 is EBADF", posix_spawn_file_actions_addopen(&fa, 7, IN_FILE, O_RDONLY, 0) == EBADF);
    int rc = posix_spawnp(&pid, NAME, &fa, NULL,
                          (char *[]){ (char *)NAME, "child", "stdin", NULL }, environ);
    check("spawn with a file as stdin", rc == 0);
    waitpid(pid, &st, 0);
    slurp(OUT_FILE, text, sizeof(text));
    check("the child read the file on fd 0", strncmp(text, "stdin=hello", 11) == 0);
    posix_spawn_file_actions_destroy(&fa);
    close(fd);

    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addclose(&fa, 0);
    posix_spawn_file_actions_addclose(&fa, 1);
    rc = posix_spawnp(&pid, NAME, &fa, NULL,
                      (char *[]){ (char *)NAME, "child", "io", NULL }, environ);
    check("spawn with fds 0 and 1 closed", rc == 0);
    waitpid(pid, &st, 0);
    check("a closed fd 1 writes EBADF and a closed fd 0 reads 0", WIFEXITED(st) && WEXITSTATUS(st) == 3);
    posix_spawn_file_actions_destroy(&fa);

    fd = open(OUT_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fd, 1);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    rc = posix_spawnp(&pid, NAME, &fa, NULL,
                      (char *[]){ (char *)NAME, "child", "0", NULL }, environ);
    check("adddup2(1, 2) after adddup2(fd, 1)", rc == 0);
    waitpid(pid, &st, 0);
    posix_spawn_file_actions_destroy(&fa);
    close(fd);

    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, 5, 1);
    rc = posix_spawnp(&pid, NAME, &fa, NULL,
                      (char *[]){ (char *)NAME, "child", "0", NULL }, environ);
    check("adddup2 of an fd the parent does not hold is EBADF", rc == EBADF);
    posix_spawn_file_actions_destroy(&fa);
}

static void check_unchanged_bin(void)
{
    pid_t pid = 0;
    int st = -1;
    int fd = open(LS_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fd, 1);
    int rc = posix_spawnp(&pid, "ls", &fa, NULL, (char *[]){ "ls", "/", NULL }, environ);
    check("posix_spawnp finds /bin/ls", rc == 0);
    waitpid(pid, &st, 0);
    posix_spawn_file_actions_destroy(&fa);
    close(fd);
    struct stat sb;
    check("ls wrote a listing into the file", stat(LS_FILE, &sb) == 0 && sb.st_size > 0);

    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, LS_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    rc = posix_spawnp(&pid, "ls", &fa, NULL, (char *[]){ "ls", "/", NULL }, environ);
    check("a write-mode addopen is judged by the child's manifest: EACCES", rc == EACCES);
    posix_spawn_file_actions_destroy(&fa);
    errno = 0;
    check("nothing was launched", waitpid(-1, &st, WNOHANG) == -1 && errno == ECHILD);
}

static void check_ends(void)
{
    pid_t pid = 0;
    int st = -1;

    check("spawn a child that faults", spawn_out("crash", &pid, NULL, NULL) == 0);
    waitpid(pid, &st, 0);
    check("a fault is WIFSIGNALED with SIGSEGV", WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV);

#if defined(__XTENSA__) || defined(__arm__)
    spawn_out("ill", &pid, NULL, NULL);
    waitpid(pid, &st, 0);
    check("an illegal instruction is SIGILL", WIFSIGNALED(st) && WTERMSIG(st) == SIGILL);
#endif
#ifdef __XTENSA__
    spawn_out("div", &pid, NULL, NULL);
    waitpid(pid, &st, 0);
    check("a division by zero is SIGFPE", WIFSIGNALED(st) && WTERMSIG(st) == SIGFPE);
#endif

    spawn_out("139", &pid, NULL, NULL);
    waitpid(pid, &st, 0);
    check("exit(139) is WIFEXITED 139, not a crash", WIFEXITED(st) && WEXITSTATUS(st) == 139);

    spawn_out("long", &pid, NULL, NULL);
    usleep(SETTLE_US);
    check("kill(SIGTERM) reaches the child", kill(pid, SIGTERM) == 0);
    waitpid(pid, &st, 0);
    check("a stop by SIGTERM is WIFSIGNALED SIGTERM", WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM);

    spawn_out("long", &pid, NULL, NULL);
    usleep(SETTLE_US);
    kill(pid, SIGKILL);
    waitpid(pid, &st, 0);
    check("a stop by SIGKILL is WIFSIGNALED SIGKILL", WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);
}

static void check_refusals(void)
{
    pid_t pid = 0;
    char big[BIG_ARG];
    memset(big, 'a', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    int rc = posix_spawnp(&pid, NAME, NULL, NULL, (char *[]){ (char *)NAME, big, NULL }, environ);
    check("a 600 byte argv is E2BIG", rc == E2BIG);

    rc = posix_spawn(&pid, "/nonexistent/none.dap", NULL, NULL, (char *[]){ "x", NULL }, environ);
    check("a missing program is ENOENT", rc == ENOENT);

    rc = posix_spawnp(&pid, "no_such_program", NULL, NULL, (char *[]){ "x", NULL }, environ);
    check("posix_spawnp of an unknown name is ENOENT", rc == ENOENT);

    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK);
    rc = posix_spawnp(&pid, NAME, NULL, &at, (char *[]){ (char *)NAME, "child", "0", NULL }, environ);
    check("attribute flags other than 0 are EINVAL", rc == EINVAL);
    posix_spawnattr_destroy(&at);

    rc = posix_spawnp(&pid, NAME, NULL, NULL, (char *[]){ (char *)NAME, "a\nb", NULL }, environ);
    check("an argument with a line break is EINVAL", rc == EINVAL);

    int st;
    errno = 0;
    check("no refusal left a child behind", waitpid(-1, &st, WNOHANG) == -1 && errno == ECHILD);
}

static void check_environment(void)
{
    pid_t pid = 0;
    int st = -1;
    char text[SLOT_BUF];

    char *envp[] = { "SPAWN_K=v1", NULL };
    spawn_out("env", &pid, envp, NULL);
    waitpid(pid, &st, 0);
    slurp(OUT_FILE, text, sizeof(text));
    check("an envp replaces the environment", strncmp(text, "K=v1 INH=(none)", 15) == 0);

    setenv("SPAWN_INH", "yes", 1);
    spawn_out("env", &pid, environ, NULL);
    waitpid(pid, &st, 0);
    slurp(OUT_FILE, text, sizeof(text));
    check("environ passes the parent's environment on", strncmp(text, "K=(none) INH=yes", 16) == 0);
    unsetenv("SPAWN_INH");
}

static void *thread_main(void *arg)
{
    int *res = arg;
    res[0] = (int)getpid();
    pid_t pid = 0;
    res[1] = posix_spawnp(&pid, NAME, NULL, NULL,
                          (char *[]){ (char *)NAME, "child", "0", NULL }, environ);
    return NULL;
}

static void check_thread(void)
{
    int res[2] = { 0, 0 };
    pthread_t t;
    if (pthread_create(&t, NULL, thread_main, res) != 0) {
        check("create a thread", 0);
        return;
    }
    pthread_join(t, NULL);
    check("a thread of this app has this app's pid", res[0] == (int)getpid());
    check("a thread cannot spawn: EPERM", res[1] == EPERM);
}

static void check_children_bound(void)
{
    pid_t kids[MAX_KIDS];
    int n = 0, rc = 0;
    for (; n < MAX_KIDS; n++) {
        rc = posix_spawnp(&kids[n], NAME, NULL, NULL,
                          (char *[]){ (char *)NAME, "child", "long", NULL }, environ);
        if (rc != 0) break;
    }
    say("-- a child per line above: the parent holds them until killed --\r\n");
    check("the caller's children are bounded: EAGAIN (RAM may refuse sooner: ENOMEM)",
          n > 0 && (rc == EAGAIN || rc == ENOMEM));
    for (int i = 0; i < n; i++) kill(kids[i], SIGKILL);
    reap_all();
    int st;
    errno = 0;
    check("every child was reaped", waitpid(-1, &st, 0) == -1 && errno == ECHILD);
}

int main_checks(void)
{
    check_exit_and_ids();
    check_wnohang();
    check_stdout_flows();
    check_file_actions();
    check_unchanged_bin();
    check_ends();
    check_refusals();
    check_environment();
    check_thread();
    check_children_bound();

    unlink(OUT_FILE);
    unlink(IN_FILE);
    unlink(LS_FILE);

    char line[LINE_MAX_CHARS];
    int n = snprintf(line, sizeof(line), "%s: %d checks, %d failed\r\n", NAME, s_checks, s_failed);
    write(STDOUT_FILENO, line, (size_t)n);
    return s_failed != 0;
}

void app_main(void)
{
    static char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *cwd = NULL, *argv[ARGV_MAX];
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, ARGV_MAX);

    if (argc >= 3 && strcmp(argv[1], "child") == 0) exit(child_main(argv[2]));
    exit(main_checks());
}
