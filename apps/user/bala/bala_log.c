#include "bala_log.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

/* "+SS.ddd"-style fixed width: sign, int digits padded, 2 decimals. */
static int fx2(char *b, size_t n, float v, int int_width)
{
    float lim = 1.0f;
    for (int i = 0; i < int_width; i++) lim *= 10.0f;
    lim -= 0.01f;
    if (v > lim) v = lim;
    if (v < -lim) v = -lim;
    int c = (int)(v * 100.0f + (v >= 0.0f ? 0.5f : -0.5f));
    int a = c < 0 ? -c : c;
    return snprintf(b, n, "%c%0*d.%02d", c < 0 ? '-' : '+', int_width, a / 100, a % 100);
}

int bala_log_line(const bala_snap_t *s, char *buf, size_t n)
{
    char tilt[16], trim[16], head[16], pos[16], vel[16], ol[16], orr[16];
    fx2(tilt, sizeof(tilt), s->tilt_deg, 3);
    fx2(trim, sizeof(trim), s->trim_deg, 2);
    fx2(head, sizeof(head), s->heading_deg, 3);
    fx2(pos, sizeof(pos), s->pos_m, 2);
    fx2(vel, sizeof(vel), s->vel_mps, 1);
    fx2(ol, sizeof(ol), s->out_l, 1);
    fx2(orr, sizeof(orr), s->out_r, 1);
    int w = snprintf(buf, n,
                     "mode=%-7s motors=%-3s tilt=%s trim=%s heading=%s pos_m=%s vel=%s out_l=%s "
                     "out_r=%s dt_max_us=%05u overruns=%05u i2c_err=%05u "
                     "remote=%-5s rcmd=%05u rrej=%05u calib=%s led=%-7s\n",
                     bala_mode_name(s->mode), s->motors_on ? "on" : "off", tilt, trim, head, pos, vel,
                     ol, orr, (unsigned)(s->dt_max_us > 99999 ? 99999 : s->dt_max_us),
                     (unsigned)(s->overruns > 99999 ? 99999 : s->overruns),
                     (unsigned)(s->i2c_err > 99999 ? 99999 : s->i2c_err),
                     s->remote == 3 ? "drive" : s->remote == 2 ? "on" : s->remote == 1 ? "wait" : "off",
                     (unsigned)(s->rcmd > 99999 ? 99999 : s->rcmd),
                     (unsigned)(s->rrej > 99999 ? 99999 : s->rrej), s->calibrated ? "ok" : "no",
                     s->led ? s->led : "off");
    if (w < 0 || (size_t)w >= n) return -ENOSPC;
    return w;
}

static int16_t sat16(float v)
{
    if (v > 32767.0f) return 32767;
    if (v < -32768.0f) return -32768;
    return (int16_t)(v >= 0.0f ? v + 0.5f : v - 0.5f);
}

void bala_ring_init(bala_ring_t *r, bala_rec_sample_t *mem, unsigned cap)
{
    memset(r, 0, sizeof(*r));
    r->s = mem;
    r->cap = cap;
}

void bala_ring_push(bala_ring_t *r, const bala_rec_sample_t *s)
{
    unsigned head = r->head;
    if (head - __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE) >= r->cap) {
        __atomic_add_fetch(&r->drops, 1, __ATOMIC_RELAXED);
        return;
    }
    r->s[head % r->cap] = *s;
    __atomic_store_n(&r->head, head + 1, __ATOMIC_RELEASE);
}

bool bala_ring_pop(bala_ring_t *r, bala_rec_sample_t *out)
{
    unsigned tail = r->tail;
    if (__atomic_load_n(&r->head, __ATOMIC_ACQUIRE) == tail) return false;
    *out = r->s[tail % r->cap];
    __atomic_store_n(&r->tail, tail + 1, __ATOMIC_RELEASE);
    return true;
}

uint32_t bala_ring_drops(const bala_ring_t *r)
{
    return __atomic_load_n(&r->drops, __ATOMIC_RELAXED);
}

size_t bala_rec_buf_bytes(const bala_conf_t *c)
{
    size_t chunk = (size_t)c->rec_chunk;
    return (chunk > BALA_REC_BUF_MIN ? chunk : BALA_REC_BUF_MIN) + BALA_REC_ROW_MAX;
}

unsigned bala_rec_ring_samples(const bala_conf_t *c)
{
    unsigned want = (unsigned)c->rec_buf_ms * (unsigned)c->rate_hz / 1000u;
    unsigned room = (unsigned)((BALA_REC_POOL_MAX - bala_rec_buf_bytes(c)) / sizeof(bala_rec_sample_t));
    return want < room ? want : room;
}

void bala_rec_sample_fill(bala_rec_sample_t *d, uint32_t t_ms, const bala_ctrl_t *c,
                          const bala_ctrl_out_t *o, uint32_t dt_us, float cmd_speed, float cmd_turn,
                          uint8_t src)
{
    d->t_ms = t_ms;
    d->dt_us = (uint16_t)(dt_us > 65535 ? 65535 : dt_us);
    d->gain_pct = (uint16_t)(bala_ctrl_gain(c) * 100.0f + 0.5f);
    d->lean_cdeg = sat16(c->est.lean / BALA_DEG * 100.0f);
    d->rate_cdps = sat16(c->est.rate / BALA_DEG * 100.0f);
    d->pos_mm = sat16(c->est.x * 1000.0f);
    d->vel_mmps = sat16(c->est.v * 1000.0f);
    d->u_l = sat16(o->u_l * 1000.0f);
    d->u_r = sat16(o->u_r * 1000.0f);
    d->c_l = sat16(o->c_l * 1000.0f);
    d->c_r = sat16(o->c_r * 1000.0f);
    d->trim_user_cdeg = sat16(bala_ctrl_trim_user_deg(c) * 100.0f);
    d->trim_learned_cdeg = sat16(bala_ctrl_trim_learned_deg(c) * 100.0f);
    d->cmd_speed = sat16(cmd_speed * 1000.0f);
    d->cmd_turn = sat16(cmd_turn * 1000.0f);
    d->mode = (uint8_t)c->mode;
    d->fault = (uint8_t)c->fault;
    d->src = src;
    d->pad = 0;
}
