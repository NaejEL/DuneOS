#include "duneos/idle_guard.h"

void duneos_idle_guard_init(duneos_idle_guard_t *g, uint32_t now_ms)
{
    g->last_idle_ms = now_ms;
    g->last_ask_ms  = now_ms;
}

void duneos_idle_guard_note_idle(duneos_idle_guard_t *g, uint32_t now_ms)
{
    g->last_idle_ms = now_ms;
}

uint32_t duneos_idle_guard_ask(duneos_idle_guard_t *g, uint32_t now_ms)
{
    if ((uint32_t)(now_ms - g->last_idle_ms) < DUNEOS_IDLE_GUARD_BOUND_MS) return 0;
    if ((uint32_t)(now_ms - g->last_ask_ms) < DUNEOS_IDLE_GUARD_BOUND_MS) return 0;
    g->last_ask_ms = now_ms;
    return DUNEOS_IDLE_GUARD_BLOCK_MS;
}
