#include "bala_log.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static int16_t sat16(float v)
{
    if (v > 32767.0f) return 32767;
    if (v < -32768.0f) return -32768;
    return (int16_t)(v >= 0.0f ? v + 0.5f : v - 0.5f);
}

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

void bala_rec_init(bala_rec_t *r)
{
    memset(r, 0, sizeof(*r));
}

void bala_rec_push(bala_rec_t *r, const bala_snap_t *s)
{
    bala_rec_sample_t *d = &r->s[r->head];
    d->tilt_cdeg = sat16(s->tilt_deg * 100.0f);
    d->rate_cdps = sat16(s->rate_dps * 100.0f);
    d->pos_mm = sat16(s->pos_m * 1000.0f);
    d->vel_mmps = sat16(s->vel_mps * 1000.0f);
    d->out_l_milli = sat16(s->out_l * 1000.0f);
    d->out_r_milli = sat16(s->out_r * 1000.0f);
    d->dt_us = (uint16_t)(s->dt_us > 65535 ? 65535 : s->dt_us);
    d->mode = (uint8_t)s->mode;
    d->flags = (uint8_t)((s->motors_on ? 1 : 0) | ((unsigned)s->fault << 1));
    r->head = (r->head + 1) % BALA_REC_N;
    if (r->count < BALA_REC_N) r->count++;
}

unsigned bala_rec_count(const bala_rec_t *r)
{
    return r->count;
}

int bala_rec_csv_header(char *buf, size_t n)
{
    int w = snprintf(buf, n, "i,mode,motors,fault,tilt_cdeg,rate_cdps,pos_mm,vel_mmps,out_l,out_r,dt_us\n");
    return (w < 0 || (size_t)w >= n) ? -ENOSPC : w;
}

int bala_rec_csv_row(const bala_rec_t *r, unsigned i, char *buf, size_t n)
{
    if (i >= r->count) return -EINVAL;
    unsigned idx = (r->head + BALA_REC_N - r->count + i) % BALA_REC_N;
    const bala_rec_sample_t *d = &r->s[idx];
    int w = snprintf(buf, n, "%u,%s,%u,%u,%d,%d,%d,%d,%d,%d,%u\n", i, bala_mode_name((bala_mode_t)d->mode),
                     d->flags & 1u, (unsigned)(d->flags >> 1), d->tilt_cdeg, d->rate_cdps, d->pos_mm,
                     d->vel_mmps, d->out_l_milli, d->out_r_milli, (unsigned)d->dt_us);
    return (w < 0 || (size_t)w >= n) ? -ENOSPC : w;
}

int bala_rec_path(unsigned n, char *buf, size_t n_buf)
{
    int w = snprintf(buf, n_buf, "/sd/bala/fault-%u.csv", n);
    return (w < 0 || (size_t)w >= n_buf) ? -ENOSPC : w;
}
