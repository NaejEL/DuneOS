#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../harness/psx.h"

extern char **environ;

#define NAME       "posixts_spawn"
#define PATH_CHARS 160
#define OUT_NAME   "posixts_spawn.out"
#define IN_NAME    "posixts_spawn.in"
#define SETTLE_MS  300

#define LONG_MS    3000
#define KILL_WAIT  2000

/* ----- the child side: run as `posixts_spawn child <mode>` ---------------- */

static void *spin_until_the_app_ends(void *arg)
{
    (void)arg;
    for (;;) psx_sleep_ms(5);
    return NULL;
}

/* Two threads wait on one cond with one mutex, in 2 ms slices, never signalled.
 * Each slice returns with the mutex held and reaches a safe point; the other
 * thread is either in its slice or blocked re-locking the mutex. When the app
 * ends, the thread that sees the stop first leaves at a cond safe point: if it
 * kept the mutex, the other could never return from its wait and would be
 * deleted by force. By construction one of them always is that first. */
static pthread_mutex_t g_cond_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cond_c = PTHREAD_COND_INITIALIZER;
static int             g_cond_started;

static void *wait_on_cond_forever(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_cond_m);
    __atomic_add_fetch(&g_cond_started, 1, __ATOMIC_SEQ_CST);
    for (;;) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_nsec += 2 * 1000000L;
        if (until.tv_nsec >= 1000000000L) {
            until.tv_sec++;
            until.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&g_cond_c, &g_cond_m, &until);
    }
    return NULL;
}

static int child_main(const char *mode)
{
    char out[PATH_CHARS], line[64];
    if (strcmp(mode, "condmutex") == 0) {
        pthread_t t[2];
        for (int i = 0; i < 2; i++)
            if (pthread_create(&t[i], NULL, wait_on_cond_forever, NULL) != 0) exit(98);
        for (int w = 0; __atomic_load_n(&g_cond_started, __ATOMIC_SEQ_CST) < 2; w++) {
            if (w > 1000) exit(97);
            psx_sleep_ms(5);
        }
        psx_sleep_ms(20);
        exit(0);
    }
    if (strcmp(mode, "exit3") == 0) exit(3);
    if (strcmp(mode, "_exit4") == 0) _exit(4);
    if (strcmp(mode, "_Exit5") == 0) _Exit(5);
    if (strcmp(mode, "abort") == 0) abort();
    if (strcmp(mode, "long") == 0) {
        psx_sleep_ms(LONG_MS);
        exit(5);
    }
    if (strcmp(mode, "leakthread") == 0) {
        pthread_t t;
        if (pthread_create(&t, NULL, spin_until_the_app_ends, NULL) != 0) exit(98);
        psx_sleep_ms(50);
        exit(0);
    }
    if (strcmp(mode, "sleep") == 0) {
        psx_sleep_ms(SETTLE_MS);
        exit(5);
    }
    if (strcmp(mode, "ids") == 0) {
        psx_path(out, sizeof(out), psx_tmp(), OUT_NAME);
        int fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int n = snprintf(line, sizeof(line), "%d %d", (int)getpid(), (int)getppid());
        if (fd >= 0) {
            write(fd, line, (size_t)n);
            close(fd);
        }
        exit(0);
    }
    if (strcmp(mode, "cat") == 0) {
        char buf[32];
        ssize_t n = read(0, buf, sizeof(buf));
        if (n > 0) write(1, buf, (size_t)n);
        exit(0);
    }
    exit(99);
}

/* ----- the parent side ---------------------------------------------------- */

static int spawn_mode(const char *mode, pid_t *pid, const posix_spawn_file_actions_t *fa,
                      const posix_spawnattr_t *attr)
{
    char *argv[] = { (char *)NAME, "child", (char *)mode, NULL };
    return posix_spawnp(pid, NAME, fa, attr, argv, environ);
}

static int slurp(const char *path, char *buf, size_t n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t got = read(fd, buf, n - 1);
    close(fd);
    if (got < 0) got = 0;
    buf[got] = '\0';
    return (int)got;
}

