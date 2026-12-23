/*
 * SHELL-SPAWN-01: the records behind duneos_child_spawn/wait/stop, from the
 * shipped child_table.c.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>

#include "duneos/child_table.h"
#include "tassert.h"

static int p1, p2, s1, s2, s3;
#define PARENT_A ((const void *)&p1)
#define PARENT_B ((const void *)&p2)
#define SLOT1    ((const void *)&s1)
#define SLOT2    ((const void *)&s2)
#define SLOT3    ((const void *)&s3)

static duneos_child_t *start(duneos_child_table_t *t, const void *parent, const void *slot,
                             uint32_t gen)
{
    int err;
    duneos_child_t *c = duneos_child_reserve(t, parent, &err);
    CHECK(c != NULL);
    if (c) duneos_child_bind(c, slot, gen);
    return c;
}

static void test_spawn_registers(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    duneos_child_t *c = start(&t, PARENT_A, SLOT1, 1);
    CHECK(c && c->pid > 0);
    CHECK(duneos_child_by_slot(&t, SLOT1, 1) == c);
    CHECK(duneos_child_of(&t, PARENT_A, c->pid) == c);
}

static void test_children_per_parent_bounded(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    int err = 0;
    for (int i = 0; i < DUNEOS_CHILD_PER_PARENT; i++) {
        CHECK(duneos_child_reserve(&t, PARENT_A, &err) != NULL);
        CHECK_INT(err, 0);
    }
    CHECK(duneos_child_reserve(&t, PARENT_A, &err) == NULL);
    CHECK_INT(err, -EBUSY);
    /* Another parent still has room until the table itself is full. */
    for (int i = 0; i < DUNEOS_CHILD_MAX - DUNEOS_CHILD_PER_PARENT; i++)
        CHECK(duneos_child_reserve(&t, PARENT_B, &err) != NULL);
    CHECK(duneos_child_reserve(&t, PARENT_B, &err) == NULL);
    CHECK_INT(err, -EMFILE);
}

static void test_foreign_or_unknown_pid(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    duneos_child_t *c = start(&t, PARENT_A, SLOT1, 1);
    const void *slot;
    uint32_t gen;
    int code, err;
    void *ext;
    CHECK(duneos_child_of(&t, PARENT_B, c->pid) == NULL);
    CHECK(duneos_child_of(&t, PARENT_A, c->pid + 100) == NULL);
    CHECK_INT(duneos_child_request_stop(&t, PARENT_B, c->pid, 130, &slot, &gen), -ECHILD);
    CHECK_INT(duneos_child_take(&t, PARENT_B, c->pid, &code, &ext), -ECHILD);
    CHECK_INT(duneos_child_take(&t, PARENT_A, 999, &code, &ext), -ECHILD);
    (void)err;
}

static void test_code_delivered_once_after_reap(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    duneos_child_t *c = start(&t, PARENT_A, SLOT1, 1);
    int pid = c->pid, code = -1, final;
    void *ext = NULL;
    bool release;
    CHECK_INT(duneos_child_take(&t, PARENT_A, pid, &code, &ext), -EAGAIN);
    CHECK(duneos_child_finish(&t, SLOT1, 1, 7, &final, &ext, &release));
    CHECK(!release);
    CHECK_INT(final, 7);
    CHECK_INT(duneos_child_take(&t, PARENT_A, pid, &code, &ext), 0);
    CHECK_INT(code, 7);
    CHECK_INT(duneos_child_take(&t, PARENT_A, pid, &code, &ext), -ECHILD);
    /* The record is free again for the parent's next command. */
    CHECK(start(&t, PARENT_A, SLOT1, 2) != NULL);
}

