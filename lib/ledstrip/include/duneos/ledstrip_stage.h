#pragma once

/*
 * The per-stage line of `ledbench frames`: where a frame's time goes, averaged over a run.
 * Header only, so the bench and the host test format the same way.
 */

#include <stdint.h>
#include <stdio.h>

typedef struct {
    uint32_t frames;
    uint64_t loop_ns;
    uint64_t emit_us, queue_us, wait_us;
} ledstrip_stage_t;

static inline void ledstrip_stage_add(ledstrip_stage_t *s, uint16_t emit_us, uint16_t queue_us,
                                      uint16_t wait_us)
{
    s->frames++;
    s->emit_us += emit_us;
    s->queue_us += queue_us;
    s->wait_us += wait_us;
}

static inline unsigned ledstrip_stage_mean(uint64_t sum, uint32_t frames)
{
    return frames ? (unsigned)((sum * 10u + frames / 2u) / frames) : 0u;
}

/* Averages in tenths of a microsecond: "ledstrip stages frames=N emit_us=a.b ...". */
static inline int ledstrip_stage_format(char *buf, size_t n, const ledstrip_stage_t *s)
{
    unsigned e = ledstrip_stage_mean(s->emit_us, s->frames);
    unsigned q = ledstrip_stage_mean(s->queue_us, s->frames);
    unsigned w = ledstrip_stage_mean(s->wait_us, s->frames);
    unsigned l = s->frames ? (unsigned)((s->loop_ns / 100u + s->frames / 2u) / s->frames) : 0u;
    return snprintf(buf, n,
                    "ledstrip stages frames=%u emit_us=%u.%u queue_us=%u.%u wait_us=%u.%u loop_us=%u.%u",
                    (unsigned)s->frames, e / 10u, e % 10u, q / 10u, q % 10u, w / 10u, w % 10u,
                    l / 10u, l % 10u);
}
