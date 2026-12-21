#include "bala_cmd.h"

static bool fresh(const bala_cmd_t *c, int s, uint32_t now_ms)
{
    return c->post[s].live && (uint32_t)(now_ms - c->post[s].t_ms) <= c->timeout_ms;
}

void bala_cmd_init(bala_cmd_t *c, uint32_t timeout_ms)
{
    *c = (bala_cmd_t){ .timeout_ms = timeout_ms, .newest = -1 };
    ctl_slew_init(&c->speed_slew, BALA_CMD_SLEW_PER_S, 0.0f);
    ctl_slew_init(&c->turn_slew, BALA_CMD_SLEW_PER_S, 0.0f);
}

void bala_cmd_post(bala_cmd_t *c, bala_src_t src, float speed, float turn, uint32_t now_ms)
{
    if ((unsigned)src >= BALA_SRC_COUNT) return;
    c->post[src] = (bala_post_t){ ctl_clampf(speed, -1.0f, 1.0f), ctl_clampf(turn, -1.0f, 1.0f),
                                  now_ms, true };
    c->newest = (int)src;
}

void bala_cmd_trick(bala_cmd_t *c, bala_src_t src, bala_trick_id_t id, uint32_t now_ms)
{
    if ((unsigned)src >= BALA_SRC_COUNT || id <= BALA_TRICK_NONE || id >= BALA_TRICK_COUNT) return;
    c->post[src].t_ms = now_ms;
    c->post[src].live = true;
    c->pending = id;
    c->pending_src = src;
}

void bala_cmd_step(bala_cmd_t *c, uint32_t now_ms, float dt, float *speed, float *turn)
{
    float s = 0.0f, t = 0.0f;
    if (c->newest >= 0 && fresh(c, c->newest, now_ms)) {
        s = c->post[c->newest].speed;
        t = c->post[c->newest].turn;
    } else {
        for (int i = 0; i < BALA_SRC_COUNT; i++) {
            if (fresh(c, i, now_ms)) { s = c->post[i].speed; t = c->post[i].turn; break; }
        }
    }
    *speed = ctl_slew_step(&c->speed_slew, s, dt);
    *turn = ctl_slew_step(&c->turn_slew, t, dt);
}

bala_trick_id_t bala_cmd_take_trick(bala_cmd_t *c)
{
    bala_trick_id_t id = c->pending;
    c->pending = BALA_TRICK_NONE;
    if (id != BALA_TRICK_NONE) c->owner = c->pending_src;
    return id;
}

void bala_cmd_trick_started(bala_cmd_t *c)
{
    c->owned = true;
}

bool bala_cmd_trick_orphaned(bala_cmd_t *c, uint32_t now_ms)
{
    if (!c->owned || fresh(c, c->owner, now_ms)) return false;
    c->owned = false;
    return true;
}

void bala_cmd_trick_done(bala_cmd_t *c)
{
    c->owned = false;
}
