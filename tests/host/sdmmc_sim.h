#pragma once
/*
 * A simulated SDMMC controller with a card on each slot, in simulated time. Commands and blocks take their
 * time on the wire; the card adds its own. The DMA sees `sim_dma`, not what the CPU wrote: only a cache
 * write-back copies one to the other, and only an invalidation brings back what the DMA wrote. What no driver
 * may do is counted in sim.viol.
 */
#include "ll_sdmmc_xfer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIM_RAM  (512u * 1024u)
#define SIM_LINE 64u

/* A card, or a chip that is one. */
typedef struct {
    void *ctx;
    /* The answer to a command: 0 none, 1 48 bits in r[0], 2 136 bits. */
    int  (*command)(void *ctx, unsigned index, uint32_t arg, uint32_t r[4]);
    /* One block after a data command: false, the card has none. *wait_us before its start bit. */
    bool (*send)(void *ctx, uint8_t *b, unsigned n, uint32_t *wait_us);
    /* It takes one: 0, or -1 for a negative CRC status. *busy_us after it. */
    int  (*take)(void *ctx, const uint8_t *b, unsigned n, uint32_t *busy_us);
} sim_card_t;

typedef struct {
    sdmmc_dev_t hw;
    uint64_t    ns;
    sim_card_t  card[2];
    struct { uint8_t div; bool on; } live[2];       /* the clocks the card side works with */
    bool        irq_line[2];                        /* DAT1 low between transfers */
    /* the command under way */
    bool        taken, running, held;
    uint64_t    path_free_ns;                       /* the data path */
    uint64_t    stop_ns;                            /* its own CMD12 is on the command line until then */
    bool        busy_holds_path;                    /* a busy card does: on the board it does not hold a status command */
    /* what goes wrong, once */
    struct {
        bool stuck, no_reset, reply_crc, silent_card;
        int  data_crc_at, no_start_at;              /* block number + 1 */
    } fault;
    /* events to come */
    struct { uint64_t ns; uint32_t rint, idsts; } ev[8];
    /* the end of a read, still in the FIFO until the DMA says it is done */
    struct { uint8_t *to; uint8_t b[64]; unsigned n; } tail;
    unsigned    evn;
    unsigned    viol, commands, blocks, clock_updates;
    uint64_t    last_ns;                            /* the end of the last transfer on the wire */
    const char *why;
} sim_t;

static sim_t sim;
static uint8_t sim_ram[SIM_RAM] __attribute__((aligned(4096)));     /* what the CPU sees */
static uint8_t sim_dma[SIM_RAM];                                    /* what is in the RAM */

static void sim_viol(const char *what)
{
    if (!sim.viol++) sim.why = what;
    fprintf(stderr, "  viol: %s\n", what);
}

static uint8_t *sim_phys(uint32_t addr, size_t n)
{
    uint32_t base = (uint32_t)(uintptr_t)sim_ram;
    if (addr < base || n > SIM_RAM || addr - base > SIM_RAM - n) { sim_viol("the DMA leaves the buffers"); return NULL; }
    return sim_dma + (addr - base);
}

static void sim_sync(void *ctx, void *p, size_t n, bool to_dma)
{
    (void)ctx;
    size_t at = (size_t)((uint8_t *)p - sim_ram);
    if (at % SIM_LINE || n % SIM_LINE) sim_viol("cache maintenance of part of a line");
    if (to_dma) memcpy(sim_dma + at, sim_ram + at, n);
    else        memcpy(sim_ram + at, sim_dma + at, n);
}

static uint64_t sim_now_us(void *ctx) { (void)ctx; return sim.ns / 1000u; }
static void sim_relax(void *ctx) { (void)ctx; sim.ns += 1000; }

static uint32_t sim_khz(unsigned slot) { return sim.live[slot].div ? 40000u / (2u * sim.live[slot].div) : 40000u; }
static uint64_t sim_clocks(unsigned slot, uint64_t n) { return n * 1000000u / sim_khz(slot); }

static void sim_later(uint64_t ns, uint32_t rint, uint32_t idsts)
{
    if (sim.evn == 8) { sim_viol("too many events"); return; }
    sim.ev[sim.evn].ns = ns;
    sim.ev[sim.evn].rint = rint;
    sim.ev[sim.evn++].idsts = idsts;
}

bool sim_taken(sdmmc_dev_t *hw) { (void)hw; return sim.taken; }

void sim_reset_controller(sdmmc_dev_t *hw)
{
    sim.evn = 0;
    sim.running = false;
    sim.path_free_ns = sim.ns;
    sim.taken = true;
    if (!sim.fault.no_reset) sim.fault.stuck = false;
    hw->busy_reset = sim.fault.no_reset;
}

/* The chain, walked as the DMA walks it. */
typedef struct { const sdmmc_desc_t *d; uint32_t at; bool over; } sim_walk_t;

