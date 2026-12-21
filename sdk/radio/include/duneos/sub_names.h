#pragma once

/*
 * sub_names — names of the Sub-GHz files the app saves under /sd/subghz, and
 * the frequency lists it tunes through. Pure C, host-tested.
 *
 * A name is [A-Za-z0-9_-], 1 to SUB_NAME_MAX characters, and the file is
 * "<dir>/<name>.sub". A name already in use is refused, never overwritten. The
 * default for a new file is the lowest free "<Prefix>_NNN" ("Princeton_000",
 * "RAW_000"). Whether a name is in use is the caller's question, asked through
 * a callback so this unit touches no file.
 *
 * Frequencies. There is no region table: every frequency the CC1101 can tune
 * is allowed (the band check is cc1101_freq_word's) and the operator answers
 * for local radio rules. The lists below are the frequencies the Frequency
 * Analyzer sweeps and the ones Read hops through, filtered to the chip's bands.
 *
 * Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SUB_NAME_MAX    40u
#define SUB_NAME_COUNT  1000u
#define SUB_PATH_MAX    96u

/* 0, or -EINVAL when `name` is empty, longer than SUB_NAME_MAX or holds a
 * character outside [A-Za-z0-9_-]. */
int sub_name_valid(const char *name);

/* sub_name_valid, then -EEXIST when taken(ctx, name) is non-zero. */
int sub_name_check_new(const char *name, int (*taken)(void *ctx, const char *name), void *ctx);

/* Keeps the valid characters of `in`, cut at `max` of them (max <= SUB_NAME_MAX).
 * Returns the length written; out is NUL terminated and cap must be > 0. */
size_t sub_name_sanitize(const char *in, size_t max, char *out, size_t cap);

/* Writes the lowest free "<prefix>_NNN" into out. The prefix is sanitized and
 * cut so the name fits. -ENOSPC when all SUB_NAME_COUNT are taken, -EINVAL on a
 * bad argument or a cap below SUB_NAME_MAX + 1. */
int sub_name_pick_default(const char *prefix, int (*taken)(void *ctx, const char *name),
                          void *ctx, char *out, size_t cap);

/* "<dir>/<name>.sub"; -EINVAL for an invalid name, -ENOSPC when it does not fit. */
int sub_name_path(const char *dir, const char *name, char *out, size_t cap);

/* The name inside a file name, without its ".sub": copies the file name and cuts
 * the extension. Returns 0, or -EINVAL when it has no ".sub" extension or the
 * rest is not a valid name. */
int sub_name_of_file(const char *file, char *out, size_t cap);

/* ----- frequencies ----------------------------------------------------------- */

/* The Analyzer's list, in ascending order. */
size_t sub_freq_count(void);
uint32_t sub_freq_at(size_t i);

/* The shorter list Read hops through. */
size_t sub_hop_count(void);
uint32_t sub_hop_at(size_t i);

typedef struct {
    size_t   idx;
    uint32_t dwell_ms;     /* time spent on a frequency with nothing heard */
    uint32_t hold_ms;      /* time kept after the last reading at or above the threshold */
    uint32_t since_ms;
    uint32_t last_hit_ms;
    bool     started;
    bool     locked;
} sub_hop_t;

void sub_hop_init(sub_hop_t *h, uint32_t dwell_ms, uint32_t hold_ms);

/* Feeds one RSSI reading taken at now_ms. Returns 1 when the receiver should
 * retune to sub_hop_at(h->idx): a frequency is left only after dwell_ms, and not
 * while a reading at or above thresh_dbm is less than hold_ms old. */
int sub_hop_tick(sub_hop_t *h, uint32_t now_ms, int rssi_dbm, int thresh_dbm);

typedef struct {
    uint32_t hz;
    int      dbm;
    uint32_t t_ms;
    bool     have;
} sub_peak_t;

/* Keeps the strongest reading of the last hold_ms: a stronger (or equal) one
 * replaces it at once, a weaker one only after the held reading is hold_ms old. */
void sub_peak_update(sub_peak_t *p, uint32_t hz, int dbm, uint32_t now_ms, uint32_t hold_ms);
