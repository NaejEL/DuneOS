/*
 * Network RAM probe. Each step prints one parsable `netmem:` line with the internal
 * free, largest block and low-water mark, and their change against the start of the
 * run. The probe's own buffers come from its heap pool, so they stay out of the
 * kernel's figures. Usage:
 *   run test_netmem sockets <udp|tcp> <n>
 *   run test_netmem sink [port] [seconds]
 *   run test_netmem source <ipv4> <port> <seconds> [chunk [fill|block|one]]
 *   run test_netmem conns <ipv4> <port> <n> [seconds]
 *   run test_netmem get <ipv4> <port> <path>
 *   run test_netmem logs <count> <interval_ms>   (no network: error records to /dev/kmsg, which the
 *     console shows as log lines from this task, for the console burst test)
 * `--peer <ipv4>` before the mode waits for an address of the board's own interface, for a
 * peer that is a stand-alone access point (no default route).
 */

#define _DUNEOS_SOCKET_NEED_SELECT
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <ifaddrs.h>
#include <duneos/bin_args.h>
#include "duneos/meminfo.h"
#include "duneos/socket.h"
#include "duneos/wifi.h"
#include "probe_core.h"

extern void duneos_exit(int code);
extern int  usleep(unsigned int usec);

#define CHUNK 1024

static probe_mem_t g_base;

static void say(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(STDOUT_FILENO, buf, (size_t)n);
}

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static void sample(probe_mem_t *m)
{
    duneos_meminfo_t mi;
    memset(m, 0, sizeof(*m));
    if (duneos_meminfo(&mi) != 0) return;
    m->free      = mi.internal_free;
    m->largest   = mi.internal_largest;
    m->low_water = mi.internal_min_free;
}

static void report(const char *label)
{
    probe_mem_t now;
    char line[160];
    sample(&now);
    int n = probe_format_mem(line, sizeof(line), label, &g_base, &now);
    if (n > 0) write(STDOUT_FILENO, line, (size_t)n);
}

static void pause_ms(uint32_t ms)
{
    usleep(ms * 1000u);
}

static void run_sockets(const probe_args_t *a)
{
    int fds[PROBE_MAX_SOCKETS];
    int opened = 0;
    for (int i = 0; i < a->count; i++) {
        int fd = socket(AF_INET, a->tcp ? SOCK_STREAM : SOCK_DGRAM, 0);
        if (fd < 0) {
            say("netmem: socket %d failed\r\n", i + 1);
            break;
        }
        fds[opened++] = fd;
        char label[32];
        snprintf(label, sizeof(label), "%s-open-%d", a->tcp ? "tcp" : "udp", opened);
        report(label);
    }
    for (int i = 0; i < opened; i++) close(fds[i]);
    pause_ms(500);
    report("closed");
}

static int make_addr(struct sockaddr_in *sa, const char *host, int port)
{
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_port = htons((uint16_t)port);
    if (!host) {
        sa->sin_addr.s_addr = htonl(INADDR_ANY);
        return 0;
    }
    return inet_pton(AF_INET, host, &sa->sin_addr) == 1 ? 0 : -1;
}

