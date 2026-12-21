#pragma once

/*
 * Flipper `.ir` files (userspace, pure C17 + libc, no allocation).
 *
 * A `.ir` file is a text list of IR signals: a `Filetype:` and `Version: 1`
 * header, then `#`-separated records. `IR signals file` is a remote, `IR
 * library file` the same record format in bulk (a universal remote's database,
 * a Flipper-IRDB device). A record has a `name:` and a `type:`:
 *
 *   type: parsed  - a protocol frame: `protocol:` plus space-separated
 *                   little-endian hex `address:` and `command:`.
 *   type: raw     - a captured waveform: `frequency:`, `duty_cycle:` and a
 *                   space-separated `data:` list of durations in microseconds,
 *                   the first a pulse.
 *
 * Three pieces, none of which needs the whole file in memory:
 *
 *   ir_reader_*   a streaming reader: one record per call, from a read
 *                 callback, in a caller-supplied buffer of any size >= 64
 *                 bytes. A raw `data:` line longer than the buffer is parsed on
 *                 the fly into the caller's durations array.
 *   ir_file_write_*  the exact Flipper serializer.
 *   ir_edit_*     append, rename and delete a button, rename and delete a
 *                 remote, each crash-safe on FAT (write a `.tmp`, sync, unlink
 *                 the original, rename) and each streaming the file through,
 *                 so every record it does not touch is byte-identical after.
 *
 * The reader is fail-soft about content (a protocol none of the encoders know
 * is kept, sendable = false; an unknown key is ignored) and strict about
 * structure (no header, a record without a name or the fields its type
 * needs: -EINVAL).
 *
 * Errors follow ADR 001: 0 or a positive result on success, -errno on failure.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/ir_decode.h"

#define IR_FILE_NAME_MAX  32
#define IR_FILE_PROTO_MAX 16

/* The longest raw waveform an app keeps and sends: the transmit bound of
 * /dev/lirc0 and of SUBGHZ-03's capture. */
#define IR_FILE_RAW_MAX   1024

/* Carrier range /dev/lirc0 accepts (lirc_ioctl.h). */
#define IR_FILE_CARRIER_MIN 20000u
#define IR_FILE_CARRIER_MAX 60000u

typedef enum {
    IR_FILE_PARSED = 0,
    IR_FILE_RAW,
} ir_file_type_t;

typedef enum {
    IR_FILE_KIND_SIGNALS = 0,   /* Filetype: IR signals file */
    IR_FILE_KIND_LIBRARY,       /* Filetype: IR library file */
} ir_file_kind_t;

typedef struct {
    char           name[IR_FILE_NAME_MAX];
    ir_file_type_t type;

    /* type: parsed. frame.address and frame.command hold the file's bytes
     * (little-endian) for any protocol, known or not; frame.proto is
     * IR_PROTO_UNKNOWN for a protocol the encoders do not produce. */
    char           protocol[IR_FILE_PROTO_MAX]; /* the name as written        */
    ir_proto_t     proto;
    ir_frame_t     frame;

    /* True when the record can be sent: a parsed record of a known protocol,
     * or a raw record whose waveform was kept whole and whose frequency lies in
     * 20-60 kHz. */
    bool           sendable;

    /* The carrier and duty it is sent at: a parsed record derives them from
     * its protocol, a raw record takes them from the file. duty_micro is the
     * file's fraction in millionths (0.330000 -> 330000), duty_pct its
     * rounding to a percentage. */
    uint32_t       carrier_hz;
    uint32_t       duty_pct;
    uint32_t       duty_micro;

    /* type: raw. `raw` points into the reader's durations array and is valid
     * until the next ir_reader_next(). raw_n of the raw_total durations in the
     * file were kept (raw_total > raw_n: the waveform did not fit). */
    const uint32_t *raw;
    size_t          raw_n;
    size_t          raw_total;
} ir_file_record_t;

/* ----- reader ----------------------------------------------------------- */

/* Fills buf[0..cap) with the next bytes of the file: the count (> 0), 0 at the
 * end, -errno on failure. */
typedef int (*ir_read_fn)(void *ctx, void *buf, size_t cap);

typedef struct {
    char name[IR_FILE_NAME_MAX];
    char protocol[IR_FILE_PROTO_MAX];
    uint32_t address, command, frequency, duty_micro;
    size_t   raw_n, raw_total;
    bool     started, has_name, has_type, is_raw;
    bool     has_proto, has_addr, has_cmd, has_freq, has_duty, has_data;
} ir_stage_t;

