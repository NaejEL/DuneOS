#include "duneos/twdt_report.h"

#include <stdio.h>
#include <string.h>

#define TWDT_MAGIC 0x54574454u   /* 'TWDT' */

static void put_name(char *dst, const char *src)
{
    size_t i = 0;
    if (src)
        for (; i < TWDT_NAME_MAX - 1 && src[i]; i++) dst[i] = src[i];
    for (; i < TWDT_NAME_MAX; i++) dst[i] = '\0';
}

static uint32_t checksum_of(const twdt_record_t *r)
{
    const uint8_t *p = (const uint8_t *)r;
    uint32_t h = 2166136261u;
    for (size_t i = offsetof(twdt_record_t, uptime_ms); i < offsetof(twdt_record_t, checksum); i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

void twdt_record_begin(twdt_record_t *r, uint32_t uptime_ms)
{
    memset(r, 0, sizeof(*r));
    r->uptime_ms = uptime_ms;
    for (int c = 0; c < TWDT_CPUS; c++) r->base[c] = TWDT_NO_PRIO;
}

void twdt_record_add_starved(twdt_record_t *r, const char *name)
{
    if (r->n_starved >= TWDT_STARVED_MAX) return;
    put_name(r->starved[r->n_starved++], name);
}

void twdt_record_set_cpu(twdt_record_t *r, int cpu, const char *name,
                         uint8_t prio, uint8_t base_prio)
{
    if (cpu < 0 || cpu >= TWDT_CPUS) return;
    put_name(r->running[cpu], name);
    r->prio[cpu] = prio;
    r->base[cpu] = base_prio;
}

void twdt_record_seal(twdt_record_t *r)
{
    r->checksum = checksum_of(r);
    r->magic    = TWDT_MAGIC;
}

bool twdt_record_take(twdt_record_t *src, twdt_record_t *out)
{
    if (src->magic != TWDT_MAGIC) return false;
    if (src->checksum != checksum_of(src)) {
        src->magic = 0;
        return false;
    }
    *out = *src;
    src->magic = 0;
    return true;
}

int twdt_record_format(const twdt_record_t *r, char *buf, size_t len)
{
    size_t n = 0;
    int    w = snprintf(buf, len, "previous reset: task watchdog \xe2\x80\x94 starved:");
    if (w < 0) return w;
    n = (size_t)w;

    for (int i = 0; i < r->n_starved; i++) {
        w = snprintf(buf + (n < len ? n : len), n < len ? len - n : 0, "%s%s",
                     i ? ", " : " ", r->starved[i]);
        if (w < 0) return w;
        n += (size_t)w;
    }
    for (int c = 0; c < TWDT_CPUS; c++) {
        char base[8] = "";
        if (r->base[c] != TWDT_NO_PRIO) snprintf(base, sizeof(base), "/%u", (unsigned)r->base[c]);
        w = snprintf(buf + (n < len ? n : len), n < len ? len - n : 0,
                     "; CPU %d: '%s' prio %u%s", c, r->running[c],
                     (unsigned)r->prio[c], base);
        if (w < 0) return w;
        n += (size_t)w;
    }
    return (int)n;
}