static int connect_to(const probe_args_t *a)
{
    struct sockaddr_in sa;
    if (make_addr(&sa, a->host, a->port) != 0) return -1;
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void run_conns(const probe_args_t *a)
{
    int fds[PROBE_MAX_CONNS];
    int opened = 0;
    for (int i = 0; i < a->count; i++) {
        int fd = connect_to(a);
        if (fd < 0) {
            say("netmem: connect %d failed\r\n", i + 1);
            break;
        }
        fds[opened++] = fd;
        char label[24];
        snprintf(label, sizeof(label), "conn-%d", opened);
        report(label);
    }
    pause_ms((uint32_t)a->seconds * 1000u);
    report("conns-held");
    for (int i = 0; i < opened; i++) close(fds[i]);
    pause_ms(500);
    report("closed");
}

static volatile int g_stop;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

typedef struct {
    const probe_args_t *args;
} source_ctx_t;

static int src_open(void *ctx)
{
    return connect_to(((source_ctx_t *)ctx)->args);
}

static int src_wait_writable(void *ctx, int fd, uint32_t ms)
{
    (void)ctx;
    fd_set wr;
    FD_ZERO(&wr);
    FD_SET(fd, &wr);
    struct timeval tv = { .tv_sec = (time_t)(ms / 1000u), .tv_usec = (long)(ms % 1000u) * 1000 };
    int r = select(fd + 1, NULL, &wr, NULL, &tv);
    return r < 0 ? -1 : (r > 0 ? 1 : 0);
}

static long src_send(void *ctx, int fd, const void *buf, size_t n, int block)
{
    (void)ctx;
    ssize_t w = send(fd, buf, n, block ? 0 : MSG_DONTWAIT);
    if (w < 0 && errno == EAGAIN) return 0;
    return (long)w;
}

static void src_close(void *ctx, int fd)
{
    (void)ctx;
    report("source-peak");
    close(fd);
}

static uint32_t src_now(void *ctx) { (void)ctx; return now_ms(); }
static int src_stopped(void *ctx) { (void)ctx; return g_stop; }
static void src_connected(void *ctx) { (void)ctx; report("connected-idle"); }

static void run_source(const probe_args_t *a, char *buf)
{
    memset(buf, 'x', PROBE_SEND_CHUNK);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    source_ctx_t sc = { a };
    const probe_io_t io = { src_open, src_wait_writable, src_send, src_close, src_now,
                            src_stopped, src_connected, &sc };
    probe_source_result_t r;
    if (probe_source_run(&io, (uint32_t)a->seconds, buf, (size_t)a->chunk, a->sender, &r) != 0) {
        say("netmem: connect failed\r\n");
        return;
    }
    char line[160];
    int n = probe_format_rate(line, sizeof(line), "source", r.total, r.ms);
    if (n > 0) write(STDOUT_FILENO, line, (size_t)n);
    n = probe_format_source_stats(line, sizeof(line), &r, (size_t)a->chunk);
    if (n > 0) write(STDOUT_FILENO, line, (size_t)n);
    pause_ms(500);
    report("closed");
}

static void run_sink(const probe_args_t *a, char *buf)
{
    struct sockaddr_in sa;
    make_addr(&sa, NULL, a->port);
    int ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls < 0) {
        say("netmem: socket failed\r\n");
        return;
    }
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(ls, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(ls, PROBE_MAX_CONNS) != 0) {
        say("netmem: bind/listen on :%d failed\r\n", a->port);
        close(ls);
        return;
    }
    say("netmem: sink listening on :%d\r\n", a->port);

    int clients[PROBE_MAX_CONNS];
    uint64_t bytes = 0;
    int nclients = 0;
    uint32_t start = now_ms();
    uint32_t first = 0;
    for (;;) {
        if (a->seconds && now_ms() - start > (uint32_t)a->seconds * 1000u) break;
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(ls, &rd);
        int maxfd = ls;
        for (int i = 0; i < nclients; i++) {
            FD_SET(clients[i], &rd);
            if (clients[i] > maxfd) maxfd = clients[i];
        }
        struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
        int r = select(maxfd + 1, &rd, NULL, NULL, &tv);
        if (r < 0) {
            say("netmem: select failed\r\n");
            break;
        }
        if (r == 0) continue;
        if (FD_ISSET(ls, &rd)) {
            int c = accept(ls, NULL, NULL);
            if (c >= 0 && nclients < PROBE_MAX_CONNS) {
                clients[nclients++] = c;
                if (!first) first = now_ms();
            } else if (c >= 0) {
                close(c);
            }
        }
        for (int i = 0; i < nclients; i++) {
            if (!FD_ISSET(clients[i], &rd)) continue;
            ssize_t n = read(clients[i], buf, CHUNK);
            if (n > 0) {
                bytes += (uint64_t)n;
            } else {
                close(clients[i]);
                clients[i] = clients[--nclients];
                i--;
                if (nclients == 0 && bytes) goto done;
            }
        }
    }
done:;
    uint32_t ms = first ? now_ms() - first : 0;
    char line[96];
    int n = probe_format_rate(line, sizeof(line), "sink", bytes, ms);
    if (n > 0) write(STDOUT_FILENO, line, (size_t)n);
    report("sink-done");
    for (int i = 0; i < nclients; i++) close(clients[i]);
    close(ls);
}

