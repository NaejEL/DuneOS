#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdbool.h>
#include <errno.h>
#include <time.h>

#include "duneos/socket.h"
#include "duneos/bin_args.h"

#include "ping_match.h"

#define PING_DATA_LEN     56
#define PING_TIMEOUT_S    1
#define ICMP_ECHO_REQUEST 8
#define ICMP_ECHO_REPLY   0
#define PING_ID           0xD0E5   /* "DuneOS" */

struct icmp_pkt {
    uint8_t  type;
    uint8_t  code;
    uint16_t checksum;
    uint16_t id;
    uint16_t seq;
    uint8_t  data[PING_DATA_LEN];
};

static void outfd(int fd, const char *fmt, va_list ap)
{
    char buf[256];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    write(fd, buf, strlen(buf));
}

static void out(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    outfd(STDOUT_FILENO, fmt, ap);
    va_end(ap);
}

static void err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    outfd(STDERR_FILENO, fmt, ap);
    va_end(ap);
}

static uint16_t icmp_cksum(const void *data, size_t len)
{
    const uint16_t *p = data;
    uint32_t sum = 0;
    while (len > 1) { sum += *p++; len -= 2; }
    if (len) sum += *(const uint8_t *)p;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}

static int64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

void app_main(void)
{
    /* Stack, not static: read() (inside duneos_bin_args) validates the buffer
     * against the app's bounds, and a captured bin's static BSS falls outside
     * them → EFAULT → argc 0 → bogus "usage". (CLAUDE.md hard-won lesson.) */
    char argbuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[5], *cwd;
    int argc = duneos_bin_args(argbuf, sizeof(argbuf), &cwd, argv, 5);
    (void)cwd;

    int first = 1;
    int verbose = 0;
    if (argc > first && strcmp(argv[first], "-v") == 0) {
        verbose = 1;
        first++;
    }
    if (argc > first && argv[first][0] == '-' && argv[first][1]) {
        duneos_bin_badopt("ping", argv[first][1], "usage: ping [-v] <host> [count]");
        duneos_exit(1);
    }
    if (argc <= first) {
        err("usage: ping [-v] <host> [count]\r\n");
        duneos_exit(1);
    }

    const char *host  = argv[first];
    int         count = (argc > first + 1) ? atoi(argv[first + 1]) : 4;
    if (count < 1) count = 4;

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_RAW;

    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        err("ping: cannot resolve %s\r\n", host);
        duneos_exit(1);
    }

    char ipstr[INET_ADDRSTRLEN] = {0};
    struct sockaddr_in *dst = (struct sockaddr_in *)res->ai_addr;
    inet_ntop(AF_INET, &dst->sin_addr, ipstr, sizeof(ipstr));
    out("PING %s (%s): %d data bytes\r\n", host, ipstr, PING_DATA_LEN);

    int fd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (fd < 0) {
        err("ping: socket() failed (errno=%d)\r\n", errno);
        freeaddrinfo(res);
        duneos_exit(1);
    }

    int sent = 0, received = 0;
    uint8_t rxbuf[128];

    for (int seq = 0; seq < count; seq++) {
        struct icmp_pkt pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.type     = ICMP_ECHO_REQUEST;
        pkt.id       = htons(PING_ID);
        pkt.seq      = htons((uint16_t)seq);
        memset(pkt.data, 0x42, PING_DATA_LEN);
        pkt.checksum = icmp_cksum(&pkt, sizeof(pkt));

        const int64_t t0 = now_us();
        if (sendto(fd, &pkt, sizeof(pkt), 0, res->ai_addr, res->ai_addrlen) < 0) {
            err("ping: sendto failed (errno=%d)\r\n", errno);
            break;
        }
        sent++;

        /* Read until our reply or the deadline: any other ICMP datagram the
         * host got in the meantime is not an answer, and not a timeout either. */
        const int64_t deadline = t0 + (int64_t)PING_TIMEOUT_S * 1000000LL;
        bool got = false, failed = false;
        int interrupted = 0;
        while (!got) {
            const int64_t left = deadline - now_us();
            if (left <= 0) break;

            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(fd, &rfds);
            struct timeval tv = { .tv_sec  = (time_t)(left / 1000000LL),
                                  .tv_usec = (suseconds_t)(left % 1000000LL) };
            int sel = select(fd + 1, &rfds, NULL, NULL, &tv);
            if (sel < 0) {
                if (errno == EINTR) {
                    interrupted++;
                    continue;
                }
                err("ping: select failed (errno=%d)\r\n", errno);
                failed = true;
                break;
            }
            if (sel == 0) continue;

            struct sockaddr_in from;
            socklen_t fromlen = sizeof(from);
            ssize_t n = recvfrom(fd, rxbuf, sizeof(rxbuf), 0,
                                 (struct sockaddr *)&from, &fromlen);
            const int64_t t1 = now_us();
            if (n < 0) {
                if (errno == EAGAIN || errno == EINTR) continue;
                err("ping: recvfrom failed (errno=%d)\r\n", errno);
                failed = true;
                break;
            }

            ping_info_t info;
            ping_kind_t kind = ping_classify(rxbuf, (size_t)n, PING_ID, (uint16_t)seq, &info);
            if (kind != PING_REPLY) {
                if (verbose) {
                    if (kind == PING_MALFORMED)
                        out("ignored: %d bytes, not an ICMP datagram\r\n", (int)n);
                    else
                        out("ignored: icmp type=%d code=%d id=%d seq=%d\r\n",
                            info.type, info.code, info.id, info.seq);
                }
                continue;
            }

            got = true;
            received++;
            int64_t rtt_us = t1 - t0;
            char from_ip[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &from.sin_addr, from_ip, sizeof(from_ip));
            out("%d bytes from %s: icmp_seq=%d ttl=%d time=%d.%d ms\r\n",
                (int)(n - info.iphlen), from_ip, seq, info.ttl,
                (int)(rtt_us / 1000), (int)(rtt_us % 1000) / 100);
        }
        if (verbose && interrupted)
            out("select interrupted %d times in icmp_seq %d (%d ms)\r\n", interrupted, seq,
                (int)((now_us() - t0) / 1000));
        if (failed) break;
        if (!got) out("Request timeout for icmp_seq %d\r\n", seq);

        if (seq < count - 1) {
            const int64_t rest = deadline - now_us();
            if (got && rest > 0) {
                const struct timespec nap = { .tv_sec  = (time_t)(rest / 1000000LL),
                                              .tv_nsec = (long)(rest % 1000000LL) * 1000L };
                nanosleep(&nap, NULL);
            }
        }
    }

    out("\n--- %s ping statistics ---\r\n", host);
    out("%d packets transmitted, %d received, %d%% packet loss\r\n",
        sent, received,
        sent > 0 ? (sent - received) * 100 / sent : 0);

    close(fd);
    freeaddrinfo(res);
    if (received == 0) duneos_exit(1);
}
