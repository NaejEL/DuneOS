#include "duneos/child_table.h"
#include "duneos/posix_signal.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

void duneos_child_table_init(duneos_child_table_t *t)
{
    memset(t, 0, sizeof(*t));
    t->next_pid = 1;
}

duneos_child_t *duneos_child_reserve(duneos_child_table_t *t, const void *parent, int *err)
{
    duneos_child_t *free_slot = NULL;
    int             own = 0;
    for (int i = 0; i < DUNEOS_CHILD_MAX; i++) {
        duneos_child_t *c = &t->e[i];
        if (c->state == DUNEOS_CHILD_FREE) {
            if (!free_slot) free_slot = c;
        } else if (c->parent == parent) {
            own++;
        }
    }
    if (own >= DUNEOS_CHILD_PER_PARENT) {
        *err = -EBUSY;
        return NULL;
    }
    if (!free_slot) {
        *err = -EMFILE;
        return NULL;
    }
    memset(free_slot, 0, sizeof(*free_slot));
    free_slot->state  = DUNEOS_CHILD_RESERVED;
    free_slot->parent = parent;
    free_slot->pid    = t->next_pid;
    t->next_pid       = t->next_pid == INT_MAX ? 1 : t->next_pid + 1;
    *err = 0;
    return free_slot;
}

void duneos_child_bind(duneos_child_t *c, const void *slot, uint32_t gen)
{
    c->slot  = slot;
    c->gen   = gen;
    c->state = DUNEOS_CHILD_RUNNING;
}

void duneos_child_abort(duneos_child_t *c)
{
    memset(c, 0, sizeof(*c));
}

duneos_child_t *duneos_child_by_slot(duneos_child_table_t *t, const void *slot, uint32_t gen)
{
    for (int i = 0; i < DUNEOS_CHILD_MAX; i++) {
        duneos_child_t *c = &t->e[i];
        if (c->state == DUNEOS_CHILD_RUNNING && c->slot == slot && c->gen == gen) return c;
    }
    return NULL;
}

duneos_child_t *duneos_child_of(duneos_child_table_t *t, const void *parent, int pid)
{
    for (int i = 0; i < DUNEOS_CHILD_MAX; i++) {
        duneos_child_t *c = &t->e[i];
        if (c->state != DUNEOS_CHILD_FREE && c->parent == parent && c->pid == pid) return c;
    }
    return NULL;
}

int duneos_child_request_stop(duneos_child_table_t *t, const void *parent, int pid,
                              int stop_code, const void **slot, uint32_t *gen)
{
    duneos_child_t *c = duneos_child_of(t, parent, pid);
    if (!c) return -ECHILD;
    if (c->state != DUNEOS_CHILD_RUNNING) return -ESRCH;
    if (!c->stop_code) c->stop_code = stop_code;
    *slot = c->slot;
    *gen  = c->gen;
    return 0;
}

int duneos_child_signal(duneos_child_table_t *t, const void *parent, int pid, int sig,
                        const void **slot, uint32_t *gen)
{
    if (!duneos_signal_kill_allowed(sig)) return -EINVAL;
    *slot = NULL;
    if (pid <= 0) return -ESRCH;
    duneos_child_t *c = duneos_child_of(t, parent, pid);
    if (!c || c->state != DUNEOS_CHILD_RUNNING) return -ESRCH;
    if (sig == 0) return 0;
    return duneos_child_request_stop(t, parent, pid, duneos_sig_exit_code(sig), slot, gen);
}

bool duneos_child_mark_stop_slot(duneos_child_table_t *t, const void *slot, uint32_t gen,
                                 int stop_code)
{
    duneos_child_t *c = duneos_child_by_slot(t, slot, gen);
    if (!c) return false;
    if (!c->stop_code) c->stop_code = stop_code;
    return true;
}

bool duneos_child_finish(duneos_child_table_t *t, const void *slot, uint32_t gen, int code,
                         int *final, void **ext, bool *release)
{
    *release = false;
    duneos_child_t *c = duneos_child_by_slot(t, slot, gen);
    if (!c) return false;

    *final = c->stop_code ? c->stop_code : code;
    *ext   = c->ext;
    if (c->orphan) {
        *release = true;
        duneos_child_abort(c);
    } else {
        c->code  = *final;
        c->state = DUNEOS_CHILD_EXITED;
    }
    return true;
}

int duneos_child_take(duneos_child_table_t *t, const void *parent, int pid, int *code,
                      void **ext)
{
    duneos_child_t *c = duneos_child_of(t, parent, pid);
    if (!c) return -ECHILD;
    if (c->state != DUNEOS_CHILD_EXITED) return -EAGAIN;
    *code = c->code;
    *ext  = c->ext;
    duneos_child_abort(c);
    return 0;
}

int duneos_child_parent_gone(duneos_child_table_t *t, const void *parent,
                             duneos_child_gone_t *out)
{
    int n = 0;
    for (int i = 0; i < DUNEOS_CHILD_MAX; i++) {
        duneos_child_t *c = &t->e[i];
        if (c->state == DUNEOS_CHILD_FREE || c->parent != parent) continue;

        if (c->state == DUNEOS_CHILD_RUNNING) {
            c->orphan = true;
            if (!c->stop_code) c->stop_code = DUNEOS_CHILD_EXIT_TERM;
            out[n++] = (duneos_child_gone_t){ c->slot, c->gen, c->ext, true };
        } else {
            out[n++] = (duneos_child_gone_t){ NULL, 0, c->ext, false };
            duneos_child_abort(c);
        }
    }
    return n;
}

void duneos_child_args_name(int pid, char *out, size_t n)
{
    snprintf(out, n, "%s.%d", DUNEOS_CHILD_ARGS_BASE, pid);
}

const char *duneos_child_args_open_path(const char *path, int pid, char *out, size_t n)
{
    if (pid <= 0 || strcmp(path, DUNEOS_CHILD_ARGS_BASE) != 0) return path;
    duneos_child_args_name(pid, out, n);
    return out;
}
