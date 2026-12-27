#include "duneos/slot_life.h"

bool duneos_slot_is_free(const duneos_slot_life_t *s)
{
    return !s->active && !s->reaping && !s->stopped;
}

bool duneos_slot_take(duneos_slot_life_t *s)
{
    if (!duneos_slot_is_free(s)) return false;
    s->active = true;
    return true;
}

void duneos_slot_run(duneos_slot_life_t *s, int *running)
{
    if (!s->active || s->counted) return;
    s->counted = true;
    (*running)++;
}

void duneos_slot_end(duneos_slot_life_t *s)
{
    if (!s->active) return;
    s->active  = false;
    s->reaping = true;
}

void duneos_slot_give_back(duneos_slot_life_t *s, int *running)
{
    s->active  = false;
    s->reaping = false;
    if (!s->counted) return;
    s->counted = false;
    (*running)--;
}
