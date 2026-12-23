#pragma once

/*
 * SNTPv4 (RFC 4330) client — one request, one reply, no state kept.
 *
 * The packet and schedule logic is pure and host-tested
 * (tests/host/test_sntp.c compiles sntp.c with SNTP_PURE_ONLY). sntp_query()
 * is the only part that touches the network, and only through the socket
 * exports an app holding NET already has. Setting the clock is the caller's
 * job (settimeofday, DUNEOS_PERM_TIME); see ADR 053.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SNTP_PACKET_LEN       48
#define SNTP_PORT_STR         "123"
#define SNTP_MIN_UNIX         1700000000
#define SNTP_RETRY_S          30
#define SNTP_RESYNC_S         3600
#define SNTP_TIMEOUT_MS       3000

typedef struct {
    int64_t  unix_sec;
    uint32_t usec;
} sntp_time_t;

/* Mode 3, version 4, every field zero but the transmit timestamp. */
void sntp_build_request(uint8_t pkt[SNTP_PACKET_LEN],
                        uint32_t xmit_sec, uint32_t xmit_frac);

/* True and *out filled only for a well-formed server reply to `request`. */
bool sntp_parse_response(const uint8_t *buf, size_t len,
                         const uint8_t request[SNTP_PACKET_LEN],
                         sntp_time_t *out);

void sntp_time_add_us(sntp_time_t *t, int64_t us);

typedef struct {
    bool     synced;           /* a success is on record */
    uint32_t last_success_s;
    bool     last_failed;      /* the latest attempt failed */
    uint32_t last_attempt_s;
} sntp_sched_t;

/* Forget everything: the next connected pass is due at once. */
void sntp_sched_reset(sntp_sched_t *s);
void sntp_sched_note(sntp_sched_t *s, bool ok, uint32_t now_s);
bool sntp_due(const sntp_sched_t *s, bool connected, uint32_t now_s);

#ifndef SNTP_PURE_ONLY
/* Resolve `host`, exchange one UDP packet, close the socket on every path.
 * 0 on success, -errno otherwise (-EHOSTUNREACH: name did not resolve,
 * -ETIMEDOUT: no reply within timeout_ms, -EPROTO: reply refused). */
int sntp_query(const char *host, int timeout_ms, sntp_time_t *out);
#endif
