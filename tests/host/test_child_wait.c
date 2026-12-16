/*
 * SHELL-SPAWN-01: the records behind duneos_child_spawn/wait/stop, from the
 * shipped child_table.c.
 */
#include <errno.h>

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
    CHECK_STR(duneos_child_args_open_path("/tmp/.exec_args", 7, buf, sizeof(buf)),
              "/tmp/.exec_args.7");
    /* not a child (no pid), or another file: the path as asked */
    const char *p = "/tmp/.exec_args";
    CHECK(duneos_child_args_open_path(p, 0, buf, sizeof(buf)) == p);
    p = "/tmp/other";
    CHECK(duneos_child_args_open_path(p, 7, buf, sizeof(buf)) == p);
    duneos_child_args_name(12, buf, sizeof(buf));
    CHECK_STR(buf, "/tmp/.exec_args.12");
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
    return t_report("test_child_wait");
}
