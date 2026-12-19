#pragma once

/*
 * sub_proto — decoders and encoders for the static-code 433 MHz protocols the
 * Sub-GHz app reads and sends: Princeton, CAME, Nice FLO, Linear, GateTX and
 * Holtek. Pure C over the signed-microsecond sample arrays a RAW capture holds
 * (positive = carrier on), host-tested like the rest of sdk/radio.
 *
 * What a frame is. Every protocol here is pulse-width coded: a bit is one
 * pulse and one space whose widths are 1:m of a base time TE (m = 3 for
 * Princeton and Linear, 2 for the others); a long pulse is a 1, a short one a
 * 0; the bits go out most significant first and the frame ends with a pulse of
 * one TE and a gap of about 31-36 TE. A remote repeats the frame. The decoder
 * finds that shape without knowing the protocol, measures TE from the whole
 * frame (so per-edge jitter averages out), picks the protocol whose nominal TE
 * and bit count fit best, and accepts a result only when the next frame
 * carries the same key: one noisy burst never reads as a remote.
 *
 * Nominal values (TE in microseconds, bit lengths, ratio) are re-entered as
 * facts from public descriptions: the PT2262 / PT2240 datasheet (Princeton,
 * Holtek HT12E's 1:2 coding) and the protocol notes of the public rtl_433 and
 * Flipper Zero documentation. No source code of either is copied. They are
 * nominal: a real remote's oscillator drifts by tens of percent, which is why
 * the measured TE is returned and written to the Key file's `TE:` field, and
 * is what the encoder uses when it is given.
 *
 * Rolling codes. A KeeLoq-shaped frame (sub_rolling) is recognised and labelled
 * "KeeLoq", nothing more: there is no decryption, no key, and the encoder
 * answers -EPERM for it.
 *
 * Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/sub_file.h"

#define SUB_PROTO_KEELOQ "KeeLoq"

/* A frame holds at most this many data bits. */
#define SUB_PROTO_MAX_BITS 32u

/* A transmission of a Key file repeats its frame this many times. */
#define SUB_PROTO_REPEATS 5u

/* The longest sample array one encode produces: frames of the largest bit
 * length, repeated, with the trailer of each. */
#define SUB_PROTO_MAX_SAMPLES (SUB_PROTO_REPEATS * (2u * SUB_PROTO_MAX_BITS + 2u))

typedef struct {
    char     name[SUB_PROTOCOL_MAX];   /* "Princeton", "KeeLoq", ... */
    uint32_t bit;                      /* data bits; 66 for KeeLoq */
    uint64_t key;                      /* 0 for KeeLoq */
    uint32_t te;                       /* measured base time, 0 for KeeLoq */
    bool     rolling;                  /* a rolling-code protocol: no key, no send */
} sub_decoded_t;

/* Looks for a frame of a known protocol in n samples. Returns 1 and fills *out,
 * or 0 when there is none. A KeeLoq-shaped capture wins over the static
 * protocols. */
int sub_proto_decode(const int32_t *samples, size_t n, sub_decoded_t *out);

/* Builds `repeats` frames of protocol `name` (case-insensitive) into out[0..cap).
 * `te` 0 uses the protocol's nominal TE for that bit length. The first sample is
 * a pulse and the last a gap. *n gets the count.
 *   -EPERM   a rolling-code protocol: never encoded
 *   -ENOTSUP unknown protocol
 *   -EINVAL  bit count the protocol does not have, key wider than `bit`, a TE
 *            outside 100-2000 us, repeats 0
 *   -ENOSPC  cap too small */
int sub_proto_encode(const char *name, uint32_t bit, uint64_t key, uint32_t te,
                     unsigned repeats, int32_t *out, size_t cap, size_t *n);

/* Add Manually: the static protocols in a fixed order. */
size_t sub_proto_count(void);
const char *sub_proto_name(size_t i);

/* The bit lengths protocol `name` has, into bits[0..max). Returns how many, or
 * -ENOTSUP / -EPERM as above. */
int sub_proto_bits(const char *name, uint8_t *bits, size_t max);

/* Nominal TE of a protocol at a bit length; 0 when the pair does not exist. */
uint32_t sub_proto_nominal_te(const char *name, uint32_t bit);

/* True when `name` is a rolling-code protocol label. */
bool sub_proto_is_rolling(const char *name);

/* A Key file's metadata from a decode: protocol, bit, key (8 bytes, big endian,
 * and its text) and TE. Frequency and preset are the caller's. */
void sub_proto_fill_meta(const sub_decoded_t *d, sub_meta_t *m);

/* The key of a parsed Key file as an integer. -EINVAL when the file has none or
 * more than 8 bytes. */
int sub_proto_meta_key(const sub_meta_t *m, uint64_t *key);
