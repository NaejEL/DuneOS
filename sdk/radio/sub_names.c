/*
 * sub_names — see <duneos/sub_names.h>.
 */

#include "duneos/sub_names.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define EXT       ".sub"
#define EXT_LEN   4u
#define DEF_DIGITS 3u

static bool name_char(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '-';
}

int sub_name_valid(const char *name)
{
    if (!name || !*name) return -EINVAL;
    size_t n = 0;
    for (; name[n]; n++)
        if (!name_char(name[n])) return -EINVAL;
    return n <= SUB_NAME_MAX ? 0 : -EINVAL;
}

int sub_name_check_new(const char *name, int (*taken)(void *ctx, const char *name), void *ctx)
{
    int rc = sub_name_valid(name);
    if (rc < 0) return rc;
    if (taken && taken(ctx, name)) return -EEXIST;
    return 0;
}

size_t sub_name_sanitize(const char *in, size_t max, char *out, size_t cap)
{
    size_t n = 0;
    if (!out || cap == 0) return 0;
    if (max > SUB_NAME_MAX) max = SUB_NAME_MAX;
    if (max > cap - 1) max = cap - 1;
    for (; in && *in && n < max; in++)
        if (name_char(*in)) out[n++] = *in;
    out[n] = '\0';
    return n;
}

int sub_name_pick_default(const char *prefix, int (*taken)(void *ctx, const char *name),
                          void *ctx, char *out, size_t cap)
{
    if (!out || cap < SUB_NAME_MAX + 1u) return -EINVAL;
    size_t room = SUB_NAME_MAX - 1u - DEF_DIGITS;
    size_t n = sub_name_sanitize(prefix, room, out, cap);
    if (n == 0) n = (size_t)snprintf(out, cap, "Sub");
    for (unsigned i = 0; i < SUB_NAME_COUNT; i++) {
        snprintf(out + n, cap - n, "_%0*u", (int)DEF_DIGITS, i);
        if (!taken || !taken(ctx, out)) return 0;
    }
    out[0] = '\0';
    return -ENOSPC;
}

int sub_name_path(const char *dir, const char *name, char *out, size_t cap)
{
    if (!dir || !out) return -EINVAL;
    if (sub_name_valid(name) < 0) return -EINVAL;
    int n = snprintf(out, cap, "%s/%s%s", dir, name, EXT);
    return (n < 0 || (size_t)n >= cap) ? -ENOSPC : 0;
}

int sub_name_of_file(const char *file, char *out, size_t cap)
{
    if (!file || !out || cap == 0) return -EINVAL;
    size_t len = strlen(file);
    if (len <= EXT_LEN || len - EXT_LEN >= cap) return -EINVAL;
    for (size_t i = 0; i < EXT_LEN; i++) {
        char c = file[len - EXT_LEN + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
        if (c != EXT[i]) return -EINVAL;
    }
    memcpy(out, file, len - EXT_LEN);
    out[len - EXT_LEN] = '\0';
    return sub_name_valid(out);
}

/* ----- frequencies ----------------------------------------------------------- */

/* The sub-GHz channels the public Flipper Zero frequency list names, kept to
 * what the CC1101 reaches (300-348, 387-464 and 779-928 MHz). */
static const uint32_t FREQS[] = {
    300000000u, 303875000u, 304250000u, 307800000u, 315000000u, 318000000u,
    390000000u, 418000000u, 433075000u, 433420000u, 433920000u, 434420000u,
    434775000u, 438900000u, 868350000u, 868950000u, 915000000u, 925000000u,
};

/* One channel per common ISM allocation. */
static const uint32_t HOPS[] = {
    315000000u, 390000000u, 433920000u, 868350000u, 915000000u,
};

size_t sub_freq_count(void)
{
    return sizeof(FREQS) / sizeof(FREQS[0]);
}

uint32_t sub_freq_at(size_t i)
{
    return i < sub_freq_count() ? FREQS[i] : 0;
}

size_t sub_hop_count(void)
{
    return sizeof(HOPS) / sizeof(HOPS[0]);
}

uint32_t sub_hop_at(size_t i)
{
    return i < sub_hop_count() ? HOPS[i] : 0;
}

void sub_hop_init(sub_hop_t *h, uint32_t dwell_ms, uint32_t hold_ms)
{
    memset(h, 0, sizeof(*h));
    h->dwell_ms = dwell_ms;
    h->hold_ms = hold_ms;
}

int sub_hop_tick(sub_hop_t *h, uint32_t now_ms, int rssi_dbm, int thresh_dbm)
{
    if (!h->started) {
        h->started = true;
        h->since_ms = now_ms;
    }
    if (rssi_dbm >= thresh_dbm) {
        h->locked = true;
        h->last_hit_ms = now_ms;
    }
    if (h->locked && (uint32_t)(now_ms - h->last_hit_ms) < h->hold_ms) return 0;
    h->locked = false;
    if ((uint32_t)(now_ms - h->since_ms) < h->dwell_ms) return 0;
    h->idx = (h->idx + 1) % sub_hop_count();
    h->since_ms = now_ms;
    return 1;
}

void sub_peak_update(sub_peak_t *p, uint32_t hz, int dbm, uint32_t now_ms, uint32_t hold_ms)
{
    if (!p->have || dbm >= p->dbm || (uint32_t)(now_ms - p->t_ms) >= hold_ms) {
        p->hz = hz;
        p->dbm = dbm;
        p->t_ms = now_ms;
        p->have = true;
    }
}