static void test_stop_codes(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    duneos_child_t *c = start(&t, PARENT_A, SLOT1, 1);
    const void *slot = NULL;
    uint32_t gen = 0;
    int final;
    void *ext;
    bool release;
    CHECK_INT(duneos_child_request_stop(&t, PARENT_A, c->pid, DUNEOS_CHILD_EXIT_INTR,
                                        &slot, &gen), 0);
    CHECK(slot == SLOT1 && gen == 1);
    CHECK(duneos_child_finish(&t, SLOT1, 1, 0, &final, &ext, &release));
    CHECK_INT(final, 130);

    duneos_child_t *d = start(&t, PARENT_A, SLOT2, 1);
    (void)d;
    CHECK(duneos_child_mark_stop_slot(&t, SLOT2, 1, DUNEOS_CHILD_EXIT_TERM));
    CHECK(duneos_child_finish(&t, SLOT2, 1, 0, &final, &ext, &release));
    CHECK_INT(final, 143);

    /* The first request wins. */
    duneos_child_t *e = start(&t, PARENT_B, SLOT3, 1);
    CHECK_INT(duneos_child_request_stop(&t, PARENT_B, e->pid, 130, &slot, &gen), 0);
    CHECK(duneos_child_mark_stop_slot(&t, SLOT3, 1, 143));
    CHECK(duneos_child_finish(&t, SLOT3, 1, 0, &final, &ext, &release));
    CHECK_INT(final, 130);
}

static void test_service_is_not_a_child(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    /* A stop by name of a slot that is no foreground child: not marked, so the
     * supervisor leaves its stopped record. */
    CHECK(!duneos_child_mark_stop_slot(&t, SLOT1, 1, DUNEOS_CHILD_EXIT_TERM));
    int final;
    void *ext;
    bool release;
    CHECK(!duneos_child_finish(&t, SLOT1, 1, 0, &final, &ext, &release));
}

static void test_reaped_parent_marks_children(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    int marker_running, marker_done;
    duneos_child_t *run = start(&t, PARENT_A, SLOT1, 1);
    run->ext = &marker_running;
    duneos_child_t *done = start(&t, PARENT_A, SLOT2, 1);
    done->ext = &marker_done;
    int final;
    void *ext;
    bool release;
    duneos_child_finish(&t, SLOT2, 1, 0, &final, &ext, &release);

    duneos_child_gone_t gone[DUNEOS_CHILD_MAX];
    CHECK_INT(duneos_child_parent_gone(&t, PARENT_A, gone), 2);
    int stops = 0, releases = 0;
    for (int i = 0; i < 2; i++) {
        if (gone[i].stop) { stops++; CHECK(gone[i].slot == SLOT1 && gone[i].gen == 1); }
        else              { releases++; CHECK(gone[i].ext == &marker_done); }
    }
    CHECK_INT(stops, 1);
    CHECK_INT(releases, 1);

    /* The running one is an orphan now: its exit releases the record with no code. */
    CHECK(duneos_child_finish(&t, SLOT1, 1, 0, &final, &ext, &release));
    CHECK(release);
    CHECK_INT(final, 143);
    CHECK(ext == &marker_running);
}

static void test_stale_generation_ignored(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    start(&t, PARENT_A, SLOT1, 5);
    int final;
    void *ext;
    bool release;
    CHECK(duneos_child_by_slot(&t, SLOT1, 4) == NULL);
    CHECK(!duneos_child_finish(&t, SLOT1, 4, 0, &final, &ext, &release));
    CHECK(!duneos_child_mark_stop_slot(&t, SLOT1, 4, 143));
    CHECK(duneos_child_by_slot(&t, SLOT1, 5) != NULL);
}

static void test_args_file_is_per_child(void)
{
    char buf[40];
    CHECK_STR(duneos_child_args_open_path("/tmp/.exec_args", 7, O_RDONLY, buf, sizeof(buf)),
              "/tmp/.exec_args.7");
    /* not a child (no pid), or another file: the path as asked */
    const char *p = "/tmp/.exec_args";
    /* a child staging the args of the one it spawns writes the shared name */
    CHECK(duneos_child_args_open_path(p, 7, O_WRONLY | O_CREAT | O_TRUNC, buf, sizeof(buf)) == p);
    CHECK(duneos_child_args_open_path(p, 7, O_RDWR, buf, sizeof(buf)) == p);
    CHECK(duneos_child_args_open_path(p, 0, O_RDONLY, buf, sizeof(buf)) == p);
    p = "/tmp/other";
    CHECK(duneos_child_args_open_path(p, 7, O_RDONLY, buf, sizeof(buf)) == p);
    duneos_child_args_name(12, buf, sizeof(buf));
    CHECK_STR(buf, "/tmp/.exec_args.12");
}


