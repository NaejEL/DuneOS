/*
 * sub_file — Flipper ".sub" reader/writer. See <duneos/sub_file.h>.
 */

#include "duneos/sub_file.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILETYPE_RAW "Flipper SubGhz RAW File"
#define FILETYPE_KEY "Flipper SubGhz Key File"

/* Samples written per RAW_Data line; re-parse concatenates across lines, so
 * the chunk size does not change the parsed sequence. */
#define RAW_CHUNK 32

static const struct {
    sub_preset_t preset;
    const char  *canonical;
    const char  *shortname;
    cc1101_mod_t mod;
} PRESETS[] = {
    { SUB_PRESET_OOK_270,  "FuriHalSubGhzPresetOok270Async",     "OOK270",  CC1101_MOD_OOK  },
    { SUB_PRESET_OOK_650,  "FuriHalSubGhzPresetOok650Async",     "OOK650",  CC1101_MOD_OOK  },
    { SUB_PRESET_2FSK_238, "FuriHalSubGhzPreset2FSKDev238Async", "2FSK238", CC1101_MOD_2FSK },
    { SUB_PRESET_2FSK_476, "FuriHalSubGhzPreset2FSKDev476Async", "2FSK476", CC1101_MOD_2FSK },
};
#define N_PRESETS (sizeof(PRESETS) / sizeof(PRESETS[0]))

const char *sub_preset_canonical(sub_preset_t preset)
{
    for (size_t i = 0; i < N_PRESETS; i++)
        if (PRESETS[i].preset == preset) return PRESETS[i].canonical;
    return "";
}

const char *sub_preset_short(sub_preset_t preset)
{
    for (size_t i = 0; i < N_PRESETS; i++)
        if (PRESETS[i].preset == preset) return PRESETS[i].shortname;
    return "?";
}

int sub_preset_from_name(const char *name, sub_preset_t *out)
{
    if (!name || !out) return -EINVAL;
    for (size_t i = 0; i < N_PRESETS; i++) {
        if (strcmp(name, PRESETS[i].canonical) == 0) {
            *out = PRESETS[i].preset;
            return 0;
        }
    }
    return -ENOTSUP;
}

cc1101_mod_t sub_preset_mod(sub_preset_t preset)
{
    for (size_t i = 0; i < N_PRESETS; i++)
        if (PRESETS[i].preset == preset) return PRESETS[i].mod;
    return CC1101_MOD_OOK;
}

cc1101_rx_preset_t sub_preset_rx(sub_preset_t preset)
{
    switch (preset) {
    case SUB_PRESET_OOK_270:  return CC1101_RX_OOK_270;
    case SUB_PRESET_OOK_650:  return CC1101_RX_OOK_650;
    case SUB_PRESET_2FSK_238: return CC1101_RX_2FSK_238;
    case SUB_PRESET_2FSK_476: return CC1101_RX_2FSK_476;
    case SUB_PRESET_COUNT:    break;
    }
    return CC1101_RX_PRESET_COUNT;
}

bool sub_is_sub_filename(const char *name)
{
    if (!name) return false;
    size_t len = strlen(name);
    if (len < 4) return false;
    const char *ext = name + len - 4;
    return (ext[0] == '.' &&
            (ext[1] == 's' || ext[1] == 'S') &&
            (ext[2] == 'u' || ext[2] == 'U') &&
            (ext[3] == 'b' || ext[3] == 'B'));
}

/* ----- parsing ----------------------------------------------------------- */

/* Copy [b,e) into dst[0..cap), NUL terminated. Returns 1 when it fit. */
static int copy_bounded(char *dst, size_t cap, const char *b, const char *e)
{
    size_t n = (size_t)(e - b);
    if (n >= cap) return 0;
    memcpy(dst, b, n);
    dst[n] = '\0';
    return 1;
}

/* Match "<key>:" at the head of [b,e). On a match, returns the value start
 * (one past the ':', a single leading space skipped) through *val; else NULL. */
