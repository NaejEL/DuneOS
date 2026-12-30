#pragma once

/* What an operation of ll_ppa.h writes, and whether it may: no register here. */

#include <errno.h>

#include "ll_ppa.h"

#define LL_PPA_FIELD_MAX 0x3FFFu        /* the DMA's descriptors count pixels on 14 bits */
#define LL_PPA_SCALE_MAX (256u * LL_PPA_ONE)

/* 0 for a format this file does not know. */
static inline uint32_t ll_ppa_bits(ppa_srm_color_mode_t format)
{
    switch (format) {
    case PPA_SRM_COLOR_MODE_RGB565:   return 16;
    case PPA_SRM_COLOR_MODE_RGB888:   return 24;
    case PPA_SRM_COLOR_MODE_ARGB8888: return 32;
    default:                          return 0;
    }
}

static inline uint32_t ll_ppa_scaled(uint32_t pixels, uint32_t scale)
{
    return pixels * (scale / LL_PPA_ONE) + pixels * (scale % LL_PPA_ONE) / LL_PPA_ONE;
}

/* The block as it lands in the output, in the output's axes. */
static inline int ll_ppa_fit(const ll_ppa_srm_t *op, uint32_t line, uint32_t *w, uint32_t *h)
{
    const ll_ppa_in_t *in = &op->in;
    const ll_ppa_out_t *out = &op->out;
    const uint32_t bits = ll_ppa_bits(out->format);
    if (!in->pic || !out->pic || !ll_ppa_bits(in->format) || !bits || op->quarter_turns > 3)
        return -EINVAL;
    if (in->pic_w > LL_PPA_FIELD_MAX || in->pic_h > LL_PPA_FIELD_MAX || out->pic_w > LL_PPA_FIELD_MAX ||
        out->pic_h > LL_PPA_FIELD_MAX)
        return -EINVAL;
    if (!in->w || !in->h || (uint32_t)in->x + in->w > in->pic_w || (uint32_t)in->y + in->h > in->pic_h)
        return -EINVAL;
    if (!op->scale_x || !op->scale_y || op->scale_x >= LL_PPA_SCALE_MAX || op->scale_y >= LL_PPA_SCALE_MAX)
        return -EINVAL;
    if (((uintptr_t)out->pic | out->bytes) & (line - 1u) ||
        (uint64_t)out->pic_w * out->pic_h * bits / 8u > out->bytes)
        return -EINVAL;
    const uint32_t sx = ll_ppa_scaled(in->w, op->scale_x), sy = ll_ppa_scaled(in->h, op->scale_y);
    *w = op->quarter_turns & 1u ? sy : sx;
    *h = op->quarter_turns & 1u ? sx : sy;
    if (!sx || !sy || out->x + *w > out->pic_w || out->y + *h > out->pic_h)
        return -EINVAL;
    return 0;
}

/* The erratum DIG-734 of revision 1: the engine works on squares of 16 pixels and writes bands of 64 or 32;
 * a last piece smaller than the DMA's 192 bytes is never counted, and the end never comes. Such an operation
 * is done in plain order instead of squares. */
#define LL_PPA_SQUARE      16u
#define LL_PPA_FIFO_BITS   (12u * 128u)

static inline bool ll_ppa_last_piece_is_lost(const ll_ppa_srm_t *op)
{
    const bool turned = op->quarter_turns & 1u;
    const uint32_t w = turned ? op->in.h : op->in.w, h = turned ? op->in.w : op->in.h;
    const uint32_t sw = turned ? op->scale_y : op->scale_x, sh = turned ? op->scale_x : op->scale_y;
    const uint32_t bits = ll_ppa_bits(op->out.format);
    const uint32_t band = bits > 16u ? 32u : 64u;
    const uint32_t out_w = ll_ppa_scaled(w, sw);
    const uint32_t left_w = out_w % band ? out_w % band : band;
    const uint32_t left_h = ll_ppa_scaled(h % LL_PPA_SQUARE ? h % LL_PPA_SQUARE : LL_PPA_SQUARE, sh);
    return (out_w > band || h > LL_PPA_SQUARE) && left_w * left_h * bits < LL_PPA_FIFO_BITS;
}
