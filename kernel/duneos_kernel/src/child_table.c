#include "duneos/child_table.h"
#include "duneos/posix_signal.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

void duneos_child_table_init(duneos_child_table_t *t)
{
    memset(t, 0, sizeof(*t));
    t->next_pid = DUNEOS_PID_BOOT + 1;
}

/* After the counter wraps, a long-lived process may still hold the number it reaches. */
static bool pid_in_use(const duneos_child_table_t *t, int pid)
{
    for (int i = 0; i < DUNEOS_CHILD_MAX; i++)
        if (t->e[i].state != DUNEOS_CHILD_FREE && t->e[i].pid == pid) return true;
    return t->pid_in_use && t->pid_in_use(pid);
}

int duneos_child_alloc_pid(duneos_child_table_t *t)
{
    int pid;
    do {
        pid = t->next_pid;
        t->next_pid = pid == INT_MAX ? DUNEOS_PID_BOOT + 1 : pid + 1;
    } while (pid_in_use(t, pid));
    return pid;
}

int duneos_child_getppid(const duneos_child_t *c)
{
    if (!c || c->orphan) return DUNEOS_PID_BOOT;
    return c->ppid > 0 ? c->ppid : DUNEOS_PID_BOOT;
}

bool duneos_child_wants_cappool(const duneos_child_t *c, bool has_own_pool)
{
    return c && !has_own_pool && !c->background;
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
    free_slot->pid    = duneos_child_alloc_pid(t);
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

bool duneos_child_chain_reaches(duneos_child_table_t *t, const void *start, const void *target,
                                duneos_child_slot_of_task_fn slot_of_task, void *ctx)
{
    const void *cur = start;
    for (int depth = 0; cur && depth <= DUNEOS_CHILD_MAX; depth++) {
        if (cur == target) return true;
        const duneos_child_t *c = NULL;
        for (int i = 0; i < DUNEOS_CHILD_MAX && !c; i++)
            if (t->e[i].state == DUNEOS_CHILD_RUNNING && t->e[i].slot == cur) c = &t->e[i];
        if (!c || c->orphan) return false;
        cur = slot_of_task(c->parent, ctx);
    }
    return false;
}

static duneos_child_t *running_of_slot(duneos_child_table_t *t, const void *slot)
{
    for (int i = 0; i < DUNEOS_CHILD_MAX && slot; i++)
        if (t->e[i].state == DUNEOS_CHILD_RUNNING && t->e[i].slot == slot) return &t->e[i];
    return NULL;
}

static duneos_child_role_t record_role(duneos_child_table_t *t, const duneos_child_t *rec,
                                       const void *owner,
                                       duneos_child_slot_of_task_fn slot_of_task, void *ctx)
{
    bool job = false;
    for (int depth = 0; rec && depth <= DUNEOS_CHILD_MAX; depth++) {
        if (rec->background) job = true;
        if (rec->orphan) break;
        if (rec->parent == owner) return job ? DUNEOS_CHILD_ROLE_JOB : DUNEOS_CHILD_ROLE_FG;
        rec = running_of_slot(t, slot_of_task(rec->parent, ctx));
    }
    return DUNEOS_CHILD_ROLE_FOREIGN;
}

duneos_child_role_t duneos_child_role(duneos_child_table_t *t, const void *owner,
                                      const void *caller_task,
                                      duneos_child_slot_of_task_fn slot_of_task, void *ctx)
{
    if (owner && caller_task == owner) return DUNEOS_CHILD_ROLE_OWNER;
    const duneos_child_t *rec = running_of_slot(t, slot_of_task(caller_task, ctx));
    if (!rec) return DUNEOS_CHILD_ROLE_NONE;
    return record_role(t, rec, owner, slot_of_task, ctx);
}

int duneos_child_foreground(duneos_child_table_t *t, const void *owner,
                            duneos_child_slot_of_task_fn slot_of_task, void *ctx,
                            duneos_child_ref_t *out)
{
    int n = 0;
    for (int i = 0; i < DUNEOS_CHILD_MAX; i++) {
        const duneos_child_t *c = &t->e[i];
        if (c->state != DUNEOS_CHILD_RUNNING) continue;
        if (record_role(t, c, owner, slot_of_task, ctx) != DUNEOS_CHILD_ROLE_FG) continue;
        out[n].slot = c->slot;
        out[n].gen  = c->gen;
        n++;
    }
    return n;
}

int duneos_child_signal_guard(duneos_child_table_t *t, const void *caller, const void *target,
                              duneos_child_slot_of_task_fn slot_of_task, void *ctx)
{
    return duneos_child_chain_reaches(t, caller, target, slot_of_task, ctx) ? -EBUSY : 0;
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
    return duneos_child_finish_ex(t, slot, gen, code, false, final, ext, release);
}

bool duneos_child_finish_ex(duneos_child_table_t *t, const void *slot, uint32_t gen, int code,
                            bool forced, int *final, void **ext, bool *release)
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
        c->code   = *final;
        c->forced = forced || c->stop_code != 0;
        c->state  = DUNEOS_CHILD_EXITED;
    }
    return true;
}

int duneos_child_take(duneos_child_table_t *t, const void *parent, int pid, int *code,
                      void **ext)
{
    bool forced;
    return duneos_child_take_ex(t, parent, pid, code, &forced, ext);
}

int duneos_child_take_ex(duneos_child_table_t *t, const void *parent, int pid, int *code,
                         bool *forced, void **ext)
{
    duneos_child_t *c = duneos_child_of(t, parent, pid);
    if (!c) return -ECHILD;
    if (c->state != DUNEOS_CHILD_EXITED) return -EAGAIN;
    *code   = c->code;
    *forced = c->forced;
    *ext    = c->ext;
    duneos_child_abort(c);
    return 0;
}

int duneos_child_reap(duneos_child_table_t *t, const void *parent, int pid, int options,
                      int *reaped, int *code, bool *forced, void **ext)
{
    *reaped = 0;
    if (pid == 0 || pid < -1 || (options & ~DUNEOS_WNOHANG)) return -EINVAL;

    int target = pid;
    bool any   = false;
    if (pid == -1) {
        target = 0;
        for (int i = 0; i < DUNEOS_CHILD_MAX; i++) {
            duneos_child_t *c = &t->e[i];
            if (c->state == DUNEOS_CHILD_FREE || c->parent != parent) continue;
            any = true;
            if (c->state == DUNEOS_CHILD_EXITED && !target) target = c->pid;
        }
        if (!any) return -ECHILD;
    } else if (!duneos_child_of(t, parent, pid)) {
        return -ECHILD;
    }

    if (target) {
        int rc = duneos_child_take_ex(t, parent, target, code, forced, ext);
        if (rc == 0) {
            *reaped = target;
            return 0;
        }
        if (rc != -EAGAIN) return rc;
    }
    return (options & DUNEOS_WNOHANG) ? 0 : -EAGAIN;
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

const char *duneos_child_args_open_path(const char *path, int pid, int flags, char *out, size_t n)
{
    /* Only a read is the child fetching its own arguments; a child that writes
     * the file is staging the arguments of one it is about to spawn. */
    if (pid <= 0 || (flags & (O_ACCMODE | O_CREAT | O_TRUNC | O_APPEND)) != O_RDONLY ||
        strcmp(path, DUNEOS_CHILD_ARGS_BASE) != 0)
        return path;
    duneos_child_args_name(pid, out, n);
    return out;
}