static const char *field(const char *b, const char *e, const char *key)
{
    size_t klen = strlen(key);
    if ((size_t)(e - b) < klen + 1) return NULL;
    if (memcmp(b, key, klen) != 0 || b[klen] != ':') return NULL;
    const char *v = b + klen + 1;
    if (v < e && *v == ' ') v++;
    return v;
}

/* Parse one signed integer token [b,e) with no trailing garbage. */
static int parse_i32(const char *b, const char *e, int32_t *out)
{
    if (b >= e) return -EINVAL;
    char buf[16];
    if (!copy_bounded(buf, sizeof(buf), b, e)) return -EINVAL;
    errno = 0;
    char *endp;
    long v = strtol(buf, &endp, 10);
    if (errno != 0 || *endp != '\0' || endp == buf) return -EINVAL;
    if (v < INT32_MIN || v > INT32_MAX) return -EINVAL;
    *out = (int32_t)v;
    return 0;
}

static int parse_u32(const char *b, const char *e, uint32_t *out)
{
    if (b >= e) return -EINVAL;
    char buf[16];
    if (!copy_bounded(buf, sizeof(buf), b, e)) return -EINVAL;
    errno = 0;
    char *endp;
    unsigned long v = strtoul(buf, &endp, 10);
    if (errno != 0 || *endp != '\0' || endp == buf || buf[0] == '-') return -EINVAL;
    if (v > UINT32_MAX) return -EINVAL;
    *out = (uint32_t)v;
    return 0;
}

/* Walk the space-separated tokens of a RAW_Data value, appending each to
 * samples. Sets *bad on a non-integer token, *overflow when the array is full.
 * Keeps scanning so the caller can report the first hard error in field
 * order. */
static void raw_tokens(const char *b, const char *e, int32_t *samples,
                       size_t max_samples, size_t *ns, int *bad, int *overflow)
{
    const char *p = b;
    while (p < e) {
        while (p < e && *p == ' ') p++;
        if (p >= e) break;
        const char *tok = p;
        while (p < e && *p != ' ') p++;
        int32_t v;
        if (parse_i32(tok, p, &v) < 0) { *bad = 1; return; }
        if (!samples || *ns >= max_samples) { *overflow = 1; continue; }
        samples[(*ns)++] = v;
    }
}

int sub_parse(const char *text, size_t len, sub_meta_t *meta,
              int32_t *samples, size_t max_samples, size_t *n_samples)
{
    if (!text || !meta) return -EINVAL;
    memset(meta, 0, sizeof(*meta));
    if (n_samples) *n_samples = 0;

    enum { FT_NONE, FT_RAW, FT_KEY, FT_BAD } ft = FT_NONE;
    int have_freq = 0, have_preset = 0, preset_unknown = 0;
    int bad_token = 0, overflow = 0;
    size_t ns = 0;

    const char *p = text, *end = text + len;
    while (p < end) {
        const char *nl = p;
        while (nl < end && *nl != '\n') nl++;
        if (nl == end) nl = NULL;
        const char *le = nl ? nl : end;
        const char *ls = p;
        p = nl ? nl + 1 : end;
        if (le > ls && le[-1] == '\r') le--;
        if (ls == le) continue;

        const char *v;
        if ((v = field(ls, le, "Filetype")) != NULL) {
            size_t n = (size_t)(le - v);
            if (n == strlen(FILETYPE_RAW) && memcmp(v, FILETYPE_RAW, n) == 0)
                ft = FT_RAW;
            else if (n == strlen(FILETYPE_KEY) && memcmp(v, FILETYPE_KEY, n) == 0)
                ft = FT_KEY;
            else
                ft = FT_BAD;
        } else if ((v = field(ls, le, "Frequency")) != NULL) {
            if (parse_u32(v, le, &meta->frequency_hz) == 0) have_freq = 1;
        } else if ((v = field(ls, le, "Preset")) != NULL) {
            copy_bounded(meta->preset_name, sizeof(meta->preset_name), v, le);
            if (sub_preset_from_name(meta->preset_name, &meta->preset) == 0)
                have_preset = 1;
            else
                preset_unknown = 1;
        } else if ((v = field(ls, le, "Protocol")) != NULL) {
            copy_bounded(meta->protocol, sizeof(meta->protocol), v, le);
        } else if ((v = field(ls, le, "RAW_Data")) != NULL) {
            raw_tokens(v, le, samples, max_samples, &ns, &bad_token, &overflow);
        } else if ((v = field(ls, le, "Bit")) != NULL) {
            parse_u32(v, le, &meta->bit);
        } else if ((v = field(ls, le, "Key")) != NULL) {
            copy_bounded(meta->key, sizeof(meta->key), v, le);
        }
        /* Version and any other line (TE, Add_data, …) are ignored. */
    }

    if (ft != FT_RAW && ft != FT_KEY) return -EINVAL;
    meta->is_raw = (ft == FT_RAW);

    if (!have_freq) return -EINVAL;
    uint32_t word;
    if (cc1101_freq_word(CC1101_DEFAULT_XOSC_HZ, meta->frequency_hz, &word) < 0)
        return -EINVAL;

    if (preset_unknown || !have_preset) return -ENOTSUP;

    if (meta->is_raw) {
        if (bad_token) return -EINVAL;
        if (overflow) return -E2BIG;
        if (ns == 0) return -EINVAL;
        meta->replayable = true;
        if (n_samples) *n_samples = ns;
    }
    return 0;
}