/* ----- POSIX-05: waitpid over the parent's children ------------------------ */

static void end_child(duneos_child_table_t *t, const void *slot, uint32_t gen, int code)
{
    int final;
    void *ext;
    bool release;
    CHECK(duneos_child_finish_ex(t, slot, gen, code, false, &final, &ext, &release));
}

static void test_reap_nohang_and_once(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    duneos_child_t *c = start(&t, PARENT_A, SLOT1, 1);
    int pid = c->pid, reaped = -1, code = -1;
    bool forced;
    void *ext;

    CHECK_INT(duneos_child_reap(&t, PARENT_A, pid, DUNEOS_WNOHANG, &reaped, &code, &forced, &ext), 0);
    CHECK_INT(reaped, 0);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, pid, 0, &reaped, &code, &forced, &ext), -EAGAIN);

    end_child(&t, SLOT1, 1, 7);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, pid, DUNEOS_WNOHANG, &reaped, &code, &forced, &ext), 0);
    CHECK_INT(reaped, pid);
    CHECK_INT(code, 7);
    CHECK(!forced);
    /* the status is delivered once */
    CHECK_INT(duneos_child_reap(&t, PARENT_A, pid, 0, &reaped, &code, &forced, &ext), -ECHILD);
    CHECK_INT(reaped, 0);
}

static void test_reap_any(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    int reaped, code;
    bool forced;
    void *ext;

    CHECK_INT(duneos_child_reap(&t, PARENT_A, -1, 0, &reaped, &code, &forced, &ext), -ECHILD);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, -1, DUNEOS_WNOHANG, &reaped, &code, &forced, &ext),
              -ECHILD);

    duneos_child_t *a = start(&t, PARENT_A, SLOT1, 1);
    duneos_child_t *b = start(&t, PARENT_A, SLOT2, 1);
    int pa = a->pid, pb = b->pid;
    duneos_child_t *other = start(&t, PARENT_B, SLOT3, 1);
    int po = other->pid;

    CHECK_INT(duneos_child_reap(&t, PARENT_A, -1, 0, &reaped, &code, &forced, &ext), -EAGAIN);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, -1, DUNEOS_WNOHANG, &reaped, &code, &forced, &ext), 0);
    CHECK_INT(reaped, 0);

    end_child(&t, SLOT2, 1, 3);
    end_child(&t, SLOT3, 1, 9);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, -1, 0, &reaped, &code, &forced, &ext), 0);
    CHECK_INT(reaped, pb);
    CHECK_INT(code, 3);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, -1, DUNEOS_WNOHANG, &reaped, &code, &forced, &ext), 0);
    CHECK_INT(reaped, 0);

    /* the other parent's child is not ours, running or reaped */
    CHECK_INT(duneos_child_reap(&t, PARENT_A, po, 0, &reaped, &code, &forced, &ext), -ECHILD);
    end_child(&t, SLOT1, 1, 0);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, -1, 0, &reaped, &code, &forced, &ext), 0);
    CHECK_INT(reaped, pa);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, -1, 0, &reaped, &code, &forced, &ext), -ECHILD);
    CHECK_INT(duneos_child_reap(&t, PARENT_B, -1, 0, &reaped, &code, &forced, &ext), 0);
    CHECK_INT(reaped, po);
}