PSX_CASE_BOARD(spawn_exit_status, "posix_spawnp,waitpid,wait,getpid,getppid",
               "spawns a DuneOS app image; a host has none")
{
    pid_t pid = 0;
    char out[PATH_CHARS], text[64], want[64];
    psx_path(out, sizeof(out), psx_tmp(), OUT_NAME);
    unlink(out);
    PSX_REQUIRE(spawn_mode("ids", &pid, NULL, NULL) == 0);
    PSX_CHECK(pid > 0);
    int st = -1;
    PSX_CHECK(waitpid(pid, &st, 0) == pid);
    PSX_CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    PSX_CHECK(slurp(out, text, sizeof(text)) > 0);
    snprintf(want, sizeof(want), "%d %d", (int)pid, (int)getpid());
    PSX_CHECK(strcmp(text, want) == 0);
    unlink(out);

    errno = 0;
    PSX_CHECK(waitpid(pid, &st, 0) == -1 && errno == ECHILD);
    errno = 0;
    PSX_CHECK(wait(&st) == -1 && errno == ECHILD);
    PSX_REQUIRE(spawn_mode("exit3", &pid, NULL, NULL) == 0);
    pid_t got = wait(&st);
    PSX_CHECK(got == pid && WIFEXITED(st) && WEXITSTATUS(st) == 3);
    return PSX_PASS;
}

PSX_CASE_BOARD(spawn_by_path, "posix_spawn,waitpid",
               "spawns a DuneOS app image; a host has none")
{
    static const char *const dirs[] = { "/sd/apps/", "/sd/bin/", "/bin/" };
    char path[PATH_CHARS];
    pid_t pid = 0;
    int rc = ENOENT;
    char *argv[] = { (char *)NAME, "child", "exit3", NULL };
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]) && rc == ENOENT; i++) {
        snprintf(path, sizeof(path), "%s%s.dap", dirs[i], NAME);
        rc = posix_spawn(&pid, path, NULL, NULL, argv, environ);
    }
    PSX_REQUIRE(rc != ENOENT);
    PSX_CHECK(rc == 0);
    int st = -1;
    PSX_CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 3);
    rc = posix_spawn(&pid, "/sd/apps/no_such_app.dap", NULL, NULL, argv, environ);
    PSX_CHECK(rc == ENOENT);
    return PSX_PASS;
}

PSX_CASE_BOARD(spawn_file_actions,
               "posix_spawn_file_actions_init,posix_spawn_file_actions_destroy,posix_spawn_file_actions_addopen,posix_spawn_file_actions_adddup2,posix_spawn_file_actions_addclose,posix_spawnp,waitpid",
               "spawns a DuneOS app image; a host has none")
{
    char in[PATH_CHARS], out[PATH_CHARS], text[32];
    psx_path(in, sizeof(in), psx_tmp(), IN_NAME);
    psx_path(out, sizeof(out), psx_tmp(), OUT_NAME);
    int fd = open(in, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    PSX_REQUIRE(fd >= 0);
    write(fd, "hello", 5);
    close(fd);
    int ofd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    PSX_REQUIRE(ofd >= 0);

    posix_spawn_file_actions_t fa;
    PSX_REQUIRE(posix_spawn_file_actions_init(&fa) == 0);
    PSX_CHECK(posix_spawn_file_actions_addopen(&fa, 0, in, O_RDONLY, 0) == 0);
    PSX_CHECK(posix_spawn_file_actions_adddup2(&fa, ofd, 1) == 0);
    pid_t pid = 0;
    int rc = spawn_mode("cat", &pid, &fa, NULL);
    PSX_CHECK(rc == 0);
    int st = -1;
    if (rc == 0) waitpid(pid, &st, 0);
    PSX_CHECK(posix_spawn_file_actions_destroy(&fa) == 0);
    close(ofd);
    PSX_CHECK(slurp(out, text, sizeof(text)) == 5 && strcmp(text, "hello") == 0);

    PSX_REQUIRE(posix_spawn_file_actions_init(&fa) == 0);
    PSX_CHECK(posix_spawn_file_actions_addclose(&fa, 0) == 0);
    rc = spawn_mode("exit3", &pid, &fa, NULL);
    PSX_CHECK(rc == 0);
    if (rc == 0) waitpid(pid, &st, 0);
    PSX_CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 3);
    posix_spawn_file_actions_destroy(&fa);
    unlink(in);
    unlink(out);
    return PSX_PASS;
}

