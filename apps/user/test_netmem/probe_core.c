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

static int parse_mode(int argc, char **argv, probe_args_t *out)
{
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
        if (argc < 5 || argc > 7) return -EINVAL;
        out->mode = PROBE_SOURCE;
        out->chunk = PROBE_SEND_CHUNK;
        out->sender = PROBE_SEND_FILL;
        if (parse_host(argv[2], out->host) != 0) return -EINVAL;
        if (parse_uint(argv[3], 65535, &out->port) != 0 || out->port < 1) return -EINVAL;
        if (parse_uint(argv[4], PROBE_MAX_SECONDS, &out->seconds) != 0 || out->seconds < 1)
            return -EINVAL;
        if (argc >= 6 && (parse_uint(argv[5], PROBE_SEND_CHUNK, &out->chunk) != 0 ||
                          out->chunk < 1))
            return -EINVAL;
        if (argc == 7) {
            if (strcmp(argv[6], "fill") == 0) out->sender = PROBE_SEND_FILL;
            else if (strcmp(argv[6], "block") == 0) out->sender = PROBE_SEND_BLOCK;
            else if (strcmp(argv[6], "one") == 0) out->sender = PROBE_SEND_ONE;
            else return -EINVAL;
        }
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
    if (strcmp(mode, "get") == 0) {
        if (argc != 5) return -EINVAL;
        out->mode = PROBE_GET;
        if (parse_host(argv[2], out->host) != 0) return -EINVAL;
        if (parse_uint(argv[3], 65535, &out->port) != 0 || out->port < 1) return -EINVAL;
        size_t n = strlen(argv[4]);
        if (argv[4][0] != '/' || n >= PROBE_PATH_MAX) return -EINVAL;
        for (size_t i = 0; i < n; i++)
            if (argv[4][i] <= ' ' || argv[4][i] > '~') return -EINVAL;
        memcpy(out->path, argv[4], n + 1);
        return 0;
    }
    if (strcmp(mode, "logs") == 0) {
        if (argc != 4) return -EINVAL;
        out->mode = PROBE_LOGS;
        if (parse_uint(argv[2], PROBE_MAX_LOGS, &out->count) != 0 || out->count < 1)
            return -EINVAL;
        if (parse_uint(argv[3], PROBE_MAX_LOG_MS, &out->interval_ms) != 0 ||
            out->interval_ms < PROBE_MIN_LOG_MS)
            return -EINVAL;
        return 0;
    }
    return -EINVAL;
}

