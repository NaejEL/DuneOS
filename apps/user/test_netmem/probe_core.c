#include "probe_core.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static int parse_uint(const char *s, int max, int *out)
{
    if (!s || !*s) return -EINVAL;
    long v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -EINVAL;
        v = v * 10 + (*s - '0');
        if (v > max) return -EINVAL;
    }
    *out = (int)v;
    return 0;
}

static int parse_host(const char *s, char out[16])
{
    if (!s) return -EINVAL;
    size_t n = strlen(s);
    if (n < 7 || n > 15) return -EINVAL;
    int dots = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '.') dots++;
        else if (s[i] < '0' || s[i] > '9') return -EINVAL;
    }
    if (dots != 3) return -EINVAL;
    memcpy(out, s, n + 1);
    return 0;
}

int probe_parse(int argc, char **argv, probe_args_t *out)
{
    memset(out, 0, sizeof(*out));
    if (argc < 2) return -EINVAL;
    const char *mode = argv[1];

    if (strcmp(mode, "sockets") == 0) {
        if (argc != 4) return -EINVAL;
        out->mode = PROBE_SOCKETS;
        if (strcmp(argv[2], "tcp") == 0) out->tcp = 1;
        else if (strcmp(argv[2], "udp") != 0) return -EINVAL;
        if (parse_uint(argv[3], PROBE_MAX_SOCKETS, &out->count) != 0 || out->count < 1)
            return -EINVAL;
        return 0;
    }
    if (strcmp(mode, "sink") == 0) {
        if (argc > 4) return -EINVAL;
        out->mode = PROBE_SINK;
        out->port = PROBE_DEFAULT_PORT;
        if (argc >= 3 && (parse_uint(argv[2], 65535, &out->port) != 0 || out->port < 1))
            return -EINVAL;
        if (argc == 4 && parse_uint(argv[3], PROBE_MAX_SECONDS, &out->seconds) != 0)
            return -EINVAL;
        return 0;
    }
    if (strcmp(mode, "source") == 0) {
        if (argc != 5) return -EINVAL;
        out->mode = PROBE_SOURCE;
        if (parse_host(argv[2], out->host) != 0) return -EINVAL;
        if (parse_uint(argv[3], 65535, &out->port) != 0 || out->port < 1) return -EINVAL;
        if (parse_uint(argv[4], PROBE_MAX_SECONDS, &out->seconds) != 0 || out->seconds < 1)
            return -EINVAL;
        return 0;
    }
    if (strcmp(mode, "conns") == 0) {
        if (argc < 5 || argc > 6) return -EINVAL;
        out->mode = PROBE_CONNS;
        out->tcp = 1;
        if (parse_host(argv[2], out->host) != 0) return -EINVAL;
        if (parse_uint(argv[3], 65535, &out->port) != 0 || out->port < 1) return -EINVAL;
        if (parse_uint(argv[4], PROBE_MAX_CONNS, &out->count) != 0 || out->count < 1)
            return -EINVAL;
        out->seconds = 2;
        if (argc == 6 && (parse_uint(argv[5], PROBE_MAX_SECONDS, &out->seconds) != 0 ||
                          out->seconds < 1))
            return -EINVAL;
        return 0;
    }
    return -EINVAL;
}

int probe_format_mem(char *out, size_t n, const char *label,
                     const probe_mem_t *base, const probe_mem_t *now)
{
    return snprintf(out, n,
                    "netmem: %s free=%u largest=%u low=%u dfree=%+ld dlargest=%+ld dlow=%+ld\r\n",
                    label, (unsigned)now->free, (unsigned)now->largest, (unsigned)now->low_water,
                    (long)((int64_t)now->free - (int64_t)base->free),
                    (long)((int64_t)now->largest - (int64_t)base->largest),
                    (long)((int64_t)now->low_water - (int64_t)base->low_water));
}

int probe_format_rate(char *out, size_t n, const char *label, uint64_t bytes, uint32_t ms)
{
    uint32_t kBps = ms ? (uint32_t)(bytes / ms) : 0;
    return snprintf(out, n, "netmem: %s bytes=%lu ms=%u kBps=%u\r\n", label,
                    (unsigned long)bytes, (unsigned)ms, (unsigned)kBps);
}
