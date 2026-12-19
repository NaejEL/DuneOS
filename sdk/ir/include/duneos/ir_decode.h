#pragma once

/*
 * Infrared frame decoders over LIRC mode2 samples (see duneos/lirc_ioctl.h).
 *
 * Input is the samples of one frame as read from DUNEOS_IR_DEV: pulses and
 * spaces, optionally ending with the LIRC_MODE2_TIMEOUT or OVERFLOW sample
 * that closed it. A leading space is skipped; consecutive samples of the same
 * type are summed. Every mark and space is accepted within ±25 % of nominal.
 *
 * The fourteen protocols are the ones Flipper Zero reads and writes, with its
 * names and its address and command semantics, so a frame decoded here is the
 * same `address:` and `command:` bytes a Flipper `.ir` file carries.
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
    IR_PROTO_NEC42,
    IR_PROTO_NEC42_EXT,
    IR_PROTO_SAMSUNG32,
    IR_PROTO_RC5,
    IR_PROTO_RC5X,
    IR_PROTO_RC6,
    IR_PROTO_SIRC12,
    IR_PROTO_SIRC15,
    IR_PROTO_SIRC20,
    IR_PROTO_KASEIKYO,
    IR_PROTO_RCA,
    IR_PROTO_PIONEER,
    IR_PROTO_COUNT,
} ir_proto_t;

/* Width in bits of a protocol's address and command (Flipper's
 * address_length / command_length), 0 for IR_PROTO_UNKNOWN. */
unsigned ir_proto_address_bits(ir_proto_t proto);
unsigned ir_proto_command_bits(ir_proto_t proto);

typedef struct {
    ir_proto_t proto;
    uint32_t   address;   /* Flipper's: 4 bits (RCA) up to 26 (Kaseikyo)       */
    uint32_t   command;   /* Flipper's: 6 bits (RC5) up to 16 (NECext)         */
    uint8_t    bits;      /* data bits in the frame; 0 for an NEC repeat       */
    bool       repeat;    /* NEC repeat frame: no address or command           */
    bool       toggle;    /* RC5 toggle bit: flips on each new key press       */
} ir_frame_t;

/* The dispatch's distinct non-error result: no decoder recognised the frame.
 * out->proto is IR_PROTO_UNKNOWN. */
#define IR_DECODE_UNKNOWN 1

/* Each: 0 on a match, -ENOMSG when the timing is not this protocol, -EINVAL on
 * a NULL argument or an empty buffer. ir_decode_nec covers the whole NEC
 * family (NEC, NECext, NEC42, NEC42ext: the frame's own inverted fields tell
 * them apart), ir_decode_rc5 RC5 and RC5X, ir_decode_sirc the three SIRC
 * lengths. */
int ir_decode_nec(const uint32_t *samples, size_t n, ir_frame_t *out);
int ir_decode_rc5(const uint32_t *samples, size_t n, ir_frame_t *out);
int ir_decode_sirc(const uint32_t *samples, size_t n, ir_frame_t *out);

/* Tries every protocol: 0 when one matched, IR_DECODE_UNKNOWN when none did,
 * -EINVAL on a NULL argument or an empty buffer. */
int ir_decode(const uint32_t *samples, size_t n, ir_frame_t *out);

/* Decodes with the one decoder of `proto`: 0 only when the frame is that very
 * protocol (a NEC frame is -ENOMSG for IR_PROTO_NEC_EXT), -ENOMSG otherwise,
 * -EINVAL on a NULL argument, an empty buffer or IR_PROTO_UNKNOWN. */
int ir_decode_proto(ir_proto_t proto, const uint32_t *samples, size_t n,
                    ir_frame_t *out);

/* Flipper's spelling: "NEC", "NECext", "NEC42", "NEC42ext", "Samsung32",
 * "RC5", "RC5X", "RC6", "SIRC", "SIRC15", "SIRC20", "Kaseikyo", "RCA",
 * "Pioneer"; "unknown" for IR_PROTO_UNKNOWN or an out-of-range value. */
const char *ir_proto_name(ir_proto_t proto);

/* The inverse of ir_proto_name over `len` bytes of `name` (no NUL needed).
 * The fourteen names match exactly as written; the spellings an earlier
 * reader accepted ("NEC-ext", "RC5-X", "Sony") and any other letter case of
 * those names are kept as aliases. IR_PROTO_UNKNOWN when nothing matches. */
ir_proto_t ir_proto_from_name(const char *name, size_t len);

/* What a parsed protocol is sent with: Flipper's carrier (RC5 and RC6 36 kHz,
 * SIRC and Pioneer 40 kHz, the rest 38 kHz), a 33 % duty, and the number of
 * times one press sends the frame (SIRC three, everything else once). */
uint32_t ir_proto_carrier_hz(ir_proto_t proto);
uint32_t ir_proto_duty_pct(ir_proto_t proto);
unsigned ir_proto_repeats(ir_proto_t proto);