static bool sim_dma_move(sim_walk_t *w, uint8_t *b, unsigned n, bool to_ram)
{
    while (n) {
        if (w->over || !w->d->owned_by_idmac) { sim_viol("no descriptor for the data"); return false; }
        uint32_t size = w->d->buffer1_size;
        if (size == 0 || size > 4096 || size % 4) { sim_viol("a descriptor's size"); return false; }
        uint32_t k = size - w->at < n ? size - w->at : n;
        uint8_t *m = sim_phys((uint32_t)(uintptr_t)w->d->buffer1_ptr + w->at, k);
        if (!m) return false;
        if (to_ram) memcpy(m, b, k);
        if (to_ram) {
            unsigned l = k < sizeof sim.tail.b ? k : (unsigned)sizeof sim.tail.b;
            sim.tail.to = m + k - l;
            sim.tail.n = l;
            memcpy(sim.tail.b, m + k - l, l);
        }
        else        memcpy(b, m, k);
        b += k;
        n -= k;
        w->at += k;
        if (w->at == size) {
            w->over = w->d->last_descriptor;
            w->at = 0;
            if (!w->over) {
                uint8_t *next = sim_phys((uint32_t)(uintptr_t)w->d->next_desc_ptr, sizeof(sdmmc_desc_t));
                if (!next) return false;
                w->d = (const sdmmc_desc_t *)(const void *)next;
            }
        }
    }
    return true;
}

static void sim_data(sdmmc_dev_t *hw, unsigned slot, uint64_t t)
{
    sdmmc_hw_cmd_t c = hw->cmd;
    unsigned bits = hw->width4 >> slot & 1u ? 4 : 1;
    if (hw->blksiz == 0 || hw->bytes % hw->blksiz || !hw->dma_en || !hw->demand) { sim_viol("a data command half prepared"); return; }
    uint8_t *first = sim_phys(hw->desc, sizeof(sdmmc_desc_t));
    if (!first) return;
    sim_walk_t w = { .d = (const sdmmc_desc_t *)(const void *)first };
    if (!w.d->first_descriptor) sim_viol("the chain does not begin at its first descriptor");
    hw->demand = false;

    unsigned n = hw->bytes / hw->blksiz;
    uint64_t timeout = sim_clocks(slot, hw->data_timeout);
    uint32_t r[4];
    static uint8_t b[512];
    for (unsigned i = 0; i < n; i++) {
        uint32_t us = 0;
        uint64_t wire = sim_clocks(slot, hw->blksiz * 8u / bits + 18u);
        if (c.rw) {
            if (!sim_dma_move(&w, b, hw->blksiz, false)) return;
            t += wire;
            int rc = sim.card[slot].take(sim.card[slot].ctx, b, hw->blksiz, &us);
            sim.blocks++;
            if (rc != 0 || sim.fault.data_crc_at == (int)i + 1) {
                sim.fault.data_crc_at = 0;
                sim_later(t, SDMMC_LL_EVENT_EBE | SDMMC_LL_EVENT_DATA_OVER, 0);
                sim.path_free_ns = t;
                return;
            }
            if (i + 1 < n) t += us * 1000ull;       /* the last one's busy time is after the transfer */
            else sim.path_free_ns = t + (sim.busy_holds_path ? us * 1000ull : 0);
            continue;
        }
        bool there = !sim.fault.silent_card && sim.card[slot].send(sim.card[slot].ctx, b, hw->blksiz, &us);
        if (!there || us * 1000ull > timeout) {
            sim.fault.silent_card = false;
            t += timeout;
            sim_later(t, SDMMC_LL_EVENT_DTO, 0);
            sim_later(t + 1000, SDMMC_LL_EVENT_DATA_OVER, 0);
            sim.path_free_ns = t;
            return;
        }
        t += us * 1000ull;
        if (sim.fault.no_start_at == (int)i + 1) {
            sim.fault.no_start_at = 0;
            sim_later(t, SDMMC_LL_EVENT_SBE, 0);
            sim.path_free_ns = t;
            return;
        }
        t += wire;
        sim.blocks++;
        if (sim.fault.data_crc_at == (int)i + 1) {
            sim.fault.data_crc_at = 0;
            sim_later(t, SDMMC_LL_EVENT_DCRC, 0);
            sim_later(t + 1000, SDMMC_LL_EVENT_DATA_OVER, 0);
            sim.path_free_ns = t;
            return;
        }
        if (!sim_dma_move(&w, b, hw->blksiz, true)) return;
    }
    if (!w.over) sim_viol("the chain is longer than the data");
    if (c.send_auto_stop) {
        sim.card[slot].command(sim.card[slot].ctx, 12, 0, r);
        hw->resp[1] = r[0];
        uint64_t stop = t + sim_clocks(slot, 120);
        if (sim.path_free_ns < stop) sim.path_free_ns = stop;
        sim.stop_ns = stop;
        sim_later(stop, SDMMC_LL_EVENT_ACD, 0);
    }
    /* the data line is done with the DMA, or before the DMA has emptied the FIFO, and before the stop command */
    sim_later(t, SDMMC_LL_EVENT_DATA_OVER, 0);
    if (c.rw) sim_later(t - 10000, 0, SDMMC_LL_EVENT_DMA_TI | SDMMC_LL_EVENT_DMA_NI);   /* the last bytes are in the FIFO */
    if (!c.rw) {
        memset(sim.tail.to, 0xDD, sim.tail.n);
        sim_later(t + (sim.commands & 1u ? 2000u : 0), 0, SDMMC_LL_EVENT_DMA_RI | SDMMC_LL_EVENT_DMA_NI);
    }
    if (sim.path_free_ns < t) sim.path_free_ns = t;
    sim.last_ns = t;
}