typedef struct {
    ir_read_fn     read;
    void          *ctx;
    char          *buf;
    size_t         cap, len, pos;
    uint32_t      *raw;
    size_t         raw_cap;
    int            err;
    bool           eof, bom_done, header_done, carry;
    ir_file_kind_t kind;
    char           carry_name[IR_FILE_NAME_MAX];
    ir_stage_t     st;
} ir_reader_t;

/* `buf` is the read buffer (cap >= 64; 512 to 2048 is plenty), `raw` the
 * array a raw record's durations are parsed into (raw_cap of them, may be 0
 * when raw records need not be kept). Returns 0, -EINVAL on a NULL argument or
 * a buffer under 64 bytes. */
int ir_reader_init(ir_reader_t *r, ir_read_fn read, void *ctx,
                   char *buf, size_t cap, uint32_t *raw, size_t raw_cap);

/* The next record: 1 with *rec filled, 0 at the end of the file, -EINVAL on a
 * structurally broken file, -errno of the read callback. The error is sticky.
 * The file's kind is known (ir_reader_kind) once the first call returned. */
int ir_reader_next(ir_reader_t *r, ir_file_record_t *rec);

ir_file_kind_t ir_reader_kind(const ir_reader_t *r);

/* ----- records ------------------------------------------------------------ */

/* name: [A-Za-z0-9_-], spaces become '_', every other byte is dropped, at most
 * cap - 1 and IR_FILE_NAME_MAX - 1 characters. Returns the length written (0:
 * nothing usable remained). */
size_t ir_file_sanitize_name(char *dst, size_t cap, const char *src);

/* A parsed record from a frame (the protocol name is Flipper's), or a raw one
 * from `n` durations (the first a pulse) kept by reference. */
void ir_file_record_parsed(ir_file_record_t *rec, const char *name,
                           const ir_frame_t *frame);
void ir_file_record_raw(ir_file_record_t *rec, const char *name,
                        const uint32_t *durations, size_t n,
                        uint32_t frequency_hz, uint32_t duty_micro);

/* ----- serializer --------------------------------------------------------- */

/* Writes n bytes: 0 on success, -errno on failure. */
typedef int (*ir_write_fn)(void *ctx, const void *buf, size_t n);

/* "Filetype: ..." and "Version: 1". */
int ir_file_write_header(ir_file_kind_t kind, ir_write_fn w, void *ctx);

/* "#" and the record's lines, exactly as Flipper writes them. -EMSGSIZE for a
 * raw record whose waveform was not kept whole. */
int ir_file_write_record(const ir_file_record_t *rec, ir_write_fn w, void *ctx);

/* ----- editing ------------------------------------------------------------ */

typedef struct {
    void *ctx;
    int (*open_read)(void *ctx, const char *path);    /* handle >= 0, -errno   */
    int (*open_write)(void *ctx, const char *path);   /* create or truncate     */
    int (*read)(void *ctx, int h, void *buf, size_t cap);
    int (*write)(void *ctx, int h, const void *buf, size_t n);  /* 0 / -errno   */
    int (*sync)(void *ctx, int h);
    int (*close)(void *ctx, int h);
    int (*unlink)(void *ctx, const char *path);
    int (*rename)(void *ctx, const char *from, const char *to);
} ir_fs_t;

#define IR_EDIT_BUF_MIN 512
#define IR_PATH_MAX     160   /* a path, and room for ".tmp" */

typedef struct {
    const ir_fs_t *fs;
    char          *buf;   /* scratch, cap >= IR_EDIT_BUF_MIN */
    size_t         cap;
} ir_editor_t;

/* Completes an interrupted edit: a remote whose `.ir` is missing while its
 * `.ir.tmp` is whole is renamed back (returns 1); a stale `.tmp` beside a
 * present file is removed (0). Call it before opening a remote. */
int ir_edit_recover(const ir_editor_t *ed, const char *path);

/* Appends a record, creating the file (an `IR signals file`) when absent. */
int ir_edit_append(const ir_editor_t *ed, const char *path,
                   const ir_file_record_t *rec);

/* Renames or deletes the first button called `name`: -ENOENT when there is
 * none. Every other byte of the file is kept. */
int ir_edit_rename_button(const ir_editor_t *ed, const char *path,
                          const char *name, const char *new_name);
int ir_edit_delete_button(const ir_editor_t *ed, const char *path,
                          const char *name);

/* -EEXIST when `to` is taken (FatFS does not overwrite). */
int ir_edit_rename_remote(const ir_editor_t *ed, const char *from, const char *to);
int ir_edit_delete_remote(const ir_editor_t *ed, const char *path);
