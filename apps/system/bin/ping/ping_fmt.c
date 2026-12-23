#include "ping_fmt.h"

#include <stdio.h>
#include <string.h>

static int number(const char *s, int max, int *out)
{
    if (!*s) return -1;
    int v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (*s - '0');
        if (v > max) return -1;
    }
    *out = v;
    return 0;
}

int ping_parse(int argc, char **argv, ping_args_t *a, const char **bad_arg)
{
    memset(a, 0, sizeof *a);
    a->wait_s = PING_WAIT_DEFAULT_S;
    *bad_arg = NULL;
    int i = 1;
    for (; i < argc; i++) {
        const char *s = argv[i];
        if (s[0] != '-' || !s[1]) break;
        if (strcmp(s, "--") == 0) { i++; break; }
        for (const char *f = s + 1; *f; f++) {
            if (*f == 'q') { a->quiet = 1; continue; }
            if (*f == 'v') { a->verbose = 1; continue; }
            if (*f != 'c' && *f != 'W') return *f;
            const char *num = f[1] ? f + 1 : (i + 1 < argc ? argv[++i] : "");
            int v;
            if (*f == 'c') {
                if (number(num, PING_COUNT_MAX, &v) != 0 || v < 1) { *bad_arg = num; return 'c'; }
                a->count = v;
            } else {
                if (number(num, PING_WAIT_MAX_S, &v) != 0 || v < 1) { *bad_arg = num; return 'W'; }
                a->wait_s = v;
            }
            break;
        }
    }
    if (i >= argc) return '-';
    a->host = argv[i];
    if (i + 1 < argc) {
        *bad_arg = argv[i + 1];
        return '-';
    }
    return 0;
}

void ping_fmt_header(const char *host, const char *ip, char *out, size_t cap)
{
    snprintf(out, cap, "PING %s (%s): %d data bytes", host, ip, PING_DATA_LEN);
}

void ping_fmt_reply(int bytes, const char *ip, int seq, int ttl, int64_t rtt_us,
                    char *out, size_t cap)
{
    if (rtt_us < 0) rtt_us = 0;
    snprintf(out, cap, "%d bytes from %s: seq=%d ttl=%d time=%ld.%03ld ms", bytes, ip, seq, ttl,
             (long)(rtt_us / 1000), (long)(rtt_us % 1000));
}

void ping_stats_add(ping_stats_t *s, int64_t rtt_us)
{
    if (s->received == 0 || rtt_us < s->min_us) s->min_us = rtt_us;
    if (rtt_us > s->max_us) s->max_us = rtt_us;
    s->sum_us += rtt_us;
    s->received++;
}

int ping_fmt_stats(const ping_stats_t *s, char lines[2][128])
{
    int loss = s->sent > 0 ? (s->sent - s->received) * 100 / s->sent : 0;
    snprintf(lines[0], 128, "%d packets transmitted, %d packets received, %d%% packet loss",
             s->sent, s->received, loss);
    if (s->received == 0) return 1;
    int64_t avg = s->sum_us / s->received;
    snprintf(lines[1], 128, "round-trip min/avg/max = %ld.%03ld/%ld.%03ld/%ld.%03ld ms",
             (long)(s->min_us / 1000), (long)(s->min_us % 1000),
             (long)(avg / 1000), (long)(avg % 1000),
             (long)(s->max_us / 1000), (long)(s->max_us % 1000));
    return 2;
}

void ping_fmt_bad_address(const char *host, char *out, size_t cap)
{
    snprintf(out, cap, "ping: bad address '%s'", host);
}

int ping_run(const ping_args_t *a, const ping_env_t *e, ping_stats_t *st)
{
    for (int seq = 0; a->count == 0 || seq < a->count; seq++) {
        if (e->send(e->ctx, seq) < 0) return -1;
        st->sent++;

        ping_reply_t r;
        int w = e->wait(e->ctx, seq, a->wait_s, &r);
        if (w == 1) {
            ping_stats_add(st, r.rtt_us);
            if (!a->quiet) {
                char line[160];
                ping_fmt_reply(r.bytes, r.ip, seq, r.ttl, r.rtt_us, line, sizeof line);
                e->line(e->ctx, line);
            }
        } else if (w < 0) {
            return w == -1 ? -1 : 0;
        }
        if (a->count == 0 || seq < a->count - 1) {
            if (e->rest(e->ctx)) return 0;
        }
    }
    return 0;
}
