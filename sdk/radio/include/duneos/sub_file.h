#pragma once

/*
 * sub_file — a pure reader/writer for the Flipper Zero ".sub" SubGhz format.
 *
 * C17 + libc only: no ESP-IDF, no FreeRTOS, no fd. The caller reads the file
 * into memory and hands the bytes here; this unit parses them into metadata
 * plus a timing-sample array, serialises the same back to canonical text, and
 * holds the small helpers an app needs to list and label ".sub" files. It is
 * host-compiled and host-tested the same way libcc1101's transport-agnostic
 * core is, with the same -Werror gate.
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

/* The modulation presets this unit understands. A ".sub" naming any other
 * Preset (e.g. the Flipper "Custom" register-dump preset) parses to -ENOTSUP:
 * replaying it would need a register set this unit does not carry. */
typedef enum {
    SUB_PRESET_OOK_270 = 0,   /* FuriHalSubGhzPresetOok270Async  */
    SUB_PRESET_OOK_650,       /* FuriHalSubGhzPresetOok650Async  */
    SUB_PRESET_2FSK_238,      /* FuriHalSubGhzPreset2FSKDev238Async */
    SUB_PRESET_2FSK_476,      /* FuriHalSubGhzPreset2FSKDev476Async */
    SUB_PRESET_COUNT,
} sub_preset_t;

#define SUB_PRESET_NAME_MAX 40
#define SUB_PROTOCOL_MAX    24
#define SUB_KEY_MAX         40

typedef struct {
    uint32_t     frequency_hz;
    sub_preset_t preset;
    char         preset_name[SUB_PRESET_NAME_MAX];  /* original Preset string */
    char         protocol[SUB_PROTOCOL_MAX];        /* "RAW", "Princeton", … */
    bool         is_raw;        /* RAW file (true) vs Key file (false) */
    bool         replayable;    /* a RAW file this spec can key out (AC5) */
    uint32_t     bit;           /* Key file "Bit:" count, 0 otherwise */
    char         key[SUB_KEY_MAX];  /* Key file "Key:" verbatim, else "" */
} sub_meta_t;

/*
 * Parse `len` bytes of ".sub" text. Fills *meta, and for a RAW file writes the
 * concatenated signed-microsecond samples of every RAW_Data line into
 * samples[0..*n_samples). A Key file yields metadata with n_samples 0 and
 * meta->replayable false.
 *
 * Returns 0, or -errno:
 *   -EINVAL   missing/unknown Filetype, frequency out of the CC1101 bands,
 *             a RAW_Data token that is not a signed integer, or a RAW file
 *             with no samples;
 *   -ENOTSUP  unknown Preset;
 *   -E2BIG    more RAW samples than max_samples.
 * samples/n_samples may be NULL only when the caller knows the input is a Key
 * file; a RAW file passed NULL samples/n_samples returns -E2BIG (it has samples
 * but no sink for them) rather than dropping them silently.
 */
int sub_parse(const char *text, size_t len, sub_meta_t *meta,
              int32_t *samples, size_t max_samples, size_t *n_samples);

/*
 * Serialise a RAW capture (meta + samples) to canonical ".sub" text, NUL
 * terminated, into out[0..cap). Writes the Flipper RAW header, the frequency,
 * the canonical Preset string for meta->preset, "Protocol: RAW", and the
 * samples across chunked RAW_Data lines. *written (optional) gets the length
 * excluding the NUL. Re-parsing the result reproduces meta's frequency,
 * preset, protocol and samples. Returns 0, -EINVAL, or -ENOSPC when cap is too
 * small.
 */
int sub_serialize(const sub_meta_t *meta, const int32_t *samples, size_t n,
                  char *out, size_t cap, size_t *written);

/* The canonical Flipper Preset string for a preset. */
const char *sub_preset_canonical(sub_preset_t preset);

/* A short display label ("OOK650", "2FSK238", …) for a preset. */
const char *sub_preset_short(sub_preset_t preset);

/* Map a Preset string to its enum. Returns 0, or -ENOTSUP when unknown. */
int sub_preset_from_name(const char *name, sub_preset_t *out);

/* The CC1101 modulation a preset transmits with. */
cc1101_mod_t sub_preset_mod(sub_preset_t preset);

/* The CC1101 receive configuration that captures a preset. */
cc1101_rx_preset_t sub_preset_rx(sub_preset_t preset);

/* True when `name` ends in ".sub" (case-insensitive) — the app's file filter. */
bool sub_is_sub_filename(const char *name);

/* Format "<MHz>.<kHz> MHz  <preset>  <protocol>" into out[0..cap) for the
 * selection line. Returns 0 or -EINVAL. */
int sub_format_meta(const sub_meta_t *meta, char *out, size_t cap);
