#pragma once

/*
 * sub_file — a pure reader/writer for the Flipper Zero ".sub" SubGhz format.
 *
 * C17 + libc only: no ESP-IDF, no FreeRTOS, no fd. The caller feeds the file's
 * bytes in chunks of any size (sub_parser_feed) or all at once (sub_parse);
 * this unit parses them into metadata plus a timing-sample array, writes the
 * same back out as canonical text through a sink, and holds the small helpers
 * an app needs to list and label ".sub" files. It is host-compiled and
 * host-tested the same way libcc1101's transport-agnostic core is, with the
 * same -Werror gate.
 *
 * The format handled is the documented one: Filetype, Version, Frequency,
 * Preset, optional Custom_preset_module / Custom_preset_data, Protocol, then
 * either RAW_Data lines (signed microsecond runs, positive = carrier on) or
 * Bit / Key / TE of a Key file. Lines are read one character at a time, so a
 * file of any size parses with a working buffer of a few hundred bytes; the
 * sample count is bounded by the caller's array alone.
 *
 * The one dependency it carries is the CC1101 frequency-band check
 * (cc1101_freq_word, <duneos/cc1101.h>): a ".sub" naming a frequency the chip
 * cannot reach is rejected here, from the same band table the radio uses, so
 * there is one definition of "in band".
 *
 * Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/cc1101.h"

/* The modulation presets this unit understands. SUB_PRESET_COUNT is the number
 * of named presets (the cc1101_rx_preset_t order); SUB_PRESET_CUSTOM is a file
 * that carries its own CC1101 register pairs. Any other Preset name parses to
 * -ENOTSUP. */
typedef enum {
    SUB_PRESET_OOK_270 = 0,   /* FuriHalSubGhzPresetOok270Async  */
    SUB_PRESET_OOK_650,       /* FuriHalSubGhzPresetOok650Async  */
    SUB_PRESET_2FSK_238,      /* FuriHalSubGhzPreset2FSKDev238Async */
    SUB_PRESET_2FSK_476,      /* FuriHalSubGhzPreset2FSKDev476Async */
    SUB_PRESET_COUNT,
    SUB_PRESET_CUSTOM,        /* FuriHalSubGhzPresetCustom */
} sub_preset_t;

#define SUB_PRESET_NAME_MAX 40
#define SUB_PROTOCOL_MAX    24
#define SUB_KEY_MAX         40
#define SUB_KEY_BYTES       8
#define SUB_MODULE_MAX      16

/* Custom_preset_data: register address/value pairs up to and including a 00 00
 * terminator, then 8 PATABLE bytes. 47 pairs (registers 0x00-0x2E) is the most
 * a chip has. */
#define SUB_CUSTOM_MAX      104

/* Flipper writes at most this many values on one RAW_Data line. */
#define SUB_RAW_LINE_VALUES 512

typedef struct {
    uint32_t     frequency_hz;
    sub_preset_t preset;
    char         preset_name[SUB_PRESET_NAME_MAX];  /* original Preset string */
    char         protocol[SUB_PROTOCOL_MAX];        /* "RAW", "Princeton", … */
    bool         is_raw;        /* RAW file (true) vs Key file (false) */
    bool         replayable;    /* a RAW file this spec can key out */
    bool         rolling_code;  /* set by the app: sub_is_rolling_code() found a
                                 * KeeLoq-shaped frame; the file does not carry it */
    uint32_t     bit;           /* Key file "Bit:" count, 0 otherwise */
    char         key[SUB_KEY_MAX];  /* Key file "Key:" verbatim, else "" */
    uint8_t      key_bytes[SUB_KEY_BYTES];  /* the same, as bytes */
    uint8_t      key_len;       /* bytes of key_bytes in use */
    uint32_t     te;            /* Key file "TE:" in microseconds, 0 if absent */
    char         custom_module[SUB_MODULE_MAX];  /* "CC1101" */
    uint8_t      custom_data[SUB_CUSTOM_MAX];
    uint8_t      custom_len;    /* bytes of custom_data in use */
} sub_meta_t;

/* Longest value of any field but RAW_Data and the Custom data: a line of
 * Custom_preset_data is 3 characters per byte. */
#define SUB_VALUE_MAX 320

/* Incremental parser state. Zero it with sub_parser_init(). Its size is a few
 * hundred bytes; keep one on the stack of the caller. */
