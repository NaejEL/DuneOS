/*
 * POSIX-05: the status word waitpid reports, from the shipped spawn_core.c and
 * child_table.c, in the encoding of PicoLibc's <sys/_wait.h> (spelled here, so
 * the host libc's own macros are not what is tested).
 */
#include <errno.h>
#include <signal.h>

#include "duneos/child_table.h"
#include "duneos/spawn_core.h"
#include "tassert.h"

#define PW_WIFEXITED(w)    (((w) & 0xff) == 0)
#define PW_WIFSIGNALED(w)  (((w) & 0x7f) > 0 && (((w) & 0x7f) < 0x7f))
#define PW_WEXITSTATUS(w)  (((w) >> 8) & 0xff)
#define PW_WTERMSIG(w)     ((w) & 0x7f)

/* supervisor.h's DUNEOS_EXIT_*: that header does not build on the host. */
#define DUNEOS_EXIT_CRASHED   127
#define DUNEOS_EXIT_STACK_OVF 126
#define DUNEOS_EXIT_WDT       125

static int p1, s1;
#define PARENT ((const void *)&p1)
#define SLOT   ((const void *)&s1)

/* A child from reserve to the status its parent reads. `stop` is the stop code
 * requested before the end (0 for none), `forced` the exit message's flag. */
static int status_of(int code, bool forced, int stop)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    int err;
    duneos_child_t *c = duneos_child_reserve(&t, PARENT, &err);
    duneos_child_bind(c, SLOT, 1);
    int pid = c->pid;
    if (stop) {
        const void *slot;
        uint32_t gen;
        CHECK_INT(duneos_child_request_stop(&t, PARENT, pid, stop, &slot, &gen), 0);
    }
    int final;
    void *ext;
    bool release;
    CHECK(duneos_child_finish_ex(&t, SLOT, 1, code, forced, &final, &ext, &release));
    int got, reaped;
    bool f;
    CHECK_INT(duneos_child_reap(&t, PARENT, pid, 0, &reaped, &got, &f, &ext), 0);
    CHECK_INT(reaped, pid);
    return duneos_wait_status(got, f);
}

static void test_own_exit_codes(void)
{
    static const int codes[] = { 0, 1, 7, 42, 125, 126, 127, 130, 143, 255 };
    for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        int w = status_of(codes[i], false, 0);
        CHECK(PW_WIFEXITED(w));
        CHECK(!PW_WIFSIGNALED(w));
        CHECK_INT(PW_WEXITSTATUS(w), codes[i] & 0xff);
    }
    int w = duneos_wait_status(256 + 9, false);
    CHECK_INT(PW_WEXITSTATUS(w), 9);
}

static void test_forced_ends_are_signals(void)
{
    int w = status_of(0, false, DUNEOS_CHILD_EXIT_INTR);
    CHECK(PW_WIFSIGNALED(w));
    CHECK_INT(PW_WTERMSIG(w), SIGINT);

    w = status_of(0, true, DUNEOS_CHILD_EXIT_TERM);
    CHECK(PW_WIFSIGNALED(w));
    CHECK_INT(PW_WTERMSIG(w), SIGTERM);

    w = status_of(0, false, DUNEOS_CHILD_EXIT_KILL);
    CHECK_INT(PW_WTERMSIG(w), SIGKILL);

    w = status_of(DUNEOS_EXIT_CRASHED, true, 0);
    CHECK(PW_WIFSIGNALED(w));
    CHECK_INT(PW_WTERMSIG(w), SIGSEGV);

    w = status_of(DUNEOS_EXIT_STACK_OVF, true, 0);
    CHECK(PW_WIFSIGNALED(w));
    CHECK_INT(PW_WTERMSIG(w), SIGSEGV);

    w = status_of(DUNEOS_EXIT_WDT, true, 0);
    CHECK(PW_WIFSIGNALED(w));
    CHECK_INT(PW_WTERMSIG(w), SIGKILL);
}

/* The same number, two ends: only the flag tells them apart. */
static void test_value_does_not_decide(void)
{
    int own    = status_of(DUNEOS_EXIT_CRASHED, false, 0);
    int forced = status_of(DUNEOS_EXIT_CRASHED, true, 0);
    CHECK(PW_WIFEXITED(own) && PW_WEXITSTATUS(own) == DUNEOS_EXIT_CRASHED);
    CHECK(PW_WIFSIGNALED(forced));
    CHECK(own != forced);

    own = status_of(130, false, 0);
    CHECK(PW_WIFEXITED(own) && PW_WEXITSTATUS(own) == 130);
}

/* The exit posted after a CPU exception is the kernel's end: the board showed
 * a faulting child reported as exit 127 because the flag was never set. */
static void test_cpu_exception_exit_is_forced(void)
{
    CHECK(duneos_exit_is_kernel_end(DUNEOS_EXIT_CRASHED, true));
    CHECK(!duneos_exit_is_kernel_end(DUNEOS_EXIT_CRASHED, false));
    CHECK(!duneos_exit_is_kernel_end(0, true));
    int w = duneos_wait_status(DUNEOS_EXIT_CRASHED, duneos_exit_is_kernel_end(DUNEOS_EXIT_CRASHED, true));
    CHECK(PW_WIFSIGNALED(w) && PW_WTERMSIG(w) == SIGSEGV);
    w = duneos_wait_status(DUNEOS_EXIT_CRASHED, duneos_exit_is_kernel_end(DUNEOS_EXIT_CRASHED, false));
    CHECK(PW_WIFEXITED(w));
}

/* A full /tmp while staging the args of a child is a limit, not a disk error. */
static void test_stage_errno_is_eagain(void)
{
    CHECK_INT(duneos_spawn_stage_errno(-ENOSPC), -EAGAIN);
    CHECK_INT(duneos_spawn_stage_errno(-EMFILE), -EAGAIN);
    CHECK_INT(duneos_spawn_stage_errno(-ENOMEM), -ENOMEM);
    CHECK_INT(duneos_spawn_stage_errno(0), 0);
}

/* What the shell reads is unchanged: its code, whatever the status says. */
static void test_shell_codes_unchanged(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    int err;
    duneos_child_t *c = duneos_child_reserve(&t, PARENT, &err);
    duneos_child_bind(c, SLOT, 1);
    const void *slot;
    uint32_t gen;
    duneos_child_request_stop(&t, PARENT, c->pid, DUNEOS_CHILD_EXIT_INTR, &slot, &gen);
    int final;
    void *ext;
    bool release;
    duneos_child_finish(&t, SLOT, 1, 0, &final, &ext, &release);
    CHECK_INT(final, 130);
    int code;
    CHECK_INT(duneos_child_take(&t, PARENT, c->pid, &code, &ext), 0);
    CHECK_INT(code, 130);
}

static void test_signal_numbers(void)
{
    CHECK_INT(duneos_exit_signal(130), SIGINT);
    CHECK_INT(duneos_exit_signal(143), SIGTERM);
    CHECK_INT(duneos_exit_signal(137), SIGKILL);
    CHECK_INT(duneos_exit_signal(99), SIGKILL);
}

int main(void)
{
    test_own_exit_codes();
    test_forced_ends_are_signals();
    test_value_does_not_decide();
    test_cpu_exception_exit_is_forced();
    test_stage_errno_is_eagain();
    test_shell_codes_unchanged();
    test_signal_numbers();
    return t_report("test_spawn_status");
}
