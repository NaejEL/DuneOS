#pragma once

/*
 * One command, and its data by DMA, on the SDMMC controller of the ESP32-P4 (hal/sdmmc_ll.h): a DesignWare
 * block with one command line, one data path and one interrupt for two card slots. hal_sdmmc.c gives it the
 * clock gate, the pads, the interrupt and the turns; tests/host/test_hal_ll_sdmmc.c compiles this file on a
 * simulated controller.
 *
 * The controller's own clock never changes: 160 MHz / 4. Each slot divides it for itself, so going from one
 * slot to the other writes no clock register. ESP-IDF changes the common divider with the slot.
 *
 * The CPU's cache stands between it and the DMA: `sync` writes back what the DMA will read, and forgets what
 * the CPU holds of what the DMA has written. Buffers are whole cache lines, the caller sees to it.
 */

#include "duneos/hal_sdmmc.h"
#ifndef LL_SDMMC_HOST_TEST
#include "ll_idf.h"
#else
#define LL_PLAIN_REG(write) do { write; } while (0)
#endif
#include "hal/sdmmc_ll.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define LL_SDMMC_SRC_KHZ    160000u
#define LL_SDMMC_HOST_DIV   4u
#define LL_SDMMC_BASE_KHZ   (LL_SDMMC_SRC_KHZ / LL_SDMMC_HOST_DIV)
#define LL_SDMMC_DIV_MAX    255u
#define LL_SDMMC_DESC_BYTES 4096u
#define LL_SDMMC_DESCS      (DUNEOS_SDMMC_BYTES_MAX / LL_SDMMC_DESC_BYTES)
#define LL_SDMMC_DATA_MS    100u        /* before a card sends a block it was asked for: the SD specification's */
#define LL_SDMMC_TAKE_US    20000u      /* a command waits for the end of the one before */
#define LL_SDMMC_RESET_US   20000u
#define LL_SDMMC_STOP_US    1000u       /* for the CMD12 the controller sends by itself, after the data */

#define LL_SDMMC_IO(slot)   (SDMMC_LL_EVENT_IO_SLOT0 << (slot))
#define LL_SDMMC_IO_ALL     (LL_SDMMC_IO(0) | LL_SDMMC_IO(1))
#define LL_SDMMC_CMD_ERRORS (SDMMC_LL_EVENT_RTO | SDMMC_LL_EVENT_RCRC | SDMMC_LL_EVENT_RESP_ERR | SDMMC_LL_EVENT_HLE)
#define LL_SDMMC_DATA_ERRORS (SDMMC_LL_EVENT_DTO | SDMMC_LL_EVENT_DCRC | SDMMC_LL_EVENT_HTO | SDMMC_LL_EVENT_SBE | \
                              SDMMC_LL_EVENT_EBE | SDMMC_LL_EVENT_FRUN)
#define LL_SDMMC_EVENTS     (LL_SDMMC_CMD_ERRORS | LL_SDMMC_DATA_ERRORS | SDMMC_LL_EVENT_CMD_DONE | SDMMC_LL_EVENT_DATA_OVER)
#define LL_SDMMC_DMA_DONE   (SDMMC_LL_EVENT_DMA_TI | SDMMC_LL_EVENT_DMA_RI)

typedef struct {
    void *ctx;
    bool     (*wait)(void *ctx, uint32_t ms);           /* until ll_sdmmc_isr() said LL_SDMMC_WOKE */
    void     (*sync)(void *ctx, void *p, size_t n, bool to_dma);
    uint64_t (*now_us)(void *ctx);
    void     (*relax)(void *ctx);                       /* between two looks at a register */
} ll_sdmmc_env_t;

typedef struct {
    sdmmc_desc_t         desc[LL_SDMMC_DESCS] __attribute__((aligned(64)));     /* first: read by the DMA */
    sdmmc_dev_t         *hw;
    const ll_sdmmc_env_t *env;
    volatile uint32_t    events, dma;                   /* since the command, collected by the interrupt */
    uint32_t             khz[2];                        /* 0: the slot has no clock */
    uint64_t             allowed[2];                    /* bit n: CMDn may leave on that slot */
} ll_sdmmc_t;

/* ---- registers that answer in their own time ------------------------------------------- */

static inline bool ll_sdmmc_taken(ll_sdmmc_t *x)
{
    for (uint64_t t0 = x->env->now_us(x->env->ctx); !sdmmc_ll_is_command_taken(x->hw);) {
        if (x->env->now_us(x->env->ctx) - t0 > LL_SDMMC_TAKE_US) return false;
        x->env->relax(x->env->ctx);
    }
    return true;
}

