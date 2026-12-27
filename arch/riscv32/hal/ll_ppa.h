#pragma once

/*
 * The pixel accelerator of the ESP32-P4. One operation at a time and the caller waits for it, from a task.
 * Here: the engine that scales, rotates and mirrors. The other one blends two pictures and fills rectangles;
 * nothing uses it, its channels are kept (ll_dma2d.h) and its operation goes next to this one, with a
 * structure of its own.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/ppa_types.h"

#define LL_PPA_ONE 16u          /* a scale of 1; the steps are sixteenths, 1 to 4095 */

typedef struct {
    const void *pic;            /* any memory the DMA reads, internal RAM, PSRAM or flash */
    uint16_t    pic_w, pic_h;
    uint16_t    x, y, w, h;     /* the block taken from it */
    ppa_srm_color_mode_t format;
} ll_ppa_in_t;

typedef struct {
    void    *pic;               /* address and size on cache lines */
    size_t   bytes;
    uint16_t pic_w, pic_h;
    uint16_t x, y;              /* where the block goes */
    ppa_srm_color_mode_t format;
} ll_ppa_out_t;

/* The scales are along the input's axes; the turns are counter-clockwise. */
typedef struct {
    ll_ppa_in_t  in;
    ll_ppa_out_t out;
    uint16_t     scale_x, scale_y;
    uint8_t      quarter_turns;
    bool         mirror_x, mirror_y;    /* no caller yet: their order with the turn is to be seen on a board */
} ll_ppa_srm_t;

int ll_ppa_open(void);

/* 0; -EINVAL when it does not fit or the format has no code here; -ENOMEM; -ETIMEDOUT when the engine does not
 * finish: it is reset and may be used again. The first call powers the engine and its DMA. */
int ll_ppa_srm(const ll_ppa_srm_t *op);

/* No operation may be running. */
void ll_ppa_close(void);