/* ----- serialising ------------------------------------------------------- */

/* Append a printf'd chunk to out, tracking the running length. Never writes
 * past cap; sets *full when it would. */
static void append(char *out, size_t cap, size_t *len, int *full,
                   const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

static void append(char *out, size_t cap, size_t *len, int *full,
                   const char *fmt, ...)
{
    if (*full) return;
    va_list ap;
    va_start(ap, fmt);
    size_t room = (*len < cap) ? cap - *len : 0;
    int w = vsnprintf(out + *len, room, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= room) { *full = 1; return; }
    *len += (size_t)w;
}

int sub_serialize(const sub_meta_t *meta, const int32_t *samples, size_t n,
                  char *out, size_t cap, size_t *written)
{
    if (!meta || !out || cap == 0 || (n > 0 && !samples)) return -EINVAL;

    const char *proto = meta->protocol[0] ? meta->protocol : "RAW";
    size_t len = 0;
    int full = 0;

    append(out, cap, &len, &full, "Filetype: %s\n", FILETYPE_RAW);
    append(out, cap, &len, &full, "Version: 1\n");
    append(out, cap, &len, &full, "Frequency: %lu\n",
           (unsigned long)meta->frequency_hz);
    append(out, cap, &len, &full, "Preset: %s\n",
           sub_preset_canonical(meta->preset));
    append(out, cap, &len, &full, "Protocol: %s\n", proto);

    for (size_t i = 0; i < n; i += RAW_CHUNK) {
        append(out, cap, &len, &full, "RAW_Data:");
        size_t end = (i + RAW_CHUNK < n) ? i + RAW_CHUNK : n;
        for (size_t j = i; j < end; j++)
            append(out, cap, &len, &full, " %ld", (long)samples[j]);
        append(out, cap, &len, &full, "\n");
    }

    if (full) return -ENOSPC;
    if (written) *written = len;
    return 0;
}

/* ----- display helpers --------------------------------------------------- */

int sub_format_meta(const sub_meta_t *meta, char *out, size_t cap)
{
    if (!meta || !out || cap == 0) return -EINVAL;
    uint32_t hz = meta->frequency_hz;
    const char *proto = meta->protocol[0] ? meta->protocol : "?";
    int w = snprintf(out, cap, "%lu.%03lu MHz  %s  %s",
                     (unsigned long)(hz / 1000000u),
                     (unsigned long)(hz % 1000000u / 1000u),
                     sub_preset_short(meta->preset), proto);
    if (w < 0 || (size_t)w >= cap) return -EINVAL;
    return 0;
}
