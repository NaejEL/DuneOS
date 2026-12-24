#include "duneos/auth_gate.h"

#include <sys/wait.h>

int auth_exit_for(unsigned wrong)
{
    return AUTH_EXIT_BASE + (int)(wrong > AUTH_TRIES ? AUTH_TRIES : wrong);
}

unsigned auth_exit_wrong(int status)
{
    if (status >= AUTH_EXIT_BASE && status <= AUTH_EXIT_BASE + AUTH_TRIES)
        return (unsigned)(status - AUTH_EXIT_BASE);
    return 0;
}

void auth_gate_init(auth_gate_t *g)
{
    g->fails   = 0;
    g->last_ms = 0;
}

static uint32_t delay_ms(unsigned fails)
{
    if (fails < AUTH_FREE_FAILS) return 0;
    unsigned shift = fails - AUTH_FREE_FAILS + 1;
    if (shift > 6) return AUTH_DELAY_CAP_MS;
    uint32_t d = 1000u << shift;
    return d > AUTH_DELAY_CAP_MS ? AUTH_DELAY_CAP_MS : d;
}

void auth_gate_report(auth_gate_t *g, uint32_t now_ms, unsigned wrong, int ok)
{
    if (ok) {
        g->fails = 0;
        return;
    }
    if (wrong == 0) return;
    if (g->fails && (uint32_t)(now_ms - g->last_ms) >= AUTH_FORGET_MS) g->fails = 0;
    unsigned f = g->fails + wrong;
    g->fails   = (uint16_t)(f > 1000 ? 1000 : f);
    g->last_ms = now_ms;
}

uint32_t auth_gate_wait_ms(const auth_gate_t *g, uint32_t now_ms)
{
    uint32_t d = delay_ms(g->fails);
    if (d == 0) return 0;
    uint32_t elapsed = now_ms - g->last_ms;
    return elapsed >= d ? 0 : d - elapsed;
}

void auth_gate_accept(auth_gate_t *g, uint32_t now_ms)
{
    if (g->fails && (uint32_t)(now_ms - g->last_ms) >= AUTH_FORGET_MS) g->fails = 0;
}

int auth_login_verdict(int waited, int pid, int st)
{
    if (waited != pid || !WIFEXITED(st)) return -1;
    return WEXITSTATUS(st);
}
