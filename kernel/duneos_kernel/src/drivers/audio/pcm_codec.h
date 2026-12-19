#pragma once

/*
 * The pure half of /dev/dsp on a board whose speaker and mic sit behind a
 * codec (ADR 049 addendum): which access modes open, and when the power
 * amplifier may be high. No ESP-IDF, no FreeRTOS. Compiled only for such a
 * board and into tests/host/test_pcm_params.c.
 */

#include <stdbool.h>

typedef enum {
    PCM_DIR_PLAYBACK = 0,
    PCM_DIR_CAPTURE  = 1,
} pcm_dir_t;

/* Direction an open(2) access mode asks for: 0 and *dir set, or -EINVAL.
 * `flags` is the raw open flags word; O_RDWR is never served. */
int pcm_open_dir(int flags, bool has_capture, pcm_dir_t *dir);

typedef enum {
    PA_NONE = 0,
    PA_RAISE,
    PA_DROP,
} pa_action_t;

typedef enum {
    PA_EV_WRITTEN,   /* a write() queued samples */
    PA_EV_STOPPING,  /* reset, reconfig, close: the clock is about to stop */
} pa_event_t;

typedef struct {
    bool high;
} pa_seq_t;

/* The PA goes high after the first write of a stream and low before the clock
 * stops; a capture stream never raises it. */
pa_action_t pa_seq_event(pa_seq_t *s, pa_event_t ev, pcm_dir_t dir);
