#include "duneos/liveness.h"

#include <errno.h>
#include <stddef.h>

#define TOKEN_SLOT_BITS 4
#define TOKEN_SLOT_MASK ((1u << TOKEN_SLOT_BITS) - 1u)
#define TOKEN_GEN_MASK  0x7FFFFFu

_Static_assert(DUNEOS_LIVENESS_SLOTS < (1 << TOKEN_SLOT_BITS), "token slot field too narrow");

void duneos_liveness_init(duneos_liveness_t *l, duneos_liveness_fire_fn fire, void *ctx)
{
    for (int i = 0; i < DUNEOS_LIVENESS_SLOTS; i++) {
        l->slot[i].used = false;
        l->slot[i].gen  = 0;
    }
    l->fire = fire;
    l->ctx  = ctx;
}

static duneos_liveness_slot_t *slot_of(duneos_liveness_t *l, int token)
{
    if (token < 1) return NULL;
    unsigned idx = ((unsigned)token & TOKEN_SLOT_MASK);
    if (idx < 1 || idx > DUNEOS_LIVENESS_SLOTS) return NULL;
    duneos_liveness_slot_t *s = &l->slot[idx - 1];
    if (!s->used || s->gen != ((unsigned)token >> TOKEN_SLOT_BITS)) return NULL;
    return s;
}

int duneos_liveness_enter(duneos_liveness_t *l, const char *name,
                          uint32_t now_ms, uint32_t budget_ms)
{
    for (int i = 0; i < DUNEOS_LIVENESS_SLOTS; i++) {
        duneos_liveness_slot_t *s = &l->slot[i];
        if (s->used) continue;
        s->gen       = (s->gen + 1u) & TOKEN_GEN_MASK;
        s->name      = name;
        s->start_ms  = now_ms;
        s->budget_ms = budget_ms;
        s->fired     = false;
        s->used      = true;
        return (int)((s->gen << TOKEN_SLOT_BITS) | (unsigned)(i + 1));
    }
    return -ENOSPC;
}

void duneos_liveness_progress(duneos_liveness_t *l, int token, uint32_t now_ms)
{
    duneos_liveness_slot_t *s = slot_of(l, token);
    if (s && !s->fired) s->start_ms = now_ms;
}

void duneos_liveness_leave(duneos_liveness_t *l, int token)
{
    duneos_liveness_slot_t *s = slot_of(l, token);
    if (s) s->used = false;
}

int duneos_liveness_check(duneos_liveness_t *l, uint32_t now_ms)
{
    int fired = 0;
    for (int i = 0; i < DUNEOS_LIVENESS_SLOTS; i++) {
        duneos_liveness_slot_t *s = &l->slot[i];
        if (!s->used || s->fired) continue;
        if ((uint32_t)(now_ms - s->start_ms) < s->budget_ms) continue;
        s->fired = true;
        fired++;
        if (l->fire) l->fire(s->name, l->ctx);
    }
    return fired;
}
