#pragma once
/*
 * hosted_frame.h — what travels between the host and the companion (an ESP32-C6 with Espressif's
 * esp_hosted firmware, 2.3.2 to 2.11.7: the same on the wire). A frame is a 12-byte head and its
 * payload; one read of the link brings several, end to end. A control message is an envelope round a
 * protobuf message (hosted_rpc.h), cut in frames when it is long.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HOSTED_HEAD         12u
#define HOSTED_FRAME_MAX    1536u       /* head included: one receive buffer of the companion */
#define HOSTED_PAYLOAD_MAX  (HOSTED_FRAME_MAX - HOSTED_HEAD)
#define HOSTED_CONTROL_MAX  8192u       /* a control message, its fragments joined */

typedef enum {
    HOSTED_IF_STA     = 1,      /* Ethernet frames */
    HOSTED_IF_AP      = 2,
    HOSTED_IF_CONTROL = 3,
    HOSTED_IF_HCI     = 4,
    HOSTED_IF_PRIVATE = 5,
} hosted_if_t;

#define HOSTED_MORE_FRAGMENTS 0x01u

typedef struct {
    uint8_t        ifc;         /* hosted_if_t */
    uint8_t        flags;
    uint8_t        kind;        /* the HCI packet type, or the private one */
    const uint8_t *data;
    uint16_t       len;
} hosted_frame_t;

void hosted_frame_head(uint8_t out[HOSTED_HEAD], const hosted_frame_t *f);

/* The frame at *p, which moves past it. 1; 0 at the end; -EBADMSG for anything else, and the rest of
 * the read cannot be trusted. */
int  hosted_frame_next(const uint8_t **p, size_t *left, hosted_frame_t *out);

/* ---- the envelope of a control message ---------------------------------------- */

#define HOSTED_ENVELOPE 12u

/* In front of `len` bytes of protobuf. */
void hosted_envelope(uint8_t out[HOSTED_ENVELOPE], uint16_t len);
/* The protobuf message inside, or -EBADMSG. */
int  hosted_envelope_open(const uint8_t *p, size_t n, const uint8_t **msg, size_t *msg_len);

/* ---- the private frames of the start ------------------------------------------- */

#define HOSTED_KIND_EVENT  0x33u
#define HOSTED_CHIP_C6     13u          /* Espressif's number for the chip */

#define HOSTED_CAP_WIFI    0x01u
#define HOSTED_CAP_BLE     0x0cu        /* BLE alone, over this link */
#define HOSTED_CAP_CHECKSUM 0x80u

typedef struct {
    uint8_t  chip, caps;
    uint8_t  tx_queue, rx_buffers;      /* the companion's */
    uint32_t version;                   /* 0x00MMmmpp; 0 when it does not say */
} hosted_hello_t;

int    hosted_hello_parse(const uint8_t *p, size_t n, hosted_hello_t *out);

/* Our answer: the marks, in percent of its receive buffers, at which the companion asks us to stop
 * sending WiFi frames and to go on. */
#define HOSTED_CONFIG_LEN 17u
size_t hosted_config(uint8_t out[HOSTED_CONFIG_LEN], uint8_t chip, uint8_t stop_pct, uint8_t go_pct);
