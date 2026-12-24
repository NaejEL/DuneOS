#pragma once

#include <stddef.h>
#include <stdint.h>

typedef enum {
    PROBE_SOCKETS,   /* open N sockets, hold, close */
    PROBE_SINK,      /* accept and drain TCP connections */
    PROBE_SOURCE,    /* send for T seconds */
    PROBE_CONNS,     /* hold N established connections */
    PROBE_GET,       /* HTTP GET <path>, print the status line and the byte count */
    PROBE_LOGS       /* write <count> error records to /dev/kmsg, one per <interval_ms> */
} probe_mode_t;

/* How `source` sends: each writable wake `fill`s the buffer until would-block, makes `one` send,
 * or the sender does not wait at all and makes `block`ing sends. */
typedef enum {
    PROBE_SEND_FILL,
    PROBE_SEND_BLOCK,
    PROBE_SEND_ONE
} probe_send_t;

#define PROBE_MAX_SOCKETS  16
#define PROBE_MAX_CONNS    4
#define PROBE_MAX_SECONDS  600
#define PROBE_DEFAULT_PORT 5601
#define PROBE_PATH_MAX     48
#define PROBE_MAX_LOGS     1000
#define PROBE_MAX_LOG_MS   60000
/* /dev/kmsg admits KLOG_RATE_MAX (20) records per second per task: 55 ms keeps every record. */
#define PROBE_MIN_LOG_MS   55

typedef struct {
    probe_mode_t mode;
    int          tcp;          /* sockets: 1 = TCP, 0 = UDP */
    int          count;        /* sockets, conns */
    int          port;
    int          seconds;      /* source, conns, sink (0 = until killed) */
    int          interval_ms;  /* logs */
    int          chunk;        /* source: bytes per send(), 1..PROBE_SEND_CHUNK */
    probe_send_t sender;       /* source: how it sends, PROBE_SEND_FILL by default */
    char         host[16];     /* dotted IPv4, source, conns and get */
    char         peer[16];     /* --peer: wait for an address instead of a default route */
    char         path[PROBE_PATH_MAX]; /* get */
} probe_args_t;

typedef struct {
    uint32_t free;
    uint32_t largest;
    uint32_t low_water;
} probe_mem_t;

/*
 *   [--peer <ipv4>] sockets <udp|tcp> <n>
 *   sink [port] [seconds]
 *   source <ipv4> <port> <seconds> [chunk [fill|block|one]]
 *       (chunk: bytes per send, default PROBE_SEND_CHUNK; the sender mode needs the chunk before it)
 *   conns <ipv4> <port> <n> [seconds]
 *   get <ipv4> <port> <path>
 *   logs <count> <interval_ms>
 * `--peer <ipv4>` leads the mode: the probe then waits for an address of its own interface
 * (a stand-alone access point gives no default route) rather than for a default route.
 * argv[0] is the program name. Returns 0, or -EINVAL.
 */
int probe_parse(int argc, char **argv, probe_args_t *out);

/* "netmem: <label> free=<F> largest=<L> low=<W> dfree=<d> dlargest=<d> dlow=<d>",
 * the deltas against `base`. One parsable line per measurement. */
int probe_format_mem(char *out, size_t n, const char *label,
                     const probe_mem_t *base, const probe_mem_t *now);

/* "netmem: <label> bytes=<B> ms=<T> kBps=<K>", K in KB/s (1 KB = 1000 B). */
int probe_format_rate(char *out, size_t n, const char *label, uint64_t bytes, uint32_t ms);

#define PROBE_IFACE "wlan0"

/* Whether an IPv4 address (network order) of the interface `name` is the station's own: the
 * station interface with a non-zero address. */
int probe_iface_ready(const char *name, uint32_t addr);

/* "GET <path> HTTP/1.0\r\nHost: <host>\r\nConnection: close\r\n\r\n"; the length, or -EINVAL when
 * it does not fit. */
int probe_format_get(char *out, size_t n, const char *host, const char *path);

/* Incremental parse of an HTTP response: feed each received chunk. */
typedef struct {
    int      state;       /* 0 status line, 1 headers, 2 body */
    int      status;      /* 0 until the status line is complete */
    char     line[48];    /* the status line, without CR LF */
    size_t   line_len;
    uint32_t tail;        /* last four header bytes, to find the blank line */
    uint64_t body;        /* body bytes seen */
} probe_http_t;

void probe_http_init(probe_http_t *h);
void probe_http_feed(probe_http_t *h, const char *data, size_t len);

/* "netmem: get status=<code> line=<status line> body=<B> ms=<T>"; status=0 when no status line
 * arrived. */
int probe_format_get_result(char *out, size_t n, const probe_http_t *h, uint32_t ms);

/*
 * The transfer loop of the `source` mode, over injected I/O so a host test counts descriptors.
 * Every exit path (the time is up, a send that never completes, a send error, a stop request,
 * a connect that fails) closes the descriptor it opened, exactly once. A send that makes no
 * progress is retried against the clock, never waited for: the app reaches its safe point and
 * its end whatever the radio does.
 */
typedef struct {
    int      (*open_conn)(void *ctx);                         /* a connected fd, or -1 */
    int      (*wait_writable)(void *ctx, int fd, uint32_t ms); /* 1 ready, 0 timed out, -1 error */
    long     (*send)(void *ctx, int fd, const void *buf, size_t n, int block); /* bytes; 0 would block; <0 error */
    void     (*close_conn)(void *ctx, int fd);
    uint32_t (*now_ms)(void *ctx);
    int      (*stopped)(void *ctx);                           /* non-zero once a stop was asked */
    void     (*connected)(void *ctx);                         /* may be NULL */
    void     *ctx;
} probe_io_t;

typedef struct {
    uint64_t total;
    uint32_t ms;
    int      connected;
    uint32_t wakes;    /* writable wakes taken */
    uint32_t sends;    /* send() calls that moved bytes */
    uint32_t eagain;   /* send() calls that answered would-block */
    uint32_t shorts;   /* sends that moved fewer bytes than asked */
    probe_send_t sender; /* the mode the run used */
} probe_source_result_t;

#define PROBE_WRITE_SLICE_MS 1000u

/* The largest send of the probe: two full TCP segments (2 x MSS 1440). */
#define PROBE_SEND_CHUNK 2880u

/* "fill", "block" or "one"; "?" for a value out of range. */
const char *probe_send_name(probe_send_t m);

/* "netmem: source-stats chunk=<C> mode=<fill|block|one> wakes=<W> sends=<S> eagain=<E> short=<H> bytes_per_wake=<B> wakes_per_s=<R>" */
int probe_format_source_stats(char *out, size_t n, const probe_source_result_t *r, size_t chunk);

/*
 * 0 when it ran to its end or to a stop, -ECONNREFUSED when the connect failed.
 *   fill   each writable wake sends until the socket answers would-block
 *   one    each writable wake makes one send, then waits again
 *   block  no wait: each send is a blocking one, so the kernel waits inside it; every send
 *          counts as a wake, and a stop ends the run when the kernel returns the blocked send
 */
int probe_source_run(const probe_io_t *io, uint32_t seconds, const char *chunk, size_t chunk_len,
                     probe_send_t sender, probe_source_result_t *out);
