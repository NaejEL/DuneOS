#pragma once

/*
 * The pure half of /dev/dsp (ADR 049): OSS parameter negotiation and the
 * ioctl dispatch decision. No ESP-IDF, no FreeRTOS, no fd — compiled into the
 * kernel and into tests/host/test_pcm_params.c alike.
 */

#include <stdint.h>

#define PCM_RATE_MIN          8000u
#define PCM_RATE_MAX          48000u
#define PCM_CHANNELS_MAX      2u
#define PCM_BYTES_PER_SAMPLE  2u

/* DMA ring geometry. Linux OSS sizes fragments itself; this one is fixed so the
 * open-time cost is a number ADR 049 can state. 240 frames is ESP-IDF's own
 * default per descriptor, and 4 descriptors are the fewest that keep the
 * writer one buffer ahead with two queued behind the one playing. */
#define PCM_RING_DESCS        4u
#define PCM_DESC_FRAMES       240u
#define PCM_RING_BYTES(ch)    (PCM_RING_DESCS * PCM_DESC_FRAMES * \
                               (ch) * PCM_BYTES_PER_SAMPLE)

/* Internal DRAM /dev/dsp may hold while open, ring and driver state together.
 * The HAL refuses an open below it rather than let ESP-IDF fail half-way. */
#define PCM_OPEN_BUDGET_BYTES 6144u

typedef struct {
    uint32_t rate;
    uint32_t fmt;
    uint32_t channels;
} pcm_params_t;

typedef enum {
    PCM_ACT_NONE = 0,
    PCM_ACT_RESET,       /* stop now, discard what is queued */
    PCM_ACT_SYNC,        /* block until what is queued has played */
    PCM_ACT_RECONFIG,    /* rate or channel count changed */
} pcm_action_t;

/* The state open() starts from: S16_LE, mono, 8000 Hz. */
void pcm_params_default(pcm_params_t *p);

/*
 * Apply one ioctl to `p`. Writes the value in force back through `arg` for
 * SPEED, SETFMT and CHANNELS, as OSS does, and says what the driver must do
 * next in *act. Returns 0, -ENOTTY for a command this device does not serve,
 * or -EFAULT for a NULL arg where one is read. `cmd` is the int the devfs
 * callback receives.
 */
int pcm_params_ioctl(pcm_params_t *p, int cmd, void *arg, pcm_action_t *act);
