/*
 * kernel/duneos_kernel/src/dev_select.c — the devfs select registration table
 * (TWDT-01), compiled from the shipped source.
 */

#include <errno.h>
#include <string.h>

#include "duneos/dev_select.h"
#include "tassert.h"

static int a, b, c, d, e;   /* task handles: only their addresses matter */

static int claim(dev_select_table_t *t, const void *owner, const char *name,
                 fd_set *live, int fd, char *report, size_t rl)
{
    fd_set watch;
    FD_ZERO(&watch);
    FD_SET(fd, &watch);
    return dev_select_claim(t, owner, name, live, &watch, report, rl);
}

static bool all_match(int fd, void *ctx)
{
    (void)fd; (void)ctx;
    return true;
}

static void fill(dev_select_table_t *t, fd_set live[4])
{
    char r[96];
    CHECK_INT(claim(t, &a, "launcher", &live[0], 3, r, sizeof r), 0);
    CHECK_INT(claim(t, &b, "settings", &live[1], 4, r, sizeof r), 1);
    CHECK_INT(claim(t, &c, "wifi",     &live[2], 5, r, sizeof r), 2);
    CHECK_INT(claim(t, &d, "snake",    &live[3], 6, r, sizeof r), 3);
}

static void test_reap_frees_owned_entries(void)
{
    dev_select_table_t t;
    fd_set live[4];
    char r[96];
    memset(&t, 0, sizeof t);
    fill(&t, live);
    CHECK_INT(claim(&t, &e, "radar", &live[0], 7, r, sizeof r), -ENOMEM);

    CHECK_INT(dev_select_reap(&t, &b), 1);
    CHECK(!t.e[1].active);
    CHECK_INT(claim(&t, &e, "radar", &live[1], 7, r, sizeof r), 1);

    /* Two registrations by one task. */
    memset(&t, 0, sizeof t);
    claim(&t, &a, "launcher", &live[0], 3, r, sizeof r);
    claim(&t, &a, "launcher", &live[1], 3, r, sizeof r);
    claim(&t, &b, "settings", &live[2], 3, r, sizeof r);
    CHECK_INT(dev_select_reap(&t, &a), 2);
    CHECK_INT(dev_select_reap(&t, &a), 0);
}

static void test_reap_keeps_other_owners(void)
{
    dev_select_table_t t;
    fd_set live[4];
    memset(&t, 0, sizeof t);
    fill(&t, live);

    dev_select_reap(&t, &c);
    CHECK(t.e[0].active && t.e[1].active && t.e[3].active);
    CHECK(!t.e[2].active);
    CHECK(t.e[0].owner == &a && t.e[1].owner == &b && t.e[3].owner == &d);
    CHECK_INT(dev_select_reap(&t, &e), 0);
}

static void test_notify_skips_reaped_entry(void)
{
    dev_select_table_t t;
    fd_set live[4];
    int hits[DEV_SELECT_MAX];
    memset(&t, 0, sizeof t);
    for (int i = 0; i < 4; i++) FD_ZERO(&live[i]);
    fill(&t, live);

    dev_select_reap(&t, &b);
    int n = dev_select_notify(&t, all_match, NULL, hits);
    CHECK_INT(n, 3);
    CHECK(FD_ISSET(3, &live[0]));
    CHECK(!FD_ISSET(4, &live[1]));   /* the reaped task's set is never written */
    CHECK(FD_ISSET(5, &live[2]));
    for (int i = 0; i < n; i++) CHECK(hits[i] != 1);
}

static void test_exhaustion_logged_once_per_episode(void)
{
    dev_select_table_t t;
    fd_set live[4];
    char r[96];
    memset(&t, 0, sizeof t);
    fill(&t, live);

    CHECK_INT(claim(&t, &e, "launcher", &live[0], 3, r, sizeof r), -ENOMEM);
    CHECK(r[0] != '\0');
    for (int i = 0; i < 100; i++) {
        CHECK_INT(claim(&t, &e, "launcher", &live[0], 3, r, sizeof r), -ENOMEM);
        CHECK_STR(r, "");   /* a spinning caller does not flood the ring */
    }

    dev_select_release(&t, 2);
    CHECK_INT(claim(&t, &e, "radar", &live[2], 3, r, sizeof r), 2);
    CHECK_STR(r, "");

    /* A new episode reports again. */
    CHECK_INT(claim(&t, &e, "radar", &live[0], 3, r, sizeof r), -ENOMEM);
    CHECK(r[0] != '\0');

    /* An episode also ends by a reap. */
    dev_select_reap(&t, &a);
    CHECK_INT(claim(&t, &e, "x", &live[0], 3, r, sizeof r), 0);
    CHECK_INT(claim(&t, &e, "x", &live[0], 3, r, sizeof r), -ENOMEM);
    CHECK(r[0] != '\0');
}

static void test_exhaustion_names_owners(void)
{
    dev_select_table_t t;
    fd_set live[4];
    char r[96];
    memset(&t, 0, sizeof t);
    fill(&t, live);

    claim(&t, &e, "launcher", &live[0], 3, r, sizeof r);
    CHECK_STR(r, "no free entry (4/4 held by 'launcher' 'settings' 'wifi' 'snake')");

    /* A name longer than the slot keeps is cut, never overrun. */
    memset(&t, 0, sizeof t);
    claim(&t, &a, "a-very-long-task-name-indeed", &live[0], 3, r, sizeof r);
    CHECK_INT((int)strlen(t.e[0].owner_name), DEV_SELECT_NAME_MAX - 1);
}

int main(void)
{
    test_reap_frees_owned_entries();
    test_reap_keeps_other_owners();
    test_notify_skips_reaped_entry();
    test_exhaustion_logged_once_per_episode();
    test_exhaustion_names_owners();
    return t_report("test_dev_select");
}