typedef struct {
    sub_meta_t *meta;
    int32_t    *samples;
    size_t      max_samples;
    size_t      ns;

    int         line;         /* 0 name, 1 value, 2 skipped */
    int         field;
    char        name[24];
    size_t      name_len;
    char        value[SUB_VALUE_MAX];
    size_t      value_len;
    bool        value_trunc;

    bool        in_token;
    bool        token_neg;
    bool        token_bad;
    unsigned    token_digits;
    int64_t     token_acc;

    int         filetype;
    bool        have_freq, have_preset, preset_unknown, have_custom_data;
    bool        bad_token, overflow, bad_custom;
} sub_parser_t;

/* `meta` is zeroed and filled as the text arrives. `samples` may be NULL, but
 * then a RAW file reports -E2BIG at the end. */
void sub_parser_init(sub_parser_t *p, sub_meta_t *meta, int32_t *samples,
                     size_t max_samples);

/* Consumes `len` bytes. Never fails; problems are reported by finish. */
void sub_parser_feed(sub_parser_t *p, const char *buf, size_t len);

/* Closes the last line and judges the whole file. Returns 0 and the RAW sample
 * count through *n_samples (optional), or -errno:
 *   -EINVAL   missing/unknown Filetype, frequency missing or out of the
 *             CC1101 bands, a RAW_Data token that is not a non-zero signed
 *             integer, a RAW file with no samples, a Custom preset whose
 *             data is malformed or names a register above 0x2E;
 *   -ENOTSUP  unknown Preset, or a Custom module that is not CC1101;
 *   -E2BIG    more RAW samples than max_samples. */
int sub_parser_finish(sub_parser_t *p, size_t *n_samples);

/* sub_parser over one buffer. A Key file yields metadata with n_samples 0 and
 * meta->replayable false. */
int sub_parse(const char *text, size_t len, sub_meta_t *meta,
              int32_t *samples, size_t max_samples, size_t *n_samples);

/* Receives serialised text in pieces; returns 0 or -errno, which stops the
 * serialisation and is returned. */
typedef int (*sub_sink_t)(void *ctx, const char *buf, size_t len);

/* Serialise to canonical ".sub" text through `sink`: LF line endings, Flipper's
 * field order, at most SUB_RAW_LINE_VALUES values per RAW_Data line. A RAW file
 * (meta->is_raw) writes `n` samples; a Key file writes Bit / Key / TE. Re-parsing
 * the result reproduces the parsed structure. -EINVAL on a bad argument. */
int sub_serialize_to(const sub_meta_t *meta, const int32_t *samples, size_t n,
                     sub_sink_t sink, void *ctx);

/* The same into a buffer, NUL terminated. *written (optional) gets the length
 * excluding the NUL. -ENOSPC when cap is too small. */
int sub_serialize(const sub_meta_t *meta, const int32_t *samples, size_t n,
                  char *out, size_t cap, size_t *written);

/* Split a Custom preset's data into register pairs and the 8 PATABLE bytes.
 * *n_regs gets the number of pairs written to regs[0..max). -EINVAL when the
 * data has no 00 00 terminator, lacks the 8 PATABLE bytes, or names a register
 * above CC1101_LAST_CONFIG_REG; -E2BIG when regs is too small. */
int sub_custom_decode(const sub_meta_t *meta, cc1101_reg_t *regs, size_t max,
                      size_t *n_regs, uint8_t patable[CC1101_PATABLE_MAX]);

/* The canonical Flipper Preset string for a preset. */
const char *sub_preset_canonical(sub_preset_t preset);

/* A short display label ("OOK650", "2FSK238", "Custom") for a preset. */
const char *sub_preset_short(sub_preset_t preset);

/* Map a Preset string to its enum. Returns 0, or -ENOTSUP when unknown. */
int sub_preset_from_name(const char *name, sub_preset_t *out);

/* The CC1101 modulation a named preset transmits with (OOK for Custom, whose
 * modulation is in its registers). */
cc1101_mod_t sub_preset_mod(sub_preset_t preset);

/* The CC1101 receive configuration that captures a named preset;
 * CC1101_RX_PRESET_COUNT for Custom. */
cc1101_rx_preset_t sub_preset_rx(sub_preset_t preset);

/* True when `name` ends in ".sub" (case-insensitive) — the app's file filter. */
bool sub_is_sub_filename(const char *name);

/* Format "<MHz>.<kHz> MHz  <preset>  <protocol>" into out[0..cap) for the
 * selection line. Returns 0 or -EINVAL. */
int sub_format_meta(const sub_meta_t *meta, char *out, size_t cap);
