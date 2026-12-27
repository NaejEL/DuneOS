#pragma once
/*
 * A memory card in SD mode, as sdmmc_sim.h wants one: the states of the specification, its address, its
 * status word whose error bits an answer clears, and what goes wrong. A command it should not get in its
 * state is counted.
 */
#include "sdmmc_sim.h"

#define NSECTORS 8192u

typedef enum { N_IDLE, N_READY, N_IDENT, N_STANDBY, N_TRANSFER, N_DATA, N_RECEIVE, N_PROGRAM } nstate_t;

typedef struct {
    /* what it is */
    bool     high_capacity, version1, one_line, can_high_speed;
    uint32_t access_us, gap_us, busy_us, store_us, init_us;     /* busy: between blocks; store: after the last */
    /* what goes wrong */
    bool     absent;
    unsigned pull_out_in;           /* blocks until it leaves; 0 never */
    unsigned refuse_at;             /* the write of this LBA + 1 fails when it is stored */
    bool     protected;
    unsigned mute;                  /* commands left unanswered */
    /* its state */
    nstate_t state;
    bool     app, selected, high_speed;
    unsigned lines;
    uint32_t rca, status, lba, left_us;
    uint64_t ready_ns, busy_until_ns;
    unsigned first;                 /* block of the transfer */
    unsigned cmds[64], wrong;
    const char *what;
    uint8_t  scr[8];
    uint8_t  switch_status[64];
    int      reading;               /* 0 sectors, 1 SCR, 2 switch status */
    uint8_t  mem[NSECTORS][512];
} ncard_t;

static ncard_t nc;

static uint32_t n_status(void)
{
    if (nc.state == N_PROGRAM && sim.ns >= nc.busy_until_ns) nc.state = N_TRANSFER;
    uint32_t s = nc.status | (uint32_t)nc.state << 9 | (nc.state == N_PROGRAM || nc.state == N_RECEIVE ? 0 : 0x100u) | (nc.app ? 0x20u : 0);
    nc.status = 0;
    return s;
}

static void n_wrong(const char *what, unsigned index)
{
    if (!nc.wrong++) nc.what = what;
    fprintf(stderr, "  card: %s (CMD%u in state %d)\n", what, index, (int)nc.state);
}

static void n_csd(uint32_t r[4])
{
    uint8_t csd[16] = { 0 };
    csd[3] = 0x32;
    csd[4] = nc.can_high_speed ? 0x5B : 0x1B;
    csd[5] = 0x59;
    if (nc.high_capacity) {
        csd[0] = 0x40;
        csd[9] = NSECTORS / 1024 - 1;
        csd[10] = 0x7F; csd[11] = 0x80;
    } else {
        unsigned size = NSECTORS / 16 - 1;
        csd[6] = (uint8_t)(size >> 10); csd[7] = (uint8_t)(size >> 2); csd[8] = (uint8_t)(size << 6);
        csd[9] = 0x01;
        csd[10] = 31 >> 1; csd[11] = 0x80;
    }
    for (unsigned i = 0; i < 16; i++) r[3 - i / 4] |= (uint32_t)csd[i] << (24 - 8 * (i % 4));
}

static int n_r1(uint32_t r[4]) { r[0] = n_status(); return 1; }

static int n_refuse(uint32_t r[4]) { (void)r; nc.status |= 1u << 22; return 0; }

static bool n_address(uint32_t arg)
{
    if (!nc.high_capacity) {
        if (arg % 512) { nc.status |= 1u << 30; return false; }
        arg /= 512;
    }
    if (arg >= NSECTORS) { nc.status |= 1u << 31; return false; }
    nc.lba = arg;
    return true;
}

