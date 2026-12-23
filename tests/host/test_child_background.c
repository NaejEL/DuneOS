/*
 * SHELL-RUN-01 AC7: a shell job (`cmd &`) with no heap_size does not borrow the
 * captured pool, and a foreground child started after it does. The launch decision
 * is duneos_child_wants_cappool (child_table.c), the lending is captured_pool.c;
 * both compiled from the shipped source.
 */

#include <errno.h>
#include <stdint.h>

#include "duneos/captured_pool.h"
#include "duneos/child_table.h"
#include "tassert.h"

static int g_pool_marker, g_parent, g_fg_slot, g_bg_slot;

static duneos_cappool_t make_cappool(void)
{
    duneos_cappool_t c = {0};
    c.pool.handle     = &g_pool_marker;
    c.pool.buf        = (uint8_t *)(uintptr_t)0x3FC91000u;
    c.pool.size       = 8192u;
    c.pool.free_empty = 7000;
    return c;
}

/* What launch_policy_keeping does for a child: borrow when it wants the pool. */
static int launch(duneos_cappool_t *pool, const duneos_child_t *c, bool own_pool, void *slot)
{
    if (!duneos_child_wants_cappool(c, own_pool)) return 1;
    duneos_heap_binding_t b = {0};
    return duneos_cappool_lend(pool, slot, &b);
}

static void test_job_does_not_take_the_pool(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    duneos_cappool_t pool = make_cappool();
    int err = 0;

    duneos_child_t *bg = duneos_child_reserve(&t, &g_parent, &err);
    CHECK(bg != NULL);
    bg->background = true;
    CHECK_INT(launch(&pool, bg, false, &g_bg_slot), 1);   /* left alone: no lend */
    CHECK(!pool.lent);

    duneos_child_t *fg = duneos_child_reserve(&t, &g_parent, &err);
    CHECK(fg != NULL);
    CHECK(!fg->background);
    CHECK_INT(launch(&pool, fg, false, &g_fg_slot), 0);   /* lent to the foreground child */
    CHECK(pool.lent);
    CHECK(pool.holder == &g_fg_slot);
}

static void test_reserve_clears_the_mark(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    int err = 0;
    duneos_child_t *c = duneos_child_reserve(&t, &g_parent, &err);
    c->background = true;
    duneos_child_abort(c);
    duneos_child_t *again = duneos_child_reserve(&t, &g_parent, &err);
    CHECK(again == c);
    CHECK(!again->background);
}

static void test_other_launches_keep_their_rule(void)
{
    duneos_child_t c = {0};
    CHECK(duneos_child_wants_cappool(&c, false));    /* a command with no heap_size */
    CHECK(!duneos_child_wants_cappool(&c, true));    /* one with a pool of its own */
    CHECK(!duneos_child_wants_cappool(NULL, false)); /* a service, no child record */
    CHECK_INT(DUNEOS_CHILD_BACKGROUND, -1);
}

int main(void)
{
    test_job_does_not_take_the_pool();
    test_reserve_clears_the_mark();
    test_other_launches_keep_their_rule();
    return t_report("test_child_background");
}