PSX_CASE_BOARD(spawn_attr_basic,
               "posix_spawnattr_init,posix_spawnattr_destroy,posix_spawnattr_setflags,posix_spawnattr_getflags,posix_spawnattr_setpgroup,posix_spawnattr_getpgroup,posix_spawnp",
               "spawns a DuneOS app image; a host has none")
{
    posix_spawnattr_t at;
    PSX_REQUIRE(posix_spawnattr_init(&at) == 0);
    short flags = -1;
    PSX_CHECK(posix_spawnattr_getflags(&at, &flags) == 0 && flags == 0);
    PSX_CHECK(posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK) == 0);
    PSX_CHECK(posix_spawnattr_getflags(&at, &flags) == 0 && flags == POSIX_SPAWN_SETSIGMASK);
    pid_t group = -1;
    PSX_CHECK(posix_spawnattr_setpgroup(&at, 0) == 0);
    PSX_CHECK(posix_spawnattr_getpgroup(&at, &group) == 0 && group == 0);
    PSX_CHECK(posix_spawnattr_setflags(&at, 0) == 0);
    pid_t pid = 0;
    PSX_REQUIRE(spawn_mode("exit3", &pid, NULL, &at) == 0);
    int st = -1;
    PSX_CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 3);
    PSX_CHECK(posix_spawnattr_destroy(&at) == 0);
    return PSX_PASS;
}

PSX_CASE_BOARD(spawn_attr_sched,
               "posix_spawnattr_setschedparam,posix_spawnattr_getschedparam,posix_spawnattr_setschedpolicy,posix_spawnattr_getschedpolicy,posix_spawnattr_init,posix_spawnattr_destroy",
               "spawns a DuneOS app image; a host has none")
{
    posix_spawnattr_t at;
    PSX_REQUIRE(posix_spawnattr_init(&at) == 0);
    struct sched_param sp, got;
    memset(&sp, 0, sizeof(sp));
    memset(&got, 0xff, sizeof(got));
    PSX_CHECK(posix_spawnattr_setschedparam(&at, &sp) == 0);
    PSX_CHECK(posix_spawnattr_getschedparam(&at, &got) == 0 && got.sched_priority == 0);
    int policy = -1;
    PSX_CHECK(posix_spawnattr_setschedpolicy(&at, SCHED_OTHER) == 0);
    PSX_CHECK(posix_spawnattr_getschedpolicy(&at, &policy) == 0 && policy == SCHED_OTHER);
    PSX_CHECK(posix_spawnattr_destroy(&at) == 0);
    return PSX_PASS;
}

PSX_CASE_BOARD(spawn_attr_signals,
               "posix_spawnattr_setsigdefault,posix_spawnattr_getsigdefault,posix_spawnattr_setsigmask,posix_spawnattr_getsigmask,posix_spawnattr_init,posix_spawnattr_destroy",
               "spawns a DuneOS app image; a host has none")
{
    posix_spawnattr_t at;
    PSX_REQUIRE(posix_spawnattr_init(&at) == 0);
    sigset_t set, back;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    PSX_CHECK(posix_spawnattr_setsigdefault(&at, &set) == 0);
    sigemptyset(&back);
    PSX_CHECK(posix_spawnattr_getsigdefault(&at, &back) == 0 && sigismember(&back, SIGUSR1) == 1);
    PSX_CHECK(posix_spawnattr_setsigmask(&at, &set) == 0);
    sigemptyset(&back);
    PSX_CHECK(posix_spawnattr_getsigmask(&at, &back) == 0 && sigismember(&back, SIGUSR1) == 1);
    PSX_CHECK(posix_spawnattr_destroy(&at) == 0);
    return PSX_PASS;
}

PSX_CASE_BOARD(spawn_end_modes, "exit,_exit,_Exit,waitpid,posix_spawnp",
               "spawns a DuneOS app image; a host has none")
{
    pid_t pid = 0;
    int st = -1;
    PSX_REQUIRE(spawn_mode("exit3", &pid, NULL, NULL) == 0);
    PSX_CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 3);
    PSX_REQUIRE(spawn_mode("_exit4", &pid, NULL, NULL) == 0);
    PSX_CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 4);
    PSX_REQUIRE(spawn_mode("_Exit5", &pid, NULL, NULL) == 0);
    PSX_CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 5);
    return PSX_PASS;
}