static void test_reap_refusals(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    duneos_child_t *c = start(&t, PARENT_A, SLOT1, 1);
    int pid = c->pid, reaped = 5, code;
    bool forced;
    void *ext;

    CHECK_INT(duneos_child_reap(&t, PARENT_A, 0, 0, &reaped, &code, &forced, &ext), -EINVAL);
    CHECK_INT(reaped, 0);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, -2, 0, &reaped, &code, &forced, &ext), -EINVAL);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, -1000, 0, &reaped, &code, &forced, &ext), -EINVAL);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, pid, 2, &reaped, &code, &forced, &ext), -EINVAL);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, pid, DUNEOS_WNOHANG | 4, &reaped, &code, &forced, &ext),
              -EINVAL);
    CHECK_INT(duneos_child_reap(&t, PARENT_B, pid, 0, &reaped, &code, &forced, &ext), -ECHILD);
    CHECK_INT(duneos_child_reap(&t, PARENT_A, pid + 50, 0, &reaped, &code, &forced, &ext), -ECHILD);
}

/* The wait entry the app reaches takes status and code both optional: the pure
 * reap writes what it is given and the caller decides what to keep. */
static void test_wait_is_any(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    duneos_child_t *c = start(&t, PARENT_A, SLOT1, 1);
    int pid = c->pid, reaped, code;
    bool forced;
    void *ext;
    end_child(&t, SLOT1, 1, 4);
    /* wait(&s) is waitpid(-1, &s, 0): the same call, any child */
    CHECK_INT(duneos_child_reap(&t, PARENT_A, -1, 0, &reaped, &code, &forced, &ext), 0);
    CHECK_INT(reaped, pid);
    CHECK_INT(code, 4);
}

/* ----- POSIX-05: one pid space ---------------------------------------------- */

static void test_pid_space(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);

    /* a launch that is no child asks for a pid from the same counter */
    int first = duneos_child_alloc_pid(&t);
    CHECK(first > DUNEOS_PID_BOOT);
    duneos_child_t *c = start(&t, PARENT_A, SLOT1, 1);
    CHECK_INT(c->pid, first + 1);
    int service = duneos_child_alloc_pid(&t);
    CHECK_INT(service, first + 2);
    /* a relaunch is a new launch: a new pid */
    int again = duneos_child_alloc_pid(&t);
    CHECK(again != service);

    /* no two live apps share a pid, and the boot context's is never given */
    int seen[64];
    for (int i = 0; i < 64; i++) {
        seen[i] = duneos_child_alloc_pid(&t);
        CHECK(seen[i] != DUNEOS_PID_BOOT);
        for (int j = 0; j < i; j++) CHECK(seen[i] != seen[j]);
    }
}

static void test_pid_counter_wraps_past_boot(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    t.next_pid = INT_MAX;
    CHECK_INT(duneos_child_alloc_pid(&t), INT_MAX);
    int next = duneos_child_alloc_pid(&t);
    CHECK(next > DUNEOS_PID_BOOT);
    CHECK(next != DUNEOS_PID_BOOT);
}

static int g_live_pid;

static bool live_pid_hook(int pid)
{
    return pid == g_live_pid;
}

static void test_pid_wrap_skips_live_pids(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);

    int err;
    t.next_pid = INT_MAX;
    duneos_child_t *c = duneos_child_reserve(&t, PARENT_A, &err);
    CHECK_INT(c->pid, INT_MAX);
    duneos_child_bind(c, SLOT1, 1);

    t.next_pid = DUNEOS_PID_BOOT + 1;
    duneos_child_t *d = duneos_child_reserve(&t, PARENT_A, &err);
    CHECK_INT(d->pid, DUNEOS_PID_BOOT + 1);

    g_live_pid = DUNEOS_PID_BOOT + 2;
    t.pid_in_use = live_pid_hook;
    t.next_pid   = INT_MAX;
    /* INT_MAX (a child), 2 (a child) and 3 (the hook's) are all held: the first free is 4 */
    CHECK_INT(duneos_child_alloc_pid(&t), DUNEOS_PID_BOOT + 3);
    CHECK_INT(t.next_pid, DUNEOS_PID_BOOT + 4);

    /* once the long-lived child is gone its number is free again */
    duneos_child_abort(c);
    t.next_pid = INT_MAX;
    CHECK_INT(duneos_child_alloc_pid(&t), INT_MAX);
}