static void run_get(const probe_args_t *a, char *buf)
{
    char req[128];
    int rl = probe_format_get(req, sizeof(req), a->host, a->path);
    if (rl < 0) {
        say("netmem: request too long\r\n");
        return;
    }
    int fd = connect_to(a);
    if (fd < 0) {
        say("netmem: connect failed\r\n");
        return;
    }
    probe_http_t h;
    probe_http_init(&h);
    uint32_t start = now_ms();
    if (write(fd, req, (size_t)rl) == rl) {
        for (;;) {
            fd_set rd;
            FD_ZERO(&rd);
            FD_SET(fd, &rd);
            struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };
            int ready = select(fd + 1, &rd, NULL, NULL, &tv);
            if (ready < 0) break;
            if (ready == 0) break;
            ssize_t n = read(fd, buf, CHUNK);
            if (n <= 0) break;
            probe_http_feed(&h, buf, (size_t)n);
        }
    }
    char line[160];
    int n = probe_format_get_result(line, sizeof(line), &h, now_ms() - start);
    if (n > 0) write(STDOUT_FILENO, line, (size_t)n);
    report("get-done");
    close(fd);
}

static void run_logs(const probe_args_t *a)
{
    int fd = open("/dev/kmsg", O_WRONLY);
    if (fd < 0) {
        say("netmem: cannot open /dev/kmsg\r\n");
        return;
    }
    for (int i = 1; i <= a->count && !g_stop; i++) {
        char rec[32];
        int n = snprintf(rec, sizeof(rec), "<3>burstlog %d", i);
        if (n > 0) write(fd, rec, (size_t)n);
        pause_ms((uint32_t)a->interval_ms);
    }
    close(fd);
}

static int interface_has_address(void)
{
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return 0;
    int ready = 0;
    for (const struct ifaddrs *ifa = list; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        const struct sockaddr_in *in = (const struct sockaddr_in *)ifa->ifa_addr;
        if (probe_iface_ready(ifa->ifa_name, in->sin_addr.s_addr)) ready = 1;
    }
    freeifaddrs(list);
    return ready;
}

static int wait_for_network(const probe_args_t *a)
{
    if (!a->peer[0]) return duneos_netif_wait_ip(15000);
    for (int i = 0; i < 30; i++) {
        if (interface_has_address()) return 0;
        pause_ms(500);
    }
    return -1;
}

static void usage(void)
{
    say("usage: test_netmem [--peer <ip>] sockets <udp|tcp> <n> | sink [port] [s] | "
        "source <ip> <port> <s> [chunk [fill|block|one]] | conns <ip> <port> <n> [s] | get <ip> <port> <path> | logs <n> <ms>\r\n");
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[10];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, 10);
    (void)cwd;

    probe_args_t a;
    if (argc == 0 || probe_parse(argc, argv, &a) != 0) {
        usage();
        duneos_exit(1);
        return;
    }

    if (a.mode == PROBE_LOGS) {
        signal(SIGTERM, on_signal);
        signal(SIGINT, on_signal);
        run_logs(&a);
        duneos_exit(0);
        return;
    }

    if (wait_for_network(&a) != 0) {
        say("netmem: no network after 15 s\r\n");
        duneos_exit(1);
        return;
    }

    char *buf = malloc(PROBE_SEND_CHUNK);
    if (!buf) {
        say("netmem: out of pool memory\r\n");
        duneos_exit(1);
        return;
    }

    sample(&g_base);
    report("start");
    switch (a.mode) {
    case PROBE_SOCKETS: run_sockets(&a); break;
    case PROBE_SINK:    run_sink(&a, buf); break;
    case PROBE_SOURCE:  run_source(&a, buf); break;
    case PROBE_CONNS:   run_conns(&a); break;
    case PROBE_GET:     run_get(&a, buf); break;
    case PROBE_LOGS:    break;
    }
    free(buf);
    duneos_exit(0);
}