PSX_CASE_BOARD(spawn_abort_status, "abort,waitpid,posix_spawnp",
               "spawns a DuneOS app image; a host has none")
{
    pid_t pid = 0;
    int st = -1;
    PSX_REQUIRE(spawn_mode("abort", &pid, NULL, NULL) == 0);
    PSX_CHECK(waitpid(pid, &st, 0) == pid);
    /* The child ended itself with 128 + SIGABRT: DuneOS reports it as an exit,
     * where POSIX says WIFSIGNALED with SIGABRT (the inventory names it). */
    PSX_CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 128 + SIGABRT);
    return PSX_PASS;
}

PSX_CASE_BOARD(spawn_kill_child, "kill,waitpid,posix_spawnp",
               "spawns a DuneOS app image; a host has none")
{
    pid_t pid = 0;
    int st = -1;
    PSX_REQUIRE(spawn_mode("long", &pid, NULL, NULL) == 0);
    PSX_CHECK(kill(pid, 0) == 0);
    errno = 0;
    PSX_CHECK(kill(pid, 9999) == -1 && errno == EINVAL);
    long start = psx_now_ms();
    PSX_CHECK(kill(pid, SIGTERM) == 0);
    PSX_CHECK(waitpid(pid, &st, 0) == pid);
    PSX_CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM);
    PSX_CHECK(psx_now_ms() - start < KILL_WAIT);
    errno = 0;
    PSX_CHECK(kill(pid, 0) == -1 && errno == ESRCH);
    return PSX_PASS;
}

/* The child ends with a thread still running. The thread's code and stack lie in
 * the child's pools, which the next launch reuses: this case once reset the board
 * during the launch after it. */
PSX_CASE_BOARD(spawn_exit_with_live_thread, "pthread_create,posix_spawnp,waitpid,exit",
               "spawns a DuneOS app image; a host has none")
{
    pid_t pid = 0;
    int st = -1;
    for (int round = 0; round < 3; round++) {
        PSX_REQUIRE(spawn_mode("leakthread", &pid, NULL, NULL) == 0);
        PSX_CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
        PSX_REQUIRE(spawn_mode("exit3", &pid, NULL, NULL) == 0);
        PSX_CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 3);
    }
    return PSX_PASS;
}

/* Two threads of the child wait on one cond and mutex when the child ends. Both
 * must leave at a safe point: the child's klog says "they left at a safe point",
 * never "stopped by force" (read by the board run). */
PSX_CASE_BOARD(spawn_exit_with_cond_waiters, "pthread_cond_timedwait,pthread_mutex_lock,posix_spawnp,waitpid,exit",
               "spawns a DuneOS app image; a host has none")
{
    pid_t pid = 0;
    int st = -1;
    for (int round = 0; round < 3; round++) {
        PSX_REQUIRE(spawn_mode("condmutex", &pid, NULL, NULL) == 0);
        PSX_CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    }
    return PSX_PASS;
}

PSX_CASE_BOARD(spawn_wait_options, "waitpid,wait,posix_spawnp",
               "spawns a DuneOS app image; a host has none")
{
    pid_t pid = 0;
    int st = -1;
    errno = 0;
    PSX_CHECK(waitpid(-1, &st, 0) == -1 && errno == ECHILD);
    errno = 0;
    PSX_CHECK(waitpid(-1, &st, 0x40) == -1 && errno == EINVAL);
    PSX_REQUIRE(spawn_mode("sleep", &pid, NULL, NULL) == 0);
    PSX_CHECK(waitpid(pid, &st, WNOHANG) == 0);
    PSX_CHECK(waitpid(-1, &st, 0) == pid);
    PSX_CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 5);
    errno = 0;
    PSX_CHECK(wait(&st) == -1 && errno == ECHILD);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_spawn_exit_status, &psx_d_spawn_by_path, &psx_d_spawn_file_actions,
    &psx_d_spawn_attr_basic,  &psx_d_spawn_attr_sched, &psx_d_spawn_attr_signals,
    &psx_d_spawn_end_modes,   &psx_d_spawn_abort_status, &psx_d_spawn_kill_child,
    &psx_d_spawn_exit_with_live_thread, &psx_d_spawn_exit_with_cond_waiters,
    &psx_d_spawn_wait_options,
};

PSX_MAIN_CHILD("posixts_spawn", s_cases, child_main)
