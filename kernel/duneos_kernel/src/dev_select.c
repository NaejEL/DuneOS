#include "duneos/dev_select.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

int dev_select_claim(dev_select_table_t *t, const void *owner, const char *owner_name,
                     fd_set *readfds, const fd_set *watch,
                     char *report, size_t report_len)
{
    if (report_len) report[0] = '\0';

    for (int i = 0; i < DEV_SELECT_MAX; i++) {
        dev_select_entry_t *e = &t->e[i];
        if (e->active) continue;
        e->active  = true;
        e->owner   = owner;
        e->readfds = readfds;
        e->watch   = *watch;
        strncpy(e->owner_name, owner_name ? owner_name : "?", DEV_SELECT_NAME_MAX - 1);
        e->owner_name[DEV_SELECT_NAME_MAX - 1] = '\0';
        return i;
    }

    if (!t->exhausted && report_len) {
        t->exhausted = true;
        size_t n = (size_t)snprintf(report, report_len,
                                    "no free entry (%d/%d held by", DEV_SELECT_MAX,
                                    DEV_SELECT_MAX);
        for (int i = 0; i < DEV_SELECT_MAX && n < report_len; i++)
            n += (size_t)snprintf(report + n, report_len - n, " '%s'", t->e[i].owner_name);
        if (n < report_len) snprintf(report + n, report_len - n, ")");
    }
    return -ENOMEM;
}

static void entry_free(dev_select_table_t *t, dev_select_entry_t *e)
{
    e->active  = false;
    e->owner   = NULL;
    e->readfds = NULL;
    t->exhausted = false;
}

void dev_select_release(dev_select_table_t *t, int idx)
{
    if (idx < 0 || idx >= DEV_SELECT_MAX || !t->e[idx].active) return;
    entry_free(t, &t->e[idx]);
}

int dev_select_reap(dev_select_table_t *t, const void *owner)
{
    int freed = 0;
    for (int i = 0; i < DEV_SELECT_MAX; i++) {
        if (t->e[i].active && t->e[i].owner == owner) {
            entry_free(t, &t->e[i]);
            freed++;
        }
    }
    return freed;
}

int dev_select_owned(const dev_select_table_t *t, const void *owner, int *idx)
{
    int n = 0;
    for (int i = 0; i < DEV_SELECT_MAX; i++)
        if (t->e[i].active && t->e[i].owner == owner) idx[n++] = i;
    return n;
}

int dev_select_notify(dev_select_table_t *t, bool (*match)(int fd, void *ctx),
                      void *ctx, int *hits)
{
    int n = 0;
    for (int i = 0; i < DEV_SELECT_MAX; i++) {
        dev_select_entry_t *e = &t->e[i];
        if (!e->active || !e->readfds) continue;
        bool hit = false;
        for (int fd = 0; fd < DEV_SELECT_FDS; fd++) {
            if (FD_ISSET(fd, &e->watch) && match(fd, ctx)) {
                FD_SET(fd, e->readfds);
                hit = true;
            }
        }
        if (hit) hits[n++] = i;
    }
    return n;
}
