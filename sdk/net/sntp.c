/* SNTPv4 client — see <duneos/sntp.h>. */

#include "duneos/sntp.h"

#include <string.h>

#define NTP_TO_UNIX_ERA0  2208988800LL  /* 1900 -> 1970 */
#define NTP_TO_UNIX_ERA1  2085978496LL  /* 2036 -> 1970: 2^32 - 2208988800 */

/* Loops, not four unrolled shifts: GCC turns those into a __bswapsi2 call,
 * which the kernel does not export. */
static void put_be32(uint8_t *p, uint32_t v)
{
    for (int i = 3; i >= 0; i--) {
        p[i] = (uint8_t)v;
        v >>= 8;
    }
}

static uint32_t get_be32(const uint8_t *p)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v = (v << 8) | p[i];
    return v;
}

void sntp_build_request(uint8_t pkt[SNTP_PACKET_LEN],
                        uint32_t xmit_sec, uint32_t xmit_frac)
{
    memset(pkt, 0, SNTP_PACKET_LEN);
    pkt[0] = 0x23;
    put_be32(pkt + 40, xmit_sec);
    put_be32(pkt + 44, xmit_frac);
}

bool sntp_parse_response(const uint8_t *buf, size_t len,
                         const uint8_t request[SNTP_PACKET_LEN],
                         sntp_time_t *out)
{
    if (len < SNTP_PACKET_LEN) return false;
    if ((buf[0] & 0x07) != 4) return false;
    if ((buf[0] >> 6) == 3) return false;
    if (buf[1] == 0 || buf[1] > 15) return false;
    if (memcmp(buf + 24, request + 40, 8) != 0) return false;

    uint32_t sec  = get_be32(buf + 40);
    uint32_t frac = get_be32(buf + 44);
    if (sec == 0 && frac == 0) return false;

    int64_t unix_sec = (sec & 0x80000000u) ? (int64_t)sec - NTP_TO_UNIX_ERA0
                                           : (int64_t)sec + NTP_TO_UNIX_ERA1;
    if (unix_sec < SNTP_MIN_UNIX) return false;

    out->unix_sec = unix_sec;
    out->usec = (uint32_t)(((uint64_t)frac * 1000000u) >> 32);
    return true;
}

void sntp_time_add_us(sntp_time_t *t, int64_t us)
{
    int64_t total = (int64_t)t->usec + us;
    int64_t carry = total / 1000000;
    int64_t rem   = total % 1000000;
    if (rem < 0) { rem += 1000000; carry--; }
    t->unix_sec += carry;
    t->usec = (uint32_t)rem;
}

void sntp_sched_reset(sntp_sched_t *s)
{
    memset(s, 0, sizeof(*s));
}

void sntp_sched_note(sntp_sched_t *s, bool ok, uint32_t now_s)
{
    s->last_attempt_s = now_s;
    s->last_failed = !ok;
    if (ok) {
        s->synced = true;
        s->last_success_s = now_s;
    }
}

bool sntp_due(const sntp_sched_t *s, bool connected, uint32_t now_s)
{
    if (!connected) return false;
    if (s->last_failed && now_s - s->last_attempt_s < SNTP_RETRY_S) return false;
    if (!s->synced) return true;
    return now_s - s->last_success_s >= SNTP_RESYNC_S;
}

#ifndef SNTP_PURE_ONLY

#include <errno.h>
#include <time.h>
#include <unistd.h>

#include "duneos/socket.h"

static int64_t mono_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

int sntp_query(const char *host, int timeout_ms, sntp_time_t *out)
{
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;

    struct addrinfo *res = NULL;
    if (getaddrinfo(host, SNTP_PORT_STR, &hints, &res) != 0 || !res)
        return -EHOSTUNREACH;

    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        freeaddrinfo(res);
        return -ENOMEM;
    }

    struct timeval tv = { .tv_sec = timeout_ms / 1000,
                          .tv_usec = (timeout_ms % 1000) * 1000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    /* The monotonic clock is only a nonce here: the reply must echo it. */
    int64_t t0 = mono_us();
    uint8_t req[SNTP_PACKET_LEN];
    sntp_build_request(req, (uint32_t)(t0 / 1000000),
                       (uint32_t)((t0 % 1000000) * 4294u));

    int rc;
    if (sendto(fd, req, sizeof(req), 0, res->ai_addr, res->ai_addrlen) < 0) {
        rc = -EIO;
    } else {
        uint8_t rsp[SNTP_PACKET_LEN + 16];
        ssize_t n = recvfrom(fd, rsp, sizeof(rsp), 0, NULL, NULL);
        int64_t rtt = mono_us() - t0;
        if (n < 0)
            rc = -ETIMEDOUT;
        else if (!sntp_parse_response(rsp, (size_t)n, req, out))
            rc = -EPROTO;
        else {
            sntp_time_add_us(out, rtt / 2);
            rc = 0;
        }
    }

    close(fd);
    freeaddrinfo(res);
    return rc;
}

#endif
