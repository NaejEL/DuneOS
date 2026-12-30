#pragma once
/*
 * The simulated companion of c6_sim.h behind a simulated controller: it is an SDIO card there, with the
 * registers of function 0 and CMD52/CMD53. As the chip's, its data window goes on past its end: what is
 * read there is padding, what is written is dropped.
 */
#include "c6_sim.h"
#include "sdmmc_sim.h"

static struct {
    bool     starting;                  /* no card yet: its firmware has not begun */
    unsigned not_ready;                 /* CMD5 answered "not ready", this many times */
    unsigned slow_function;             /* reads of the ready register before it is */
    bool     no_high_speed, selected, refuse;
    uint32_t rca;
    unsigned lines;
    uint8_t  fn0[0x200];
    /* the CMD53 under way */
    uint32_t addr, n, at;
    bool     ok;
    uint8_t  b[65536];
    unsigned cmds[64], wrong;
} io;

static void io_power(void)
{
    io.selected = false;
    io.rca = 0;
    io.lines = 1;
    memset(io.fn0, 0, sizeof io.fn0);
    io.fn0[0x08] = 0x17;
    io.fn0[0x13] = io.no_high_speed ? 0 : 1;
}

static uint32_t io_meant(void) { return io.addr >= 0x400 && io.addr + io.n > DATA_WINDOW_END ? DATA_WINDOW_END - io.addr : io.n; }

static int io_command(void *ctx, unsigned i, uint32_t arg, uint32_t r[4])
{
    (void)ctx;
    memset(r, 0, 16);
    io.cmds[i]++;
    if (io.starting) return 0;
    switch (i) {
    case 0: return 0;
    case 5:
        r[0] = 0x20FFFF00u;
        if (arg && io.not_ready) io.not_ready--;
        else if (arg) r[0] |= 0x80000000u;
        return 1;
    case 3: io.rca = 0x00010000u; r[0] = io.rca; return 1;
    case 7: io.selected = arg == io.rca && arg; r[0] = 0x1E00; return io.selected;
    case 52: {
        uint32_t reg = arg >> 9 & 0x1FFFF, fn = arg >> 28 & 7;
        uint8_t  v = (uint8_t)arg;
        r[0] = 0x1000;
        if (fn == 0 && reg == 6 && arg >> 31 && v & 8) { io_power(); return 1; }
        if (!io.selected) return 0;
        if (fn == 1) {
            if (!(io.fn0[3] & 2)) { io.wrong++; return 0; }
            if (arg >> 31 ? c6_reg_write(NULL, reg, &v, 1) : c6_reg_read(NULL, reg, &v, 1)) return 0;
        } else {
            if (reg >= sizeof io.fn0) { r[0] |= 0x0100; return 1; }
            if (arg >> 31 && reg == 0x13) v = (uint8_t)(io.no_high_speed ? 0 : (v & 2) | 1);
            if (arg >> 31) io.fn0[reg] = v;
            if (reg == 7) io.lines = (v & 3) == 2 ? 4 : 1;
            if (!(arg >> 31) && reg == 3) {
                if (io.slow_function) io.slow_function--;
                else io.fn0[3] = io.fn0[2];
            }
            v = io.fn0[reg];
        }
        r[0] |= v;
        return 1;
    }
    case 53: {
        if (!io.selected || !(io.fn0[3] & 2)) { io.wrong++; return 0; }
        r[0] = 0x2000;
        if (io.refuse) { io.refuse = false; r[0] |= 0x0100; return 1; }
        unsigned count = arg & 0x1FF, size = io.fn0[0x110] | io.fn0[0x111] << 8;
        io.addr = arg >> 9 & 0x1FFFF;
        io.n = arg >> 27 & 1 ? count * size : count ? count : 512;
        io.at = 0;
        io.ok = true;
        if (!(arg >> 26 & 1) || (arg >> 28 & 7) != 1) io.wrong++;
        if (!(arg >> 31)) {
            uint32_t n = io_meant();
            memset(io.b, 0xA7, io.n);
            io.ok = (io.addr < 0x400 ? c6_reg_read(NULL, io.addr, io.b, n) : c6_data_read(NULL, io.addr, io.b, n)) == 0;
        }
        return 1;
    }
    default: return 0;
    }
}

static bool io_send(void *ctx, uint8_t *b, unsigned n, uint32_t *wait_us)
{
    (void)ctx;
    *wait_us = 3;
    if (!io.ok || io.at + n > io.n || io.lines != (sim.hw.width4 & 2u ? 4u : 1u)) return false;
    memcpy(b, io.b + io.at, n);
    io.at += n;
    return true;
}

static int io_take(void *ctx, const uint8_t *b, unsigned n, uint32_t *busy_us)
{
    (void)ctx;
    *busy_us = 3;
    if (!io.ok || io.at + n > io.n) return -1;
    memcpy(io.b + io.at, b, n);
    io.at += n;
    if (io.at < io.n) return 0;
    uint32_t k = io_meant();
    return (io.addr < 0x400 ? c6_reg_write(NULL, io.addr, io.b, k) : c6_data_write(NULL, io.addr, io.b, k)) == 0 ? 0 : -1;
}

static const sim_card_t io_chip = { NULL, io_command, io_send, io_take };
