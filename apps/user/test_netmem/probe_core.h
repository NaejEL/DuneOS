#pragma once

#include <stddef.h>
#include <stdint.h>

typedef enum {
    PROBE_SOCKETS,   /* open N sockets, hold, close */
    PROBE_SINK,      /* accept and drain TCP connections */
    PROBE_SOURCE,    /* send for T seconds */
    PROBE_CONNS      /* hold N established connections */
} probe_mode_t;

#define PROBE_MAX_SOCKETS  16
#define PROBE_MAX_CONNS    4
#define PROBE_MAX_SECONDS  600
#define PROBE_DEFAULT_PORT 5601

typedef struct {
    probe_mode_t mode;
    int          tcp;          /* sockets: 1 = TCP, 0 = UDP */
    int          count;        /* sockets, conns */
    int          port;
    int          seconds;      /* source, conns, sink (0 = until killed) */
    char         host[16];     /* dotted IPv4, source and conns */
} probe_args_t;

typedef struct {
    uint32_t free;
    uint32_t largest;
    uint32_t low_water;
} probe_mem_t;

/*
 *   sockets <udp|tcp> <n>
 *   sink [port] [seconds]
 *   source <ipv4> <port> <seconds>
 *   conns <ipv4> <port> <n> [seconds]
 * argv[0] is the program name. Returns 0, or -EINVAL.
 */
int probe_parse(int argc, char **argv, probe_args_t *out);

/* "netmem: <label> free=<F> largest=<L> low=<W> dfree=<d> dlargest=<d> dlow=<d>",
 * the deltas against `base`. One parsable line per measurement. */
int probe_format_mem(char *out, size_t n, const char *label,
                     const probe_mem_t *base, const probe_mem_t *now);

/* "netmem: <label> bytes=<B> ms=<T> kBps=<K>", K in KB/s (1 KB = 1000 B). */
int probe_format_rate(char *out, size_t n, const char *label, uint64_t bytes, uint32_t ms);
