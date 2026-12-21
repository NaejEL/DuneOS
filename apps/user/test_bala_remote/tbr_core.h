#pragma once

/*
 * The pure half of test_bala_remote, the browser-less client of bala's web remote: the
 * argument parser, the request builder for each pattern and the latency statistics.
 * It sends commands and reads status; there is no way to switch the motors from here.
 */

#include <stdint.h>
#include <stddef.h>

#define TBR_RATE_MIN     1
#define TBR_RATE_MAX     20
#define TBR_RATE_DEFAULT 10
#define TBR_SECONDS_DEFAULT 10
#define TBR_SECONDS_MAX  3600
#define TBR_HIST_MS      512     /* latencies from this value up share the last bucket */
#define TBR_HOST_MAX     16
#define TBR_TOKEN_MAX    16

typedef enum {
    TBR_STATUS = 0,
    TBR_DRIVE,
    TBR_BADTOKEN,
    TBR_SECOND,
} tbr_pattern_t;

typedef struct {
    char          host[TBR_HOST_MAX];
    uint16_t      port;
    char          token[TBR_TOKEN_MAX];
    int           rate;
    int           seconds;
    tbr_pattern_t pattern;
} tbr_args_t;

/* `--host <ipv4> [--port <n>] --token <t> [--rate <hz>] [--seconds <s>] [--pattern <p>]`,
 * argv[0] being the program name. 0, or -EINVAL for a missing host or token, an unknown or
 * repeated option, a host that is not a dotted IPv4, a port outside 1..65535, a rate outside
 * 1..20, seconds outside 1..3600 or an unknown pattern. */
int tbr_parse_args(int argc, char **argv, tbr_args_t *out);

/* The URL of request number `n` (0-based) of a run at `rate` Hz: a status read, or a drive
 * command of +-0.3 speed and turn that flips every second. The length, or -E2BIG. */
int tbr_url(const tbr_args_t *a, uint32_t n, int rate, char *out, size_t outsz);

/* The same for the closing zero command of a driving pattern; 0 when the pattern drives
 * nothing (status, badtoken). */
int tbr_stop_url(const tbr_args_t *a, uint32_t n, char *out, size_t outsz);

typedef struct {
    uint32_t ok, err;
    uint32_t s200, s403, s409, s429;
    uint32_t max_ms;
    uint32_t hist[TBR_HIST_MS];
    uint32_t n;
} tbr_stats_t;

void tbr_stats_init(tbr_stats_t *s);

/* One request: status 0 for a transport error (timeout, refused), else the HTTP status. */
void tbr_stats_add(tbr_stats_t *s, int status, uint32_t lat_ms);

/* The latency below which `pct` percent of the answered requests fell, in ms. */
uint32_t tbr_stats_pct(const tbr_stats_t *s, int pct);

/* `ok=<n> err=<n> s200=<n> s403=<n> s409=<n> s429=<n> lat_ms p50=<n> p95=<n> max=<n>`. */
int tbr_stats_line(const tbr_stats_t *s, char *out, size_t outsz);
