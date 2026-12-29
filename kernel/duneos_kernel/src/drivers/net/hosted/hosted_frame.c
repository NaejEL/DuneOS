#include "hosted_frame.h"

#include <errno.h>
#include <string.h>

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint16_t get16(const uint8_t *p)   { return (uint16_t)(p[0] | p[1] << 8); }

/* Bytes 6 to 10, the checksum, the sequence and a flow control the SDIO firmware does not use, are 0. */
void hosted_frame_head(uint8_t out[HOSTED_HEAD], const hosted_frame_t *f)
{
    memset(out, 0, HOSTED_HEAD);
    out[0] = f->ifc;
    out[1] = f->flags;
    put16(out + 2, f->len);
    put16(out + 4, HOSTED_HEAD);
    out[11] = f->kind;
}

int hosted_frame_next(const uint8_t **p, size_t *left, hosted_frame_t *out)
{
    if (*left == 0) return 0;
    const uint8_t *h = *p;
    if (*left < HOSTED_HEAD) return -EBADMSG;
    uint16_t len = get16(h + 2);
    if (len == 0 || len > HOSTED_PAYLOAD_MAX || get16(h + 4) != HOSTED_HEAD || len > *left - HOSTED_HEAD)
        return -EBADMSG;
    *out = (hosted_frame_t){ .ifc = h[0] & 0x0f, .flags = h[1], .kind = h[11],
                             .data = h + HOSTED_HEAD, .len = len };
    *p    += HOSTED_HEAD + len;
    *left -= HOSTED_HEAD + len;
    return 1;
}

/* type 1, length, the name of the endpoint; type 2, length, the message */
#define NAME_LEN 6u

void hosted_envelope(uint8_t out[HOSTED_ENVELOPE], uint16_t len)
{
    out[0] = 1;
    put16(out + 1, NAME_LEN);
    memcpy(out + 3, "RPCRsp", NAME_LEN);
    out[9] = 2;
    put16(out + 10, len);
}

int hosted_envelope_open(const uint8_t *p, size_t n, const uint8_t **msg, size_t *msg_len)
{
    if (n < HOSTED_ENVELOPE || p[0] != 1 || get16(p + 1) != NAME_LEN || p[9] != 2) return -EBADMSG;
    if (memcmp(p + 3, "RPCRsp", NAME_LEN) && memcmp(p + 3, "RPCEvt", NAME_LEN)) return -EBADMSG;
    size_t len = get16(p + 10);
    if (len > n - HOSTED_ENVELOPE) return -EBADMSG;
    *msg     = p + HOSTED_ENVELOPE;
    *msg_len = len;
    return 0;
}

#define EVENT_START 0x22u

enum { SAYS_CAPS = 0x11, SAYS_CHIP = 0x12, SAYS_RX = 0x14, SAYS_TX = 0x15, SAYS_VERSION = 0x17 };

int hosted_hello_parse(const uint8_t *p, size_t n, hosted_hello_t *out)
{
    if (n < 2 || p[0] != EVENT_START || p[1] > n - 2) return -EBADMSG;
    *out = (hosted_hello_t){ 0 };
    const uint8_t *t = p + 2, *end = t + p[1];
    while (t < end) {
        if (end - t < 2 || t[1] > end - t - 2) return -EBADMSG;
        const uint8_t *v = t + 2;
        if (t[1] >= 1) {
            switch (t[0]) {
            case SAYS_CAPS: out->caps = v[0]; break;
            case SAYS_CHIP: out->chip = v[0]; break;
            case SAYS_RX:   out->rx_buffers = v[0]; break;
            case SAYS_TX:   out->tx_queue = v[0]; break;
            case SAYS_VERSION:
                if (t[1] >= 4) out->version = (uint32_t)(v[0] | v[1] << 8 | v[2] << 16) | (uint32_t)v[3] << 24;
                break;
            default: break;
            }
        }
        t = v + t[1];
    }
    return 0;
}

size_t hosted_config(uint8_t out[HOSTED_CONFIG_LEN], uint8_t chip, uint8_t stop_pct, uint8_t go_pct)
{
    /* our capabilities, the chip repeated, no throughput test, the two marks */
    const uint8_t msg[HOSTED_CONFIG_LEN] = { EVENT_START, HOSTED_CONFIG_LEN - 2, 0x44, 1, 0, 0x45, 1, chip,
                                             0x46, 1, 0, 0x47, 1, stop_pct, 0x48, 1, go_pct };
    memcpy(out, msg, sizeof msg);
    return sizeof msg;
}
