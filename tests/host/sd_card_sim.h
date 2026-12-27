#pragma once

/*
 * An SD card in SPI mode, byte by byte, for test_sd_card.c. It knows the version 1, SDSC and SDHC
 * flavours, checks the CRC7 and (after CMD59) the CRC16, and can be slow, noisy, pulled out in the
 * middle of anything, or lie about a write. Time is simulated: a byte takes its wire time, a sleep
 * its milliseconds. What the driver must never do is counted in viol.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/sd_spi.h"

#define SIM_SECTORS 8192u

typedef enum { W_CMD, W_TOKEN, W_DATA } sim_rx_t;

typedef struct {
    /* what the card is */
    bool     high_capacity, version1, erase_blocks, can_high_speed, no_pullup;
    unsigned r1_delay;            /* bytes before R1, 0 to 7 */
    uint32_t access_us;           /* before the first block of a read */
    uint32_t gap_us;              /* between two blocks */
    uint32_t busy_us;             /* storing one block */
    uint32_t long_busy_us;        /* one block in 16 */
    uint32_t init_us;             /* ACMD41 until ready */
    /* what goes wrong */
    unsigned noise;               /* one bit in about this many bytes, either way; 0: none */
    bool     noise_on;
    long     pull_out_in;         /* bytes until the card leaves; -1: never */
    long     cut_xfer_in;         /* bytes until a transfer stops short with -ETIMEDOUT; -1 */
    unsigned refuse_silently;     /* writes accepted on the wire, refused in the status */
    unsigned refuse_block;        /* data responses "write error" */
    uint16_t refuse_status;
    unsigned truncate;            /* register blocks sent short */

    /* its state */
    bool     present, selected, idle, ready, app, crc_on, high_speed, was_cut;
    sim_rx_t rx;
    bool     multi;               /* of the write in progress */
    bool     streaming;           /* a CMD18 in progress */
    uint32_t lba;
    uint8_t  cmd[6];
    unsigned cmdn;
    uint8_t  buf[514];
    unsigned bufn;
    uint8_t  q[2200];
    unsigned qh, qn;
    uint64_t next_block_us, busy_until_us, ready_at_us;
    uint16_t status;
    uint32_t erase_from, erase_to;
    unsigned stored;

    /* the world */
    uint64_t ns;
    uint32_t khz;
    uint32_t seed;
    uint64_t bytes, slept_ms, xfers;
    unsigned viol;
    unsigned cmds[64];
    /* kept from one insertion to the next */
    uint8_t  dirty[SIM_SECTORS];
    uint8_t  mem[SIM_SECTORS][512];
} sim_t;

static void sim_reset(sim_t *c)
{
    memset(c, 0, offsetof(sim_t, dirty));
    for (unsigned l = 0; l < SIM_SECTORS; l++) {
        if (c->dirty[l] == 1) continue;
        c->dirty[l] = 1;
        for (unsigned i = 0; i < 512; i++) c->mem[l][i] = (uint8_t)(l * 7 + i * 3 + (l >> 8));
    }
}

