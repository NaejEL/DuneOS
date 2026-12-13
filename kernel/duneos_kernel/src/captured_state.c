#include "duneos/captured_state.h"

#include <errno.h>
#include <stddef.h>

int duneos_captured_acquire(duneos_captured_state_t *s, void *task, bool slot_task)
{
    if (!task) return -EINVAL;
    if (!slot_task) return -EPERM;
    if (s->owner == task) return -EDEADLK;
    if (s->owner) return -EBUSY;
    s->owner = task;
    return 0;
}

void duneos_captured_release(duneos_captured_state_t *s, void *task)
{
    if (!task || s->owner != task) return;
    s->owner      = NULL;
    s->captured   = NULL;
    s->manifest   = NULL;
    s->checkpoint = NULL;
    s->fd_base    = 0;
}

int duneos_captured_enter(duneos_captured_state_t *s, void *task,
                          const void *manifest, void *checkpoint)
{
    if (!task || s->owner != task) return -EPERM;
    s->manifest   = manifest;
    s->checkpoint = checkpoint;
    s->code       = 0;
    s->captured   = task;
    return 0;
}

void duneos_captured_fd_snapshot(duneos_captured_state_t *s, void *task, uint64_t fds)
{
    if (!task || s->owner != task) return;
    s->fd_base = fds;
}

uint64_t duneos_captured_fd_leaked(const duneos_captured_state_t *s,
                                   const void *task, uint64_t fds)
{
    if (!duneos_captured_is(s, task)) return 0;
    return fds & ~s->fd_base & ~7ULL;
}

int duneos_captured_fd_close(uint64_t fds, void (*close_fn)(int fd))
{
    int n = 0;
    for (int fd = 3; fd < 64; fd++) {
        if (fds & (1ULL << fd)) { close_fn(fd); n++; }
    }
    return n;
}

static duneos_captured_code_t *code_slot(duneos_captured_state_t *s, void *task)
{
    duneos_captured_code_t *free_slot = NULL;
    duneos_captured_code_t *oldest    = &s->last[0];
    for (size_t i = 0; i < DUNEOS_CAPTURED_CODE_SLOTS; i++) {
        duneos_captured_code_t *e = &s->last[i];
        if (e->task == task) return e;
        if (!free_slot && !e->task) free_slot = e;
        /* Unsigned difference: still orders correctly across a wrap. */
        if (s->seq - e->seq > s->seq - oldest->seq) oldest = e;
    }
    return free_slot ? free_slot : oldest;
}

void duneos_captured_leave(duneos_captured_state_t *s, void *task)
{
    if (!duneos_captured_is(s, task)) return;
    duneos_captured_code_t *slot = code_slot(s, task);
    slot->task    = task;
    slot->code    = s->code;
    slot->seq     = s->seq++;
    s->captured   = NULL;
    s->manifest   = NULL;
    s->checkpoint = NULL;
    s->fd_base    = 0;
}

bool duneos_captured_is(const duneos_captured_state_t *s, const void *task)
{
    return task && s->captured == task;
}

void *duneos_captured_exit(duneos_captured_state_t *s, void *task, int code)
{
    if (!duneos_captured_is(s, task)) return NULL;
    s->code = code;
    return s->checkpoint;
}

int duneos_captured_last_code(const duneos_captured_state_t *s, const void *task)
{
    if (!task) return 0;
    for (size_t i = 0; i < DUNEOS_CAPTURED_CODE_SLOTS; i++)
        if (s->last[i].task == task) return s->last[i].code;
    return 0;
}

void duneos_captured_reap(duneos_captured_state_t *s, void *task)
{
    if (!task) return;
    duneos_captured_release(s, task);
    for (size_t i = 0; i < DUNEOS_CAPTURED_CODE_SLOTS; i++) {
        if (s->last[i].task == task) {
            s->last[i].task = NULL;
            s->last[i].code = 0;
        }
    }
}