static inline bool ll_sdmmc_start(ll_sdmmc_t *x, sdmmc_hw_cmd_t cmd, uint32_t arg)
{
    if (!ll_sdmmc_taken(x)) return false;
    cmd.use_hold_reg = 1;
    cmd.start_command = 1;
    sdmmc_ll_set_command_arg(x->hw, arg);
    LL_PLAIN_REG(sdmmc_ll_set_command(x->hw, cmd));     /* after the argument: written past the start bit, it is refused */
    return ll_sdmmc_taken(x);
}

/* The controller's state machines, its FIFO and its DMA, the registers kept. */
static inline bool ll_sdmmc_reset(ll_sdmmc_t *x)
{
    sdmmc_ll_stop_dma(x->hw);
    sdmmc_ll_reset_controller(x->hw);
    sdmmc_ll_reset_dma(x->hw);
    sdmmc_ll_reset_fifo(x->hw);
    for (uint64_t t0 = x->env->now_us(x->env->ctx);
         !sdmmc_ll_is_controller_reset_done(x->hw) || !sdmmc_ll_is_dma_reset_done(x->hw) || !sdmmc_ll_is_fifo_reset_done(x->hw);) {
        if (x->env->now_us(x->env->ctx) - t0 > LL_SDMMC_RESET_US) return false;
        x->env->relax(x->env->ctx);
    }
    return true;
}

/* ---- clock and width --------------------------------------------------------------------- */

/* The divider of a slot for at most `khz`: 0 none, d divides by 2d. */
static inline uint32_t ll_sdmmc_div(uint32_t khz)
{
    if (khz >= LL_SDMMC_BASE_KHZ) return 0;
    uint32_t d = khz ? (LL_SDMMC_BASE_KHZ + 2 * khz - 1) / (2 * khz) : LL_SDMMC_DIV_MAX;
    return d < LL_SDMMC_DIV_MAX ? d : LL_SDMMC_DIV_MAX;
}

static inline uint32_t ll_sdmmc_khz(uint32_t div)
{
    return div ? LL_SDMMC_BASE_KHZ / (2 * div) : LL_SDMMC_BASE_KHZ;
}

/* The clock registers reach the card's side of the controller by a command of their own. */
static inline bool ll_sdmmc_clock_update(ll_sdmmc_t *x, unsigned slot)
{
    return ll_sdmmc_start(x, (sdmmc_hw_cmd_t){ .card_num = slot, .update_clk_reg = 1, .wait_complete = 1 }, 0);
}

/* 0 khz: off. The clock stops by itself while nothing moves. */
static inline bool ll_sdmmc_set_clock(ll_sdmmc_t *x, unsigned slot, uint32_t khz)
{
    sdmmc_ll_enable_card_clock(x->hw, slot, false);
    if (!ll_sdmmc_clock_update(x, slot)) return false;
    x->khz[slot] = 0;
    if (khz == 0) return true;
    uint32_t div = ll_sdmmc_div(khz);
    sdmmc_ll_set_card_clock_div(x->hw, slot, div);
    if (!ll_sdmmc_clock_update(x, slot)) return false;
    sdmmc_ll_enable_card_clock(x->hw, slot, true);
    sdmmc_ll_enable_card_clock_low_power(x->hw, slot, true);
    if (!ll_sdmmc_clock_update(x, slot)) return false;
    x->khz[slot] = ll_sdmmc_khz(div);
    return true;
}

static inline void ll_sdmmc_set_lines(ll_sdmmc_t *x, unsigned slot, unsigned lines)
{
    sdmmc_ll_set_card_width(x->hw, slot, lines == 4 ? SD_BUS_WIDTH_4_BIT : SD_BUS_WIDTH_1_BIT);
}

/* After the peripheral's own reset: DMA mode, the events of a command, no slot interrupt. */
static inline bool ll_sdmmc_init(ll_sdmmc_t *x)
{
    if (!ll_sdmmc_reset(x)) return false;
    sdmmc_ll_enable_interrupt(x->hw, 0xffffffffu, false);
    sdmmc_ll_clear_interrupt(x->hw, 0xffffffffu);
    sdmmc_ll_init_dma(x->hw);
    sdmmc_ll_set_response_timeout(x->hw, 255);
    sdmmc_ll_enable_interrupt(x->hw, LL_SDMMC_EVENTS, true);
    sdmmc_ll_enable_global_interrupt(x->hw, true);
    return true;
}