void sim_command(sdmmc_dev_t *hw)
{
    sdmmc_hw_cmd_t c = hw->cmd;
    unsigned slot = c.card_num;
    if (slot > 1) { sim_viol("no such slot"); return; }
    if (!sim.taken) sim_viol("a command over a command");
    if (!c.use_hold_reg) sim_viol("the hold register is not used");
    if (sim.fault.stuck) { sim.taken = false; return; }
    if (c.update_clk_reg) {
        sim.clock_updates++;
        for (unsigned i = 0; i < 2; i++) {
            bool on = hw->clk_en >> i & 1u;
            if (on && sim.live[i].on && sim.live[i].div != hw->div[i]) sim_viol("a divider changed under a running clock");
            sim.live[i].on = on;
            sim.live[i].div = hw->div[i];
        }
        return;
    }
    if (!sim.live[slot].on) { sim_viol("a command without a clock"); return; }
    if (hw->ddr >> slot & 1u) sim_viol("double data rate");
    sim.commands++;
    if (sim.stop_ns > sim.ns) sim_viol("a command over the stop command");
    uint64_t t = sim.ns;
    if (c.wait_complete && sim.path_free_ns > t) t = sim.path_free_ns;
    if (c.data_expected && !c.wait_complete && sim.path_free_ns > t) sim_viol("data over data");
    if (c.send_init) t += sim_clocks(slot, 80);
    t += sim_clocks(slot, 48);

    uint32_t r[4] = { 0 };
    int kind = sim.card[slot].command ? sim.card[slot].command(sim.card[slot].ctx, c.cmd_index, hw->arg, r) : 0;
    uint32_t ev = SDMMC_LL_EVENT_CMD_DONE;
    if (c.response_expect) {
        if (kind == 0) {
            t += sim_clocks(slot, hw->resp_timeout);
            sim_later(t, SDMMC_LL_EVENT_RTO, 0);        /* on the board the end of the command comes 21 us later */
            t += 21000;
        } else {
            if ((kind == 2) != c.response_long) sim_viol("the wrong length of answer");
            t += sim_clocks(slot, kind == 2 ? 140 : 54);
            memcpy(hw->resp, r, sizeof r);
            if (sim.fault.reply_crc && c.check_response_crc) ev |= SDMMC_LL_EVENT_RCRC;
            if (sim.fault.reply_crc) { sim.fault.reply_crc = false; hw->resp[0] ^= 0x10; }
        }
    }
    sim_later(t, ev, 0);
    sim.last_ns = t;
    if (c.data_expected && !(c.response_expect && kind == 0) && !(ev & SDMMC_LL_EVENT_RCRC)) sim_data(hw, slot, t + sim_clocks(slot, 8));
}

static void sim_happen(unsigned i)
{
    sim.hw.rintsts |= sim.ev[i].rint;
    sim.hw.idsts |= sim.ev[i].idsts;
    if (sim.ev[i].idsts & SDMMC_LL_EVENT_DMA_RI) memcpy(sim.tail.to, sim.tail.b, sim.tail.n);
    sim.ev[i] = sim.ev[--sim.evn];
}

static void sim_due(void)
{
    for (unsigned i = 0; i < sim.evn;)
        if (sim.ev[i].ns > sim.ns) i++;
        else sim_happen(i);
}

uint32_t sim_raw(sdmmc_dev_t *hw) { sim_due(); return hw->rintsts; }

/* Time goes on until an enabled interrupt is up, at most `ms`. */
static bool sim_until_interrupt(uint32_t ms)
{
    uint64_t end = sim.ns + ms * 1000000ull;
    for (;;) {
        for (unsigned i = 0; i < 2; i++) if (sim.irq_line[i]) sim.hw.rintsts |= SDMMC_LL_EVENT_IO_SLOT0 << i;
        if (sim.hw.int_enable && (sim.hw.rintsts & sim.hw.intmask || (sim.hw.idsts & sim.hw.idinten))) return true;
        unsigned next = 0;
        for (unsigned i = 1; i < sim.evn; i++) if (sim.ev[i].ns < sim.ev[next].ns) next = i;
        if (!sim.evn || sim.ev[next].ns > end) { sim.ns = end; return false; }
        if (sim.ev[next].ns > sim.ns) sim.ns = sim.ev[next].ns;
        sim_happen(next);
    }
}

static void sim_start(void)
{
    memset(&sim, 0, sizeof sim);
    sim.taken = true;
    memset(sim_ram, 0x11, sizeof sim_ram);
    memset(sim_dma, 0xEE, sizeof sim_dma);
}
