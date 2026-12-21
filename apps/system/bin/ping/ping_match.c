#include "ping_match.h"

#include <string.h>

#define ICMP_HDR_LEN     8
#define IP_MIN_HDR_LEN   20
#define ICMP_ECHO_REPLY  0

ping_kind_t ping_classify(const uint8_t *buf, size_t n, uint16_t id, uint16_t seq,
                          ping_info_t *out)
{
    ping_info_t scratch;
    if (!out) out = &scratch;
    memset(out, 0, sizeof(*out));

    if (!buf || n < IP_MIN_HDR_LEN) return PING_MALFORMED;
    if ((buf[0] >> 4) != 4) return PING_MALFORMED;
    const size_t iphlen = (size_t)(buf[0] & 0x0f) * 4;
    if (iphlen < IP_MIN_HDR_LEN || n < iphlen + ICMP_HDR_LEN) return PING_MALFORMED;

    const uint8_t *icmp = buf + iphlen;
    out->iphlen = (int)iphlen;
    out->ttl    = buf[8];
    out->type   = icmp[0];
    out->code   = icmp[1];
    out->id     = (uint16_t)((icmp[4] << 8) | icmp[5]);
    out->seq    = (uint16_t)((icmp[6] << 8) | icmp[7]);

    if (out->type == ICMP_ECHO_REPLY && out->code == 0 && out->id == id && out->seq == seq)
        return PING_REPLY;
    return PING_OTHER;
}
