#include "tbr_core.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int parse_uint(const char *s, long lo, long hi, long *out)
{
    if (*s == '\0') return -EINVAL;
    long v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -EINVAL;
        v = v * 10 + (*s - '0');
        if (v > hi) return -EINVAL;
    }
    if (v < lo) return -EINVAL;
    *out = v;
    return 0;
}

static int parse_host(const char *s, char *out)
{
    size_t n = strlen(s);
    if (n < 7 || n >= TBR_HOST_MAX) return -EINVAL;
    int dots = 0, digits = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '.') {
            if (digits == 0) return -EINVAL;
            dots++;
            digits = 0;
        } else if (s[i] >= '0' && s[i] <= '9') {
            if (++digits > 3) return -EINVAL;
        } else {
            return -EINVAL;
        }
    }
    if (dots != 3 || digits == 0) return -EINVAL;
    memcpy(out, s, n + 1);
    return 0;
}

static int parse_token(const char *s, char *out)
{
    size_t n = strlen(s);
    if (n == 0 || n >= TBR_TOKEN_MAX) return -EINVAL;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!ok) return -EINVAL;
    }
    memcpy(out, s, n + 1);
    return 0;
}

static int parse_pattern(const char *s, tbr_pattern_t *out)
{
    static const char *const names[] = { "status", "drive", "badtoken", "second" };
    for (int i = 0; i < 4; i++) {
        if (strcmp(s, names[i]) == 0) {
            *out = (tbr_pattern_t)i;
            return 0;
        }
    }
    return -EINVAL;
}

int tbr_parse_args(int argc, char **argv, tbr_args_t *out)
{
    memset(out, 0, sizeof(*out));
    out->port = 80;
    out->rate = TBR_RATE_DEFAULT;
    out->seconds = TBR_SECONDS_DEFAULT;
    out->pattern = TBR_STATUS;
    unsigned seen = 0;
    for (int i = 1; i < argc; i++) {
        static const char *const opts[] = { "--host", "--port", "--token", "--rate", "--seconds", "--pattern" };
        int which = -1;
        for (int k = 0; k < 6; k++)
            if (strcmp(argv[i], opts[k]) == 0) which = k;
        if (which < 0 || i + 1 >= argc || (seen & (1u << which))) return -EINVAL;
        seen |= 1u << which;
        const char *v = argv[++i];
        long n = 0;
        int rc = 0;
        switch (which) {
        case 0: rc = parse_host(v, out->host); break;
        case 1: rc = parse_uint(v, 1, 65535, &n); out->port = (uint16_t)n; break;
        case 2: rc = parse_token(v, out->token); break;
        case 3: rc = parse_uint(v, TBR_RATE_MIN, TBR_RATE_MAX, &n); out->rate = (int)n; break;
        case 4: rc = parse_uint(v, 1, TBR_SECONDS_MAX, &n); out->seconds = (int)n; break;
        default: rc = parse_pattern(v, &out->pattern); break;
        }
        if (rc != 0) return rc;
    }
    if (!(seen & 1u) || !(seen & 4u)) return -EINVAL;
    return 0;
}

static const char *client_id(const tbr_args_t *a)
{
    return a->pattern == TBR_SECOND ? "tbrB" : "tbrA";
}

static void base(const tbr_args_t *a, char *out, size_t outsz, const char *path, int *len)
{
    *len = snprintf(out, outsz, "http://%s:%u%s", a->host, (unsigned)a->port, path);
}

int tbr_url(const tbr_args_t *a, uint32_t n, int rate, char *out, size_t outsz)
{
    char tok[TBR_TOKEN_MAX];
    memcpy(tok, a->token, sizeof(tok));
    if (a->pattern == TBR_BADTOKEN) tok[0] = tok[0] == 'Z' ? 'Y' : 'Z';

    int len;
    if (a->pattern == TBR_STATUS) {
        base(a, out, outsz, "/s", &len);
        if (len < 0 || (size_t)len >= outsz) return -E2BIG;
        int m = snprintf(out + len, outsz - (size_t)len, "?k=%s&c=%s", tok, client_id(a));
        return m < 0 || (size_t)(len + m) >= outsz ? -E2BIG : len + m;
    }
    bool up = (n / (uint32_t)(rate > 0 ? rate : 1)) % 2 == 0;
    base(a, out, outsz, "/c", &len);
    if (len < 0 || (size_t)len >= outsz) return -E2BIG;
    int m = snprintf(out + len, outsz - (size_t)len, "?k=%s&s=%s&t=%s&q=%lu&c=%s", tok,
                     up ? "0.3" : "-0.3", up ? "0.3" : "-0.3", (unsigned long)n + 1,
                     client_id(a));
    return m < 0 || (size_t)(len + m) >= outsz ? -E2BIG : len + m;
}

int tbr_stop_url(const tbr_args_t *a, uint32_t n, char *out, size_t outsz)
{
    if (a->pattern == TBR_STATUS || a->pattern == TBR_BADTOKEN) return 0;
    int len;
    base(a, out, outsz, "/c", &len);
    if (len < 0 || (size_t)len >= outsz) return -E2BIG;
    int m = snprintf(out + len, outsz - (size_t)len, "?k=%s&s=0&t=0&q=%lu&c=%s", a->token,
                     (unsigned long)n + 1, client_id(a));
    return m < 0 || (size_t)(len + m) >= outsz ? -E2BIG : len + m;
}

void tbr_stats_init(tbr_stats_t *s)
{
    memset(s, 0, sizeof(*s));
}

void tbr_stats_add(tbr_stats_t *s, int status, uint32_t lat_ms)
{
    if (status == 0) {
        s->err++;
        return;
    }
    s->ok++;
    if (status == 200) s->s200++;
    else if (status == 403) s->s403++;
    else if (status == 409) s->s409++;
    else if (status == 429) s->s429++;
    s->n++;
    if (lat_ms > s->max_ms) s->max_ms = lat_ms;
    s->hist[lat_ms < TBR_HIST_MS ? lat_ms : TBR_HIST_MS - 1]++;
}

uint32_t tbr_stats_pct(const tbr_stats_t *s, int pct)
{
    if (s->n == 0) return 0;
    uint32_t need = (uint32_t)(((uint64_t)s->n * (uint64_t)pct + 99) / 100);
    if (need == 0) need = 1;
    uint32_t seen = 0;
    for (uint32_t i = 0; i < TBR_HIST_MS; i++) {
        seen += s->hist[i];
        if (seen >= need) return i == TBR_HIST_MS - 1 ? s->max_ms : i;
    }
    return s->max_ms;
}

int tbr_stats_line(const tbr_stats_t *s, char *out, size_t outsz)
{
    int n = snprintf(out, outsz,
                     "ok=%lu err=%lu s200=%lu s403=%lu s409=%lu s429=%lu lat_ms p50=%lu p95=%lu max=%lu",
                     (unsigned long)s->ok, (unsigned long)s->err, (unsigned long)s->s200,
                     (unsigned long)s->s403, (unsigned long)s->s409, (unsigned long)s->s429,
                     (unsigned long)tbr_stats_pct(s, 50), (unsigned long)tbr_stats_pct(s, 95),
                     (unsigned long)s->max_ms);
    return n < 0 || (size_t)n >= outsz ? -E2BIG : n;
}