static int n_command(void *ctx, unsigned i, uint32_t arg, uint32_t r[4])
{
    (void)ctx;
    memset(r, 0, 16);
    if (nc.absent) return 0;
    if (nc.mute) { nc.mute--; return 0; }
    nc.cmds[i]++;
    bool app = nc.app;
    nc.app = false;
    if (nc.state == N_PROGRAM && sim.ns >= nc.busy_until_ns) nc.state = N_TRANSFER;
    if (i == 0) {
        nc.state = N_IDLE;
        nc.selected = nc.high_speed = false;
        nc.lines = 1;
        nc.rca = nc.status = 0;
        nc.ready_ns = 0;
        return 0;
    }
    bool mine = arg >> 16 == nc.rca >> 16;
    switch (i) {
    case 8:
        if (nc.state != N_IDLE) n_wrong("CMD8 after the start", i);
        if (nc.version1) return n_refuse(r);
        r[0] = arg & 0xFFF;
        return 1;
    case 55:
        if (nc.state > N_IDENT && !mine) return 0;
        nc.app = true;
        return n_r1(r);
    case 41:
        if (!app || nc.state != N_IDLE) return n_refuse(r);
        if (!(arg & 0x00FF8000u)) { n_wrong("no voltage asked for", i); return 0; }
        if (!nc.ready_ns) nc.ready_ns = sim.ns + nc.init_us * 1000ull + 1;
        r[0] = 0x00FF8000u;
        if (sim.ns >= nc.ready_ns && (!nc.high_capacity || arg >> 30 & 1u)) {
            r[0] |= 0x80000000u | (nc.high_capacity ? 0x40000000u : 0);
            nc.state = N_READY;
        }
        return 1;
    case 2:
        if (nc.state != N_READY) return n_refuse(r);
        nc.state = N_IDENT;
        r[3] = 0x03534453u; r[2] = 0x4453494Du;         /* "SDSIM", revision, serial number */
        r[1] = 0x01020304u; r[0] = 0x05060701u;
        return 2;
    case 3:
        if (nc.state != N_IDENT) return n_refuse(r);
        nc.state = N_STANDBY;
        nc.rca = 0x59B40000u;
        r[0] = nc.rca | 0x0700u;
        return 1;
    case 9:
        if (nc.state != N_STANDBY || !mine) return n_refuse(r);
        n_csd(r);
        return 2;
    case 7:
        if (!mine) { nc.state = nc.state == N_TRANSFER ? N_STANDBY : nc.state; return 0; }
        if (nc.state != N_STANDBY) return n_refuse(r);
        n_r1(r);
        nc.state = N_TRANSFER;
        return 1;
    case 13:
        return nc.state >= N_STANDBY && mine ? n_r1(r) : 0;
    case 12:
        if (nc.state == N_DATA) {
            if (nc.reading == 0 && nc.lba == NSECTORS) nc.status |= 1u << 31;       /* as real ones do */
            n_r1(r);
            nc.state = N_TRANSFER;
            return 1;
        }
        if (nc.state == N_RECEIVE) {
            n_r1(r);
            nc.state = N_PROGRAM;
            nc.busy_until_ns = sim.ns + (4000u + nc.store_us) * 1000ull;    /* the blocks took up to 4 ms */
            return 1;
        }
        return n_refuse(r);
    default: break;
    }
    if (nc.state == N_PROGRAM) { n_wrong("a command while it stores", i); return 0; }
    if (nc.state != N_TRANSFER) return n_refuse(r);
    nc.first = 0;
    switch (i) {
    case 16: return n_r1(r);
    case 6:
        if (app) { nc.lines = arg == 2 ? 4 : 1; return n_r1(r); }
        memset(nc.switch_status, 0, 64);
        nc.switch_status[16] = nc.can_high_speed ? 1 : 0xF;
        nc.high_speed = nc.can_high_speed && arg >> 31;
        nc.reading = 2;
        n_r1(r);
        nc.state = N_DATA;
        return 1;
    case 51:
        if (!app) return n_refuse(r);
        memcpy(nc.scr, (const uint8_t[]){ 0x02, nc.one_line ? 0x31 : 0x35, 0x80, 0x03 }, 4);
        nc.reading = 1;
        n_r1(r);
        nc.state = N_DATA;
        return 1;
    case 17: case 18: case 24: case 25: {
        bool ok = n_address(arg);
        if (ok && i >= 24 && nc.protected) { nc.status |= 1u << 26; ok = false; }
        n_r1(r);
        nc.reading = 0;
        if (ok) nc.state = i < 20 ? N_DATA : N_RECEIVE;
        return 1;
    }
    case 32: case 33: case 38:
        n_r1(r);
        if (i == 38) { nc.state = N_PROGRAM; nc.busy_until_ns = sim.ns + 200000000ull; }
        return 1;
    default:
        n_wrong("a command nobody should send", i);
        return n_refuse(r);
    }
}

static bool n_gone(void)
{
    if (nc.pull_out_in && --nc.pull_out_in == 0) nc.absent = true;
    return nc.absent;
}

static bool n_send(void *ctx, uint8_t *b, unsigned n, uint32_t *wait_us)
{
    (void)ctx;
    if (n_gone() || nc.state != N_DATA) return false;
    *wait_us = nc.first++ ? nc.gap_us : nc.access_us;
    if (nc.lines != (sim.hw.width4 & 1u ? 4u : 1u)) { n_wrong("another number of lines", 0); return false; }
    if (nc.reading == 1) { memcpy(b, nc.scr, n); nc.state = N_TRANSFER; return n == 8; }
    if (nc.reading == 2) { memcpy(b, nc.switch_status, n); nc.state = N_TRANSFER; return n == 64; }
    if (nc.lba >= NSECTORS) { nc.status |= 1u << 31; return false; }
    memcpy(b, nc.mem[nc.lba++], 512);
    if (!sim.hw.cmd.send_auto_stop) nc.state = N_TRANSFER;
    return true;
}

static int n_take(void *ctx, const uint8_t *b, unsigned n, uint32_t *busy_us)
{
    (void)ctx; (void)n;
    *busy_us = 0;
    if (n_gone() || nc.state != N_RECEIVE) return -1;
    if (nc.lba >= NSECTORS) { nc.status |= 1u << 31; return -1; }
    if (nc.refuse_at == nc.lba + 1) { nc.refuse_at = 0; nc.status |= 1u << 19; }
    else memcpy(nc.mem[nc.lba], b, 512);
    nc.lba++;
    *busy_us = nc.busy_us;
    if (!sim.hw.cmd.send_auto_stop) {
        nc.state = N_PROGRAM;
        nc.busy_until_ns = sim.ns + (100u + nc.store_us) * 1000ull;
    }
    return 0;
}

static const sim_card_t n_card = { NULL, n_command, n_send, n_take };