int probe_parse(int argc, char **argv, probe_args_t *out)
{
    memset(out, 0, sizeof(*out));
    if (argc >= 2 && strcmp(argv[1], "--peer") == 0) {
        if (argc < 4 || parse_host(argv[2], out->peer) != 0 || strcmp(argv[3], "--peer") == 0)
            return -EINVAL;
        char *shifted[16];
        if (argc - 2 > 16) return -EINVAL;
        shifted[0] = argv[0];
        for (int i = 3; i < argc; i++) shifted[i - 2] = argv[i];
        char peer[16];
        memcpy(peer, out->peer, sizeof(peer));
        int rc = parse_mode(argc - 2, shifted, out);
        memcpy(out->peer, peer, sizeof(peer));
        return rc;
    }
    return parse_mode(argc, argv, out);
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

int probe_iface_ready(const char *name, uint32_t addr)
{
    return name && strcmp(name, PROBE_IFACE) == 0 && addr != 0;
}

int probe_format_get(char *out, size_t n, const char *host, const char *path)
{
    int w = snprintf(out, n, "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
    return (w < 0 || (size_t)w >= n) ? -EINVAL : w;
}

void probe_http_init(probe_http_t *h)
{
    memset(h, 0, sizeof(*h));
}

static int status_code(const char *line)
{
    if (strncmp(line, "HTTP/", 5) != 0) return 0;
    const char *sp = strchr(line, ' ');
    if (!sp) return 0;
    int v = 0, digits = 0;
    for (sp++; *sp >= '0' && *sp <= '9' && digits < 3; sp++, digits++) v = v * 10 + (*sp - '0');
    return (digits == 3 && v >= 100 && v <= 599) ? v : 0;
}

void probe_http_feed(probe_http_t *h, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = data[i];
        if (h->state == 2) {
            h->body += len - i;
            return;
        }
        if (h->state == 0) {
            if (c == '\n') {
                h->status = status_code(h->line);
                h->state = 1;
                h->tail = 0x0A;
            } else if (c != '\r' && h->line_len < sizeof(h->line) - 1) {
                h->line[h->line_len++] = c;
            }
            continue;
        }
        h->tail = (h->tail << 8) | (uint8_t)c;
        if ((h->tail & 0xFFFFu) == 0x0A0Au || (h->tail & 0xFFFFFFu) == 0x0A0D0Au) h->state = 2;
    }
}

int probe_format_get_result(char *out, size_t n, const probe_http_t *h, uint32_t ms)
{
    return snprintf(out, n, "netmem: get status=%d line=%s body=%lu ms=%u\r\n", h->status,
                    h->line, (unsigned long)h->body, (unsigned)ms);
}

const char *probe_send_name(probe_send_t m)
{
    switch (m) {
    case PROBE_SEND_FILL:  return "fill";
    case PROBE_SEND_BLOCK: return "block";
    case PROBE_SEND_ONE:   return "one";
    }
    return "?";
}

int probe_source_run(const probe_io_t *io, uint32_t seconds, const char *chunk, size_t chunk_len,
                     probe_send_t sender, probe_source_result_t *out)
{
    memset(out, 0, sizeof(*out));
    out->sender = sender;
    int fd = io->open_conn(io->ctx);
    if (fd < 0) return -ECONNREFUSED;
    out->connected = 1;
    if (io->connected) io->connected(io->ctx);

    const uint32_t start = io->now_ms(io->ctx);
    const uint32_t limit = seconds * 1000u;
    while (!io->stopped(io->ctx) && io->now_ms(io->ctx) - start < limit) {
        if (sender == PROBE_SEND_BLOCK) {
            long n = io->send(io->ctx, fd, chunk, chunk_len, 1);
            if (n < 0) break;
            out->wakes++;
            if (n == 0) { out->eagain++; continue; }
            out->sends++;
            if ((size_t)n < chunk_len) out->shorts++;
            out->total += (uint64_t)n;
            continue;
        }
        int ready = io->wait_writable(io->ctx, fd, PROBE_WRITE_SLICE_MS);
        if (ready < 0) break;
        if (ready == 0) continue;
        out->wakes++;
        int failed = 0;
        while (!io->stopped(io->ctx) && io->now_ms(io->ctx) - start < limit) {
            long n = io->send(io->ctx, fd, chunk, chunk_len, 0);
            if (n < 0) { failed = 1; break; }
            if (n == 0) { out->eagain++; break; }
            out->sends++;
            if ((size_t)n < chunk_len) out->shorts++;
            out->total += (uint64_t)n;
            if (sender == PROBE_SEND_ONE) break;
        }
        if (failed) break;
    }
    out->ms = io->now_ms(io->ctx) - start;
    io->close_conn(io->ctx, fd);
    return 0;
}

int probe_format_source_stats(char *out, size_t n, const probe_source_result_t *r, size_t chunk)
{
    uint32_t per_wake = r->wakes ? (uint32_t)(r->total / r->wakes) : 0;
    uint32_t per_s = r->ms ? (uint32_t)((uint64_t)r->wakes * 1000u / r->ms) : 0;
    return snprintf(out, n,
                    "netmem: source-stats chunk=%u mode=%s wakes=%u sends=%u eagain=%u short=%u bytes_per_wake=%u wakes_per_s=%u\r\n",
                    (unsigned)chunk, probe_send_name(r->sender), (unsigned)r->wakes, (unsigned)r->sends, (unsigned)r->eagain,
                    (unsigned)r->shorts, (unsigned)per_wake, (unsigned)per_s);
}