static void test_getppid(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    int parent_pid = duneos_child_alloc_pid(&t);

    /* an app no app started: the boot context */
    CHECK_INT(duneos_child_getppid(NULL), DUNEOS_PID_BOOT);

    int err;
    duneos_child_t *c = duneos_child_reserve(&t, PARENT_A, &err);
    c->ppid = parent_pid;
    duneos_child_bind(c, SLOT1, 1);
    CHECK_INT(duneos_child_getppid(c), parent_pid);

    /* its parent is gone: adopted by pid 1 */
    duneos_child_gone_t gone[DUNEOS_CHILD_MAX];
    CHECK_INT(duneos_child_parent_gone(&t, PARENT_A, gone), 1);
    CHECK_INT(duneos_child_getppid(c), DUNEOS_PID_BOOT);
}

/* PROC-01: the task a record's parent is, mapped to that parent's slot. */
static const void *slot_of(const void *task, void *ctx)
{
    (void)ctx;
    if (task == PARENT_A) return SLOT1;
    if (task == PARENT_B) return SLOT2;
    return NULL;
}

/* `kill usb_shell` runs as a child (SLOT2) of the shell (SLOT1, task PARENT_A). */
static void test_chain_reaches_ancestor_shell(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    start(&t, PARENT_A, SLOT2, 1);

    CHECK(duneos_child_chain_reaches(&t, SLOT2, SLOT2, slot_of, NULL));
    CHECK(duneos_child_chain_reaches(&t, SLOT2, SLOT1, slot_of, NULL));
    CHECK(!duneos_child_chain_reaches(&t, SLOT2, SLOT3, slot_of, NULL));
    CHECK(!duneos_child_chain_reaches(&t, SLOT1, SLOT2, slot_of, NULL));
    CHECK(!duneos_child_chain_reaches(&t, NULL, SLOT1, slot_of, NULL));
}

static void test_signal_guard_refuses_the_caller_and_its_ancestors(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    start(&t, PARENT_A, SLOT2, 1);

    CHECK_INT(duneos_child_signal_guard(&t, SLOT2, SLOT2, slot_of, NULL), -EBUSY);
    CHECK_INT(duneos_child_signal_guard(&t, SLOT2, SLOT1, slot_of, NULL), -EBUSY);
    CHECK_INT(duneos_child_signal_guard(&t, SLOT2, SLOT3, slot_of, NULL), 0);
    CHECK_INT(duneos_child_signal_guard(&t, SLOT1, SLOT2, slot_of, NULL), 0);
}

static void test_chain_reaches_grandparent_and_orphan(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    duneos_child_t *mid = start(&t, PARENT_A, SLOT2, 1);
    start(&t, PARENT_B, SLOT3, 1);

    CHECK(duneos_child_chain_reaches(&t, SLOT3, SLOT1, slot_of, NULL));
    mid->orphan = true;
    CHECK(!duneos_child_chain_reaches(&t, SLOT3, SLOT1, slot_of, NULL));
    CHECK(duneos_child_chain_reaches(&t, SLOT3, SLOT2, slot_of, NULL));
}

int main(void)
{
    test_args_file_is_per_child();
    test_spawn_registers();
    test_children_per_parent_bounded();
    test_foreign_or_unknown_pid();
    test_code_delivered_once_after_reap();
    test_stop_codes();
    test_service_is_not_a_child();
    test_reaped_parent_marks_children();
    test_stale_generation_ignored();
    test_reap_nohang_and_once();
    test_reap_any();
    test_reap_refusals();
    test_wait_is_any();
    test_pid_space();
    test_pid_counter_wraps_past_boot();
    test_pid_wrap_skips_live_pids();
    test_getppid();
    test_chain_reaches_ancestor_shell();
    test_signal_guard_refuses_the_caller_and_its_ancestors();
    test_chain_reaches_grandparent_and_orphan();
    return t_report("test_child_wait");
}