static uint16_t sim_crc16(const uint8_t *d, size_t n)
{
    uint16_t c = 0;
    for (size_t i = 0; i < n; i++) {
        c ^= (uint16_t)(d[i] << 8);
        for (int b = 0; b < 8; b++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

static uint8_t sim_crc7(const uint8_t *d, size_t n)
{
    uint8_t c = 0;
    for (size_t i = 0; i < n; i++)
        for (int b = 7; b >= 0; b--) {
            uint8_t top = ((c >> 6) ^ (d[i] >> b)) & 1;
            c = (uint8_t)((c << 1) & 0x7F);
            if (top) c ^= 0x09;
        }
    return c;
}

static uint64_t sim_us(const sim_t *c) { return c->ns / 1000; }

static uint32_t sim_rand(sim_t *c)
{
    c->seed = c->seed * 1103515245u + 12345u;
    return c->seed >> 8 & 0xFFFFFFu;
}

static void sim_push(sim_t *c, uint8_t b)
{
    if (c->qh + c->qn < sizeof c->q) c->q[c->qh + c->qn++] = b;
    else c->viol++;
}

static void sim_flush(sim_t *c) { c->qh = c->qn = 0; }

static void sim_block(sim_t *c, const uint8_t *d, unsigned n)
{
    uint16_t crc = sim_crc16(d, n);
    sim_push(c, 0xFE);
    if (n < 512 && c->truncate) { c->truncate--; n -= 5; }
    for (unsigned i = 0; i < n; i++) sim_push(c, d[i]);
    sim_push(c, (uint8_t)(crc >> 8));
    sim_push(c, (uint8_t)crc);
}

static void sim_r1(sim_t *c, uint8_t err)
{
    for (unsigned i = 0; i < c->r1_delay; i++) sim_push(c, 0xFF);
    sim_push(c, (uint8_t)(err | (c->idle ? 1 : 0)));
}

static void sim_csd(const sim_t *c, uint8_t csd[16])
{
    memset(csd, 0, 16);
    csd[3] = c->high_speed ? 0x5A : 0x32;
    csd[4] = c->can_high_speed ? 0x5B : 0x1B;
    if (c->high_capacity) {
        csd[0] = 0x40;
        csd[5] = 0x59;
        csd[9] = SIM_SECTORS / 1024 - 1;
        csd[10] = 0x7F; csd[11] = 0x80;
    } else {
        unsigned size = SIM_SECTORS / 16 - 1;     /* C_SIZE_MULT 2, 512-byte blocks */
        csd[5] = 0x59;
        csd[6] = (uint8_t)(size >> 10); csd[7] = (uint8_t)(size >> 2); csd[8] = (uint8_t)(size << 6);
        csd[9] = 0x01; csd[10] = 0;
        csd[10] |= c->erase_blocks ? 0x40 : 0;
        csd[10] |= 31 >> 1; csd[11] = 0x80;       /* SECTOR_SIZE 31: 32 sectors */
    }
    csd[15] = (uint8_t)(sim_crc7(csd, 15) << 1 | 1);
}

static bool sim_lba(sim_t *c, uint32_t arg, uint32_t *lba)
{
    if (!c->high_capacity) {
        if (arg % 512) { sim_r1(c, 0x20); return false; }
        arg /= 512;
    }
    if (arg >= SIM_SECTORS) { sim_r1(c, 0x40); return false; }
    *lba = arg;
    return true;
}

static void sim_command(sim_t *c)
{
    unsigned i = c->cmd[0] & 0x3F;
    uint32_t arg = (uint32_t)c->cmd[1] << 24 | (uint32_t)c->cmd[2] << 16 | (uint32_t)c->cmd[3] << 8 | c->cmd[4];
    bool app = c->app;
    uint8_t reg[64] = { 0 };
    bool busy = c->busy_until_us > sim_us(c);
    c->cmds[i]++;
    c->app = false;
    if (busy && i != 0 && i != 12) { if (!c->noise) c->viol++; return; }
    if ((c->crc_on || i == 0 || i == 8) && c->cmd[5] != (uint8_t)(sim_crc7(c->cmd, 5) << 1 | 1)) {
        if (!c->noise) c->viol++;
        sim_flush(c);
        sim_r1(c, 0x08);
        return;
    }
    if (i == 12) {
        bool was = c->streaming;
        c->streaming = false;
        sim_flush(c);
        sim_push(c, 0x7F);        /* the stuff byte: not an answer */
        sim_r1(c, was ? 0 : 0x04);
        if (was) c->busy_until_us = sim_us(c) + 20;
        return;
    }
    sim_flush(c);
    c->streaming = false;
    if (i == 0) {
        c->idle = true; c->ready = false; c->crc_on = false; c->high_speed = false; c->status = 0;
        c->rx = W_CMD;
        c->ready_at_us = 0;
        sim_r1(c, 0);
        return;
    }
    if (!c->ready && !c->idle) return;            /* powered, never told to speak SPI */
    if (c->idle && i != 8 && i != 55 && i != 58 && i != 59 && !(app && i == 41)) { sim_r1(c, 0x04); return; }

    switch (i) {
    case 8:
        if (c->version1) { sim_r1(c, 0x04); return; }
        sim_r1(c, 0);
        sim_push(c, 0); sim_push(c, 0); sim_push(c, (uint8_t)(arg >> 8 & 0xF)); sim_push(c, (uint8_t)arg);
        return;
    case 55: c->app = true; sim_r1(c, 0); return;
    case 41:
        if (!app) { sim_r1(c, 0x04); return; }
        if (c->high_capacity && !(arg & 0x40000000u)) { sim_r1(c, 0); return; }     /* never ready */
        if (!c->ready_at_us) c->ready_at_us = sim_us(c) + c->init_us;
        if (sim_us(c) >= c->ready_at_us) { c->idle = false; c->ready = true; }
        sim_r1(c, 0);
        return;
    case 58:
        sim_r1(c, 0);
        sim_push(c, (uint8_t)((c->ready ? 0x80 : 0) | (c->ready && c->high_capacity ? 0x40 : 0)));
        sim_push(c, 0xFF); sim_push(c, 0x80); sim_push(c, 0);
        return;
    case 59: c->crc_on = arg & 1; sim_r1(c, 0); return;
    case 9:  sim_csd(c, reg); sim_r1(c, 0); sim_block(c, reg, 16); return;
    case 10: memcpy(reg, "\x03SDSIM42\x10\x11\x22\x33\x44\x01\x8A", 15);
             reg[15] = (uint8_t)(sim_crc7(reg, 15) << 1 | 1);
             sim_r1(c, 0); sim_block(c, reg, 16); return;
    case 6:
        if (!c->can_high_speed) { sim_r1(c, 0x04); return; }
        reg[16] = 1;
        if (arg & 0x80000000u) c->high_speed = true;
        sim_r1(c, 0); sim_block(c, reg, 64); return;
    case 13:
        sim_r1(c, 0); sim_push(c, (uint8_t)(c->status >> 8)); c->status = 0; return;
    case 16: sim_r1(c, arg == 512 ? 0 : 0x40); return;
    case 17: case 18:
        if (!sim_lba(c, arg, &c->lba)) return;
        sim_r1(c, 0);
        c->streaming = true;
        c->multi = i == 18;
        c->next_block_us = sim_us(c) + c->access_us;
        return;
    case 24: case 25:
        if (!sim_lba(c, arg, &c->lba)) return;
        sim_r1(c, 0);
        c->rx = W_TOKEN;
        c->multi = i == 25;
        return;
    case 32: case 33: {
        uint32_t l;
        if (!sim_lba(c, arg, &l)) return;
        *(i == 32 ? &c->erase_from : &c->erase_to) = l;
        sim_r1(c, 0);
        return;
    }
    case 38: {
        uint32_t a = c->erase_from, b = c->erase_to;
        if (!c->high_capacity && !c->erase_blocks) { a &= ~31u; b |= 31u; }
        for (uint32_t l = a; l <= b && l < SIM_SECTORS; l++) { memset(c->mem[l], 0, 512); c->dirty[l] = 2; }
        sim_r1(c, 0);
        c->busy_until_us = sim_us(c) + 1000;
        return;
    }
    default: sim_r1(c, 0x04);
    }
}

static void sim_received(sim_t *c)
{
    bool good = !c->crc_on || sim_crc16(c->buf, 512) == (uint16_t)(c->buf[512] << 8 | c->buf[513]);
    c->rx = c->multi ? W_TOKEN : W_CMD;
    c->bufn = 0;
    if (!good) { sim_push(c, 0xEB); return; }
    if (c->lba >= SIM_SECTORS) { c->status |= 0x8000; sim_push(c, 0xED); return; }
    if (c->refuse_block) { c->refuse_block--; c->status |= c->refuse_status; sim_push(c, 0xED); return; }
    sim_push(c, 0xE5);
    if (c->refuse_silently) { c->refuse_silently--; c->status |= c->refuse_status; }
    else { memcpy(c->mem[c->lba], c->buf, 512); c->dirty[c->lba] = 2; c->stored++; }
    c->lba++;
    uint32_t us = c->long_busy_us && c->stored % 16 == 0 ? c->long_busy_us : c->busy_us;
    c->busy_until_us = sim_us(c) + us + 1;
}

static uint8_t sim_byte(sim_t *c, uint8_t in)
{
    if (c->pull_out_in >= 0 && c->pull_out_in-- == 0) {
        c->present = false;
        c->ready = c->idle = c->streaming = false;
        c->rx = W_CMD; c->cmdn = 0; c->busy_until_us = 0;
        sim_flush(c);
    }
    if (!c->present) return c->no_pullup ? 0x00 : 0xFF;
    if (!c->selected) return 0xFF;

    if (c->streaming && c->qn == 0 && sim_us(c) >= c->next_block_us) {
        if (c->lba >= SIM_SECTORS) { sim_push(c, 0x08); c->streaming = false; }
        else {
            sim_block(c, c->mem[c->lba++], 512);
            c->next_block_us = sim_us(c) + c->gap_us + 514u * 8000u / c->khz;
            if (!c->multi) c->streaming = false;
        }
    }
    uint8_t out = 0xFF;
    if (c->qn) { out = c->q[c->qh++]; if (--c->qn == 0) c->qh = 0; }
    else if (c->busy_until_us > sim_us(c)) out = 0x00;

    switch (c->rx) {
    case W_CMD:
        if (c->cmdn == 0 && (in & 0xC0) != 0x40) break;
        c->cmd[c->cmdn++] = in;
        if (c->cmdn == 6) { c->cmdn = 0; sim_command(c); }
        break;
    case W_TOKEN:
        if (c->busy_until_us > sim_us(c)) { if (in != 0xFF && !c->noise) c->viol++; break; }
        if (in == (c->multi ? 0xFC : 0xFE)) { c->rx = W_DATA; c->bufn = 0; }
        else if (c->multi && in == 0xFD) { c->rx = W_CMD; c->busy_until_us = sim_us(c) + c->busy_us; }
        /* A driver whose write was cut cannot know that the card waits for a block. */
        else if (in != 0xFF && !c->noise && !c->was_cut) c->viol++;
        break;
    case W_DATA:
        c->buf[c->bufn++] = in;
        if (c->bufn == 514) sim_received(c);
        break;
    }
    return out;
}

/* ---- the driver's io -------------------------------------------------------- */

static uint8_t sim_noise(sim_t *c, uint8_t b)
{
    if (c->noise && c->noise_on && sim_rand(c) % c->noise == 0) b ^= (uint8_t)(1u << (sim_rand(c) % 8));
    return b;
}

static int sim_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n)
{
    sim_t *c = ctx;
    c->xfers++;
    for (size_t i = 0; i < n; i++) {
        if (c->cut_xfer_in >= 0 && c->cut_xfer_in-- == 0) { c->was_cut = true; return -ETIMEDOUT; }
        c->ns += 8000000u / c->khz;
        c->bytes++;
        uint8_t out = sim_noise(c, sim_byte(c, sim_noise(c, tx[i])));
        if (rx) rx[i] = out;
    }
    return 0;
}
static void sim_select(void *ctx, bool on)
{
    sim_t *c = ctx;
    c->selected = on;
    if (!on) c->cmdn = 0;
}
static uint32_t sim_now_us(void *ctx) { sim_t *c = ctx; c->ns += 200; return (uint32_t)sim_us(c); }
static void sim_sleep(void *ctx, uint32_t ms)
{
    sim_t *c = ctx;
    c->ns += (uint64_t)ms * 1000000u;
    c->slept_ms += ms;
}
