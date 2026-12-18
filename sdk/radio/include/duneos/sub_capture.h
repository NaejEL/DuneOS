#pragma once

/*
 * sub_capture — pure helpers for recording a Flipper RAW ".sub" capture from
 * a LIRC mode2 receive node (/dev/lirc1, ADR 071).
 *
 * C17 + libc only: no fd, no ESP-IDF. The app reads whole mode2 words from the
 * node and feeds them here; the converter turns them into the signed
 * microsecond samples sub_serialize() writes (positive = carrier on, negative
 * = off), bounded at the replay limit so every capture can be replayed.
 *
 * Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stddef.h>
#include <stdint.h>

/* The replay buffer of subghz_replay: a capture never holds more samples. */
#define SUB_CAPTURE_MAX_SAMPLES 1024u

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
    SUB_CAP_OVERFLOW,    /* the kernel ring overran: the capture is cut */
} sub_cap_status_t;

typedef struct {
    int32_t         *out;
    size_t           cap;
    size_t           n;
    int32_t          pend;      /* run being merged, 0 = none */
    sub_cap_status_t status;
} sub_cap_t;

/* cap is limited to SUB_CAPTURE_MAX_SAMPLES. */
void sub_cap_init(sub_cap_t *c, int32_t *out, size_t cap);

/* Convert `n` mode2 words. A pulse is positive, a space and a
 * LIRC_MODE2_TIMEOUT word negative; two runs of the same sign merge; a space
 * before the first pulse is dropped. LIRC_MODE2_OVERFLOW ends the capture.
 * Once the status is not SUB_CAP_MORE further words are ignored. Nothing is
 * written past out[cap - 1]. */
sub_cap_status_t sub_cap_feed(sub_cap_t *c, const uint32_t *words, size_t n);

/* Commits the run still being merged and returns the sample count. */
size_t sub_cap_finish(sub_cap_t *c);

/* Fills out[cap] with the lowest-numbered "raw_NNN.sub" for which
 * `taken(ctx, name)` returns 0.
 * -ENOSPC when all SUB_CAPTURE_NAME_COUNT names are taken, -EINVAL on a bad
 * argument or a cap below SUB_CAPTURE_NAME_MAX. */
int sub_capture_pick_name(int (*taken)(void *ctx, const char *name), void *ctx,
                          char *out, size_t cap);
