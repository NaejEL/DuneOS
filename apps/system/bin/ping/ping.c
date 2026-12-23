#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdbool.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>

#include "duneos/socket.h"
#include "duneos/bin_args.h"

extern int usleep(unsigned int useconds);

#include "ping_fmt.h"
#include "ping_match.h"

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

static void say(int fd, const char *line)
{
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
}

static void err(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    say(STDERR_FILENO, buf);
}

static int ctrl_c(void)
{
    char c;
    return read(STDIN_FILENO, &c, 1) > 0 && c == '\x03';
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
     * them. (CLAUDE.md hard-won lesson.) */
    char argbuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8], *cwd;
    int argc = duneos_bin_args(argbuf, sizeof(argbuf), &cwd, argv, 8);
    (void)cwd;

    ping_args_t a;
    const char *bad_arg;
    int bad = ping_parse(argc, argv, &a, &bad_arg);
    if (bad == '-' && !bad_arg) {
        err("%s", PING_USAGE);
        duneos_exit(PING_EXIT_USAGE);
    }
    if (bad == '-') {
        err("ping: unexpected operand '%s'", bad_arg);
        err("%s", PING_USAGE);
        duneos_exit(PING_EXIT_USAGE);
    }
    if (bad && bad_arg) {
        err("ping: invalid argument '%s' for -%c", bad_arg, bad);
        err("%s", PING_USAGE);
        duneos_exit(PING_EXIT_USAGE);
    }
    if (bad) {
        duneos_bin_badopt("ping", (char)bad, PING_USAGE);
        duneos_exit(PING_EXIT_USAGE);
    }

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_RAW;

    if (getaddrinfo(a.host, NULL, &hints, &res) != 0 || !res) {
        err("ping: bad address '%s'", a.host);
        duneos_exit(PING_EXIT_FAIL);
    }

    char ipstr[INET_ADDRSTRLEN] = {0};
    struct sockaddr_in *dst = (struct sockaddr_in *)res->ai_addr;
    inet_ntop(AF_INET, &dst->sin_addr, ipstr, sizeof(ipstr));
    char line[160];
    ping_fmt_header(a.host, ipstr, line, sizeof line);
    say(STDOUT_FILENO, line);

    int fd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (fd < 0) {
        err("ping: socket() failed (errno=%d)", errno);
        freeaddrinfo(res);
        duneos_exit(PING_EXIT_FAIL);
    }

    int stdin_flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    fcntl(STDIN_FILENO, F_SETFL, stdin_flags | O_NONBLOCK);

    ping_stats_t stats = { 0 };
    uint8_t rxbuf[128];
    int stopped = 0;

    for (int seq = 0; !stopped && (a.count == 0 || seq < a.count); seq++) {
        struct icmp_pkt pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.type     = ICMP_ECHO_REQUEST;
        pkt.id       = htons(PING_ID);
        pkt.seq      = htons((uint16_t)seq);
        memset(pkt.data, 0x42, PING_DATA_LEN);
        pkt.checksum = icmp_cksum(&pkt, sizeof(pkt));

        const int64_t t0 = now_us();
        if (sendto(fd, &pkt, sizeof(pkt), 0, res->ai_addr, res->ai_addrlen) < 0) {
            err("ping: sendto failed (errno=%d)", errno);
            break;
        }
        stats.sent++;

        /* Read until our reply or the deadline: any other ICMP datagram the
         * host got in the meantime is not an answer, and not a timeout either. */
        const int64_t deadline = t0 + (int64_t)a.wait_s * 1000000LL;
        bool got = false, failed = false;
        while (!got) {
            if (ctrl_c()) { stopped = 1; break; }
            const int64_t left = deadline - now_us();
            if (left <= 0) break;

            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(fd, &rfds);
            int64_t slice = left < 200000 ? left : 200000;
            struct timeval tv = { .tv_sec  = (time_t)(slice / 1000000LL),
                                  .tv_usec = (suseconds_t)(slice % 1000000LL) };
            int sel = select(fd + 1, &rfds, NULL, NULL, &tv);
            if (sel < 0) {
                if (errno == EINTR) continue;
                err("ping: select failed (errno=%d)", errno);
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
                err("ping: recvfrom failed (errno=%d)", errno);
                failed = true;
                break;
            }

            ping_info_t info;
            ping_kind_t kind = ping_classify(rxbuf, (size_t)n, PING_ID, (uint16_t)seq, &info);
            if (kind != PING_REPLY) {
                if (a.verbose) {
                    if (kind == PING_MALFORMED)
                        err("ping: ignored %d bytes, not an ICMP datagram", (int)n);
                    else
                        err("ping: ignored icmp type=%d code=%d id=%d seq=%d",
                            info.type, info.code, info.id, info.seq);
                }
                continue;
            }

            got = true;
            ping_stats_add(&stats, t1 - t0);
            if (!a.quiet) {
                char from_ip[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &from.sin_addr, from_ip, sizeof(from_ip));
                ping_fmt_reply((int)(n - info.iphlen), from_ip, seq, info.ttl, t1 - t0,
                               line, sizeof line);
                say(STDOUT_FILENO, line);
            }
        }
        if (failed || stopped) break;

        if (a.count == 0 || seq < a.count - 1) {
            while (!stopped) {
                const int64_t rest = deadline - now_us();
                if (rest <= 0) break;
                if (ctrl_c()) { stopped = 1; break; }
                usleep((unsigned)(rest < 100000 ? rest : 100000));
            }
        }
    }
    fcntl(STDIN_FILENO, F_SETFL, stdin_flags);

    char head[96];
    snprintf(head, sizeof head, "--- %s ping statistics ---", a.host);
    say(STDOUT_FILENO, head);
    char lines[2][128];
    int n = ping_fmt_stats(&stats, lines);
    for (int i = 0; i < n; i++) say(STDOUT_FILENO, lines[i]);

    close(fd);
    freeaddrinfo(res);
    if (stats.received == 0) duneos_exit(PING_EXIT_FAIL);
}