/* A controller in an unknown state, back to work with both clocks. */
static inline bool ll_sdmmc_recover(ll_sdmmc_t *x)
{
    bool ok = ll_sdmmc_reset(x);
    sdmmc_ll_clear_interrupt(x->hw, LL_SDMMC_EVENTS);
    sdmmc_ll_clear_idsts_interrupt(x->hw, 0xffffffffu);
    for (unsigned s = 0; s < 2 && ok; s++)
        if (x->khz[s]) ok = ll_sdmmc_clock_update(x, s);
    return ok;
}

/* ---- interrupt ---------------------------------------------------------------------------- */

#define LL_SDMMC_WOKE 0x1u
/* bit 1 + slot: that slot's card interrupts; masked now, until ll_sdmmc_io_arm() */

/* Under the lock that ll_sdmmc_io_arm() takes. */
static inline uint32_t ll_sdmmc_isr(ll_sdmmc_t *x)
{
    uint32_t pending = sdmmc_ll_get_intr_status(x->hw), said = 0;
    uint32_t io = pending & LL_SDMMC_IO_ALL, raw = sdmmc_ll_get_idsts_interrupt_raw(x->hw);
    uint32_t dma = raw & SDMMC_LL_EVENT_DMA_MASK;
    pending &= LL_SDMMC_EVENTS;
    if (io) {
        sdmmc_ll_enable_interrupt(x->hw, io, false);
        said |= (io & LL_SDMMC_IO(0) ? 2u : 0) | (io & LL_SDMMC_IO(1) ? 4u : 0);
    }
    if (pending) sdmmc_ll_clear_interrupt(x->hw, pending);
    if (dma) sdmmc_ll_clear_idsts_interrupt(x->hw, raw);     /* the summary bits stay up on their own */
    if (pending || dma) {
        x->events |= pending;
        x->dma |= dma;
        said |= LL_SDMMC_WOKE;
    }
    return said;
}

static inline void ll_sdmmc_io_arm(ll_sdmmc_t *x, unsigned slot, bool on)
{
    sdmmc_ll_enable_interrupt(x->hw, LL_SDMMC_IO(slot), false);
    if (!on) return;
    sdmmc_ll_clear_interrupt(x->hw, LL_SDMMC_IO(slot));
    sdmmc_ll_enable_interrupt(x->hw, LL_SDMMC_IO(slot), true);
}

/* ---- a command ----------------------------------------------------------------------------- */

static inline sdmmc_hw_cmd_t ll_sdmmc_word(unsigned slot, const duneos_sdmmc_xfer_t *t)
{
    sdmmc_hw_cmd_t c = { .cmd_index = t->index, .card_num = slot };
    c.send_init = t->index == 0;
    c.stop_abort_cmd = t->index == 12;
    c.response_expect = t->answer != DUNEOS_SDMMC_NONE;
    c.response_long = t->answer == DUNEOS_SDMMC_LONG;
    c.check_response_crc = t->answer == DUNEOS_SDMMC_SHORT || t->answer == DUNEOS_SDMMC_LONG;
    if (t->data) {
        /* only data waits for the data path: a status is asked for while the card stores */
        c.wait_complete = 1;
        c.data_expected = 1;
        c.rw = t->write;
        c.send_auto_stop = t->stop;
    }
    return c;
}

static inline void ll_sdmmc_chain(ll_sdmmc_t *x, uint8_t *p, size_t n)
{
    unsigned last = (unsigned)((n - 1) / LL_SDMMC_DESC_BYTES);
    for (unsigned i = 0; i <= last; i++) {
        size_t k = i == last ? n - (size_t)i * LL_SDMMC_DESC_BYTES : LL_SDMMC_DESC_BYTES;
        x->desc[i] = (sdmmc_desc_t){
            .first_descriptor = i == 0, .last_descriptor = i == last, .second_address_chained = 1,
            .disable_int_on_completion = i != last,
            .buffer1_size = k, .buffer1_ptr = p + (size_t)i * LL_SDMMC_DESC_BYTES,
            .next_desc_ptr = i == last ? NULL : &x->desc[i + 1],
            .owned_by_idmac = 1,
        };
    }
    x->env->sync(x->env->ctx, x->desc, (last + 1u) * sizeof x->desc[0], true);
}

