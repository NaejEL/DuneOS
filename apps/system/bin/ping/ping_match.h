#pragma once

/*
 * ping's pure half: what one datagram read from the raw ICMP socket is. A raw
 * socket delivers every ICMP datagram the host receives, the IP header intact, so
 * ping must read until its own echo reply turns up and ignore the rest (Linux's
 * ping does the same). No libc and no kernel call: the host suite compiles this
 * file as shipped (tests/host/test_ping_match.c).
 */

#include <stddef.h>
#include <stdint.h>

typedef enum {
    PING_REPLY,       /* our echo reply: id and seq match */
    PING_OTHER,       /* well-formed ICMP that is not ours */
    PING_MALFORMED,   /* too short to be an IPv4 datagram with an ICMP header */
} ping_kind_t;

typedef struct {
    uint8_t  type, code;
    uint16_t id, seq;     /* host order; the ICMP header's bytes 4..7 for any type */
    uint8_t  ttl;
    int      iphlen;      /* bytes of IP header, options included */
} ping_info_t;

ping_kind_t ping_classify(const uint8_t *buf, size_t n, uint16_t id, uint16_t seq,
                          ping_info_t *out);
