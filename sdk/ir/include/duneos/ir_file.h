#pragma once

/*
 * Flipper `.ir` remote file parser (userspace, pure C17 + libc).
 *
 * A `.ir` file is a text list of IR signals: a `Filetype: IR signals file`
 * header, then `#`-separated records. Each record has a `name:` and a `type:`:
 *
 *   type: parsed  — a protocol frame: `protocol:` plus space-separated
 *                   little-endian hex `address:` and `command:`.
 *   type: raw     — a captured waveform: `frequency:`, `duty_cycle:` and a
 *                   space-separated `data:` list of durations in microseconds,
 *                   the first a pulse.
 *
 * The parser is fail-soft: a protocol name none of the SDK encoders know is
 * kept (sendable = false) rather than rejecting the file, and an unrecognised
 * field is ignored. Only a structurally broken buffer — a missing header, a
 * record with no name, or a record missing the fields its declared type needs
 * — returns -errno. Tolerates a UTF-8 BOM, CRLF, blank lines and a `Version:`.
 *
 * Errors follow ADR 001: a record count (>= 0) on success, -errno on failure.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/ir_decode.h"

#define IR_FILE_NAME_MAX  32
#define IR_FILE_PROTO_MAX 16

typedef enum {
    IR_FILE_PARSED = 0,
    IR_FILE_RAW,
} ir_file_type_t;

typedef struct {
    char           name[IR_FILE_NAME_MAX];
    ir_file_type_t type;

    /* type: parsed */
    char           protocol[IR_FILE_PROTO_MAX]; /* the name as written        */
    ir_proto_t     proto;      /* mapped encoder, IR_PROTO_UNKNOWN if none     */
    bool           sendable;   /* parsed and proto is known to the encoders    */
    ir_frame_t     frame;      /* ready for ir_encode() when sendable          */

    /* Suggested carrier: a parsed record derives it from the protocol, a raw
     * record takes it from the file. */
    uint32_t       carrier_hz;
    uint32_t       duty_pct;

    /* type: raw — the `data:` list is left as a slice of the source buffer and
     * decoded on demand by ir_file_raw_decode(), so the record list stays
     * small whatever a captured waveform's length (LEG-37). */
    const char    *data;
    size_t         data_len;
} ir_file_record_t;

/* Parses `text` (`len` bytes, need not be NUL-terminated) into up to `max`
 * records. Returns the number parsed (may be 0), -EINVAL on a NULL argument or
 * a malformed buffer, -E2BIG when more than `max` records are present. The
 * records' `data` pointers alias `text`, which must outlive them. */
int ir_file_parse(const char *text, size_t len,
                  ir_file_record_t *recs, size_t max);

/* Decodes a raw record's `data:` list into `out` as durations in microseconds
 * (alternating, the first a pulse). Returns the count, -EINVAL on a non-raw
 * record or a bad number, -E2BIG when the list exceeds `cap`. */
int ir_file_raw_decode(const ir_file_record_t *rec, uint32_t *out, size_t cap);
