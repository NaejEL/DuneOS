#pragma once

/*
 * Infrared frame decoders over LIRC mode2 samples (see duneos/lirc_ioctl.h).
 *
 * Input is the samples of one frame as read from DUNEOS_IR_DEV: pulses and
 * spaces, optionally ending with the LIRC_MODE2_TIMEOUT or OVERFLOW sample
 * that closed it. A leading space is skipped; consecutive samples of the same
 * type are summed. Every mark and space is accepted within ±25 % of nominal.
 *
 * Pure C17 + libc. Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    IR_PROTO_UNKNOWN = 0,
    IR_PROTO_NEC,
    IR_PROTO_NEC_EXT,
    IR_PROTO_RC5,
    IR_PROTO_RC5X,
    IR_PROTO_SIRC12,
    IR_PROTO_SIRC15,
    IR_PROTO_SIRC20,
} ir_proto_t;

typedef struct {
    ir_proto_t proto;
    uint16_t   address;   /* 16 bits for NEC-ext, 8 for SIRC15, else 5..8     */
    uint16_t   command;   /* RC5X carries its 7th bit here: 0x40 | 6 bits     */
    uint8_t    extended;  /* SIRC20's 8 extended bits                         */
    uint8_t    bits;      /* data bits in the frame; 0 for an NEC repeat      */
    bool       repeat;    /* NEC repeat frame: no address or command          */
    bool       toggle;    /* RC5 toggle bit: flips on each new key press      */
} ir_frame_t;

/* The dispatch's distinct non-error result: no decoder recognised the frame.
 * out->proto is IR_PROTO_UNKNOWN. */
#define IR_DECODE_UNKNOWN 1

/* Each: 0 on a match, -ENOMSG when the timing is not this protocol, -EBADMSG
 * when it is but a check fails (NEC's inverted command), -EINVAL on a NULL
 * argument or an empty buffer. */
int ir_decode_nec(const uint32_t *samples, size_t n, ir_frame_t *out);
int ir_decode_rc5(const uint32_t *samples, size_t n, ir_frame_t *out);
int ir_decode_sirc(const uint32_t *samples, size_t n, ir_frame_t *out);

/* Tries every protocol: 0 when one matched, IR_DECODE_UNKNOWN when none did,
 * -EINVAL on a NULL argument or an empty buffer. */
int ir_decode(const uint32_t *samples, size_t n, ir_frame_t *out);

/* "NEC", "NEC-ext", "RC5", "RC5X", "SIRC12", "SIRC15", "SIRC20", "unknown". */
const char *ir_proto_name(ir_proto_t proto);