/* What the collected events say: 1 not yet, 0 done, or -errno. */
static inline int ll_sdmmc_verdict(const ll_sdmmc_t *x, const duneos_sdmmc_xfer_t *t)
{
    uint32_t ev = x->events;
    if (ev & SDMMC_LL_EVENT_HLE) return -EIO;           /* the controller refused a write to its registers */
    if (!(ev & SDMMC_LL_EVENT_CMD_DONE)) return 1;      /* it comes after an error of the answer too */
    if (ev & SDMMC_LL_EVENT_RTO) return -ENODEV;
    if (ev & (SDMMC_LL_EVENT_RCRC | SDMMC_LL_EVENT_RESP_ERR)) return -EILSEQ;
    if (!t->data) return 0;
    if (ev & SDMMC_LL_EVENT_DTO) return -ETIMEDOUT;
    if (ev & (SDMMC_LL_EVENT_DCRC | SDMMC_LL_EVENT_SBE | SDMMC_LL_EVENT_EBE)) return -EILSEQ;
    if (ev & LL_SDMMC_DATA_ERRORS) return -EIO;
    return ev & SDMMC_LL_EVENT_DATA_OVER && x->dma & LL_SDMMC_DMA_DONE ? 0 : 1;
}

/* What may not leave is refused here, the last place before the wire. */
static inline int ll_sdmmc_check(const ll_sdmmc_t *x, unsigned slot, const duneos_sdmmc_xfer_t *t)
{
    if (t->index > 63 || t->ms == 0) return -EINVAL;
    if (t->data && (t->blocks == 0 || t->blklen == 0 || t->blklen % 4 || t->blklen > DUNEOS_SDMMC_BLOCK_MAX ||
                    t->blocks > DUNEOS_SDMMC_BYTES_MAX / t->blklen)) return -EINVAL;
    if (!(x->allowed[slot] >> t->index & 1u)) return -EPERM;
    return x->khz[slot] ? 0 : -EIO;
}

/* The caller has the turn. After a failure the controller is ready for the next
 * command; the card may still be sending: CMD12 is the caller's. */
static inline int ll_sdmmc_do(ll_sdmmc_t *x, unsigned slot, duneos_sdmmc_xfer_t *t)
{
    const ll_sdmmc_env_t *e = x->env;
    int rc = ll_sdmmc_check(x, slot, t);
    if (rc != 0) return rc;
    size_t n = t->data ? (size_t)t->blocks * t->blklen : 0;
    if (n) {
        e->sync(e->ctx, t->data, n, true);
        ll_sdmmc_chain(x, t->data, n);
        sdmmc_ll_set_data_timeout(x->hw, LL_SDMMC_DATA_MS * x->khz[slot]);
        sdmmc_ll_set_block_size(x->hw, t->blklen);
        sdmmc_ll_set_data_transfer_len(x->hw, (uint32_t)n);
        sdmmc_ll_set_desc_addr(x->hw, (uint32_t)(uintptr_t)x->desc);
        sdmmc_ll_enable_dma(x->hw, true);
        sdmmc_ll_poll_demand(x->hw);
    }
    x->events = 0;
    x->dma = 0;
    sdmmc_ll_clear_interrupt(x->hw, SDMMC_LL_EVENT_ACD);

    rc = ll_sdmmc_start(x, ll_sdmmc_word(slot, t), t->arg) ? 1 : -ETIMEDOUT;
    for (uint64_t t0 = e->now_us(e->ctx); rc == 1;) {
        rc = ll_sdmmc_verdict(x, t);
        if (rc != 1) break;
        uint64_t gone = (e->now_us(e->ctx) - t0) / 1000u;
        if (gone >= t->ms) rc = -ETIMEDOUT;
        else (void)e->wait(e->ctx, t->ms - (uint32_t)gone);
    }
    /* its own CMD12 off the wire before the turn is given: the other slot's command follows at once */
    for (uint64_t t0 = e->now_us(e->ctx); rc == 0 && t->stop && !(sdmmc_ll_get_interrupt_raw(x->hw) & SDMMC_LL_EVENT_ACD) &&
                                          e->now_us(e->ctx) - t0 < LL_SDMMC_STOP_US;)
        e->relax(e->ctx);
    bool heard = x->events & SDMMC_LL_EVENT_CMD_DONE && !(x->events & LL_SDMMC_CMD_ERRORS);
    for (int i = 0; i < 4; i++) t->reply[i] = heard ? x->hw->resp[i] : 0;
    if (rc != 0 && (n || rc == -ETIMEDOUT || rc == -EIO) && !ll_sdmmc_recover(x)) rc = -EIO;
    if (n && !t->write) e->sync(e->ctx, t->data, n, false);
    return rc;
}
