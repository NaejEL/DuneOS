#pragma once

/*
 * sub_capture — pure helpers for recording a Flipper RAW ".sub" capture from
 * a LIRC mode2 receive node (/dev/lirc1, ADR 071).
 *
 * C17 + libc only: no fd, no ESP-IDF. The app reads whole mode2 words from the
 * node and feeds them here; the converter turns them into the signed
 * microsecond samples sub_serialize() writes (positive = carrier on, negative
 * = off), bounded at the caller's array (at most SUB_CAPTURE_MAX_SAMPLES).
 *
 * Between the node and the converter sits the RSSI gate: with no carrier the
 * demodulator output is noise, so a recording keeps words only while the
 * measured RSSI is at or above a threshold, plus a hold time and a short
 * pre-roll (the poll that opens the gate comes a few milliseconds after the
 * burst began).
 *
 * Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The capture buffer of the Sub-GHz app: 64 KiB of samples, one remote press
 * several times over. */
#define SUB_CAPTURE_MAX_SAMPLES 16384u

/* One sample's magnitude is clamped here. Five digits plus a sign keep a full
 * capture inside the app's text buffer (see test_sub_capture); it is also
 * three times the longest silence the receiver reports in one word. */
#define SUB_CAPTURE_MAX_US 99999

/* Capture files are raw_000.sub .. raw_999.sub. */
#define SUB_CAPTURE_NAME_COUNT 1000u
#define SUB_CAPTURE_NAME_MAX   16u

typedef enum {
    SUB_CAP_MORE = 0,    /* room left, keep feeding */
    SUB_CAP_FULL,        /* the sample array is full: the capture is cut */
} sub_cap_status_t;

typedef struct {
    int32_t         *out;
    size_t           cap;
    size_t           n;
    int32_t          pend;      /* run being merged, 0 = none */
    sub_cap_status_t status;
    unsigned         overflows; /* LIRC_MODE2_OVERFLOW gaps seen */
} sub_cap_t;

/* cap is limited to SUB_CAPTURE_MAX_SAMPLES (and a 16384-sample caller buffer
 * is accepted whole). */
void sub_cap_init(sub_cap_t *c, int32_t *out, size_t cap);

/* Convert `n` mode2 words. A pulse is positive, a space and a
 * LIRC_MODE2_TIMEOUT word negative; two runs of the same sign merge; a space
 * before the first pulse is dropped. LIRC_MODE2_OVERFLOW is a gap in the
 * stream, not the end of it: it is counted, closes the run being merged with a
 * space of SUB_CAPTURE_MAX_US, and capture goes on. Once the status is not
 * SUB_CAP_MORE further words are ignored. Nothing is written past
 * out[cap - 1]. */
sub_cap_status_t sub_cap_feed(sub_cap_t *c, const uint32_t *words, size_t n);

/* Commits the run still being merged and returns the sample count. */
size_t sub_cap_finish(sub_cap_t *c);

/* Fills out[cap] with the lowest-numbered "raw_NNN.sub" for which
 * `taken(ctx, name)` returns 0.
 * -ENOSPC when all SUB_CAPTURE_NAME_COUNT names are taken, -EINVAL on a bad
 * argument or a cap below SUB_CAPTURE_NAME_MAX. */
int sub_capture_pick_name(int (*taken)(void *ctx, const char *name), void *ctx,
                          char *out, size_t cap);

/* ----- RSSI gate ----------------------------------------------------------- */

/* Words held back for the pre-roll while the gate is closed. */
#define SUB_GATE_HIST 64u

typedef struct {
    int      thresh_dbm;
    uint32_t hold_us;
    uint32_t pre_us;
    uint64_t clock_us;      /* capture time of the next word: the sum of every
                             * duration fed so far, kept or not */
    uint64_t open_until_us;
    bool     started;       /* a kept pulse has been emitted */
    bool     gap;           /* words were dropped since the last kept one */
    bool     flush_hist;
    uint64_t flush_from_us;
    size_t   hist_n;
    uint32_t hist[SUB_GATE_HIST];
    uint64_t hist_t[SUB_GATE_HIST];
} sub_gate_t;

/* Words are kept while an RSSI reading at or above thresh_dbm is at most
 * hold_us old; pre_us of words that went by before the reading that opened the
 * gate are kept as well (at most SUB_GATE_HIST of them). */
void sub_gate_init(sub_gate_t *g, int thresh_dbm, uint32_t hold_us, uint32_t pre_us);

/* An RSSI reading taken now, that is at g->clock_us. A reading below the
 * threshold changes nothing: the gate closes by the hold running out, so a
 * missed or late poll cannot cut a burst. */
void sub_gate_poll(sub_gate_t *g, int dbm);

/* Filters `n` mode2 words into out[0..out_cap), returning how many were
 * written. The first word kept after the gate opens is always a pulse; a closed
 * stretch between two kept bursts becomes one SUB_CAPTURE_MAX_US space. Output
 * larger than out_cap is cut: size out for n + SUB_GATE_HIST + 1. */
size_t sub_gate_filter(sub_gate_t *g, const uint32_t *in, size_t n,
                       uint32_t *out, size_t out_cap);
