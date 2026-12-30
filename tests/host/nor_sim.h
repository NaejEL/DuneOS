#pragma once

/* A serial NOR flash as its datasheet describes it, power cuts included: programming only clears
 * bits and wraps inside its page, an erase or a program that the power cuts leaves its page or its
 * sector half done, a write without write-enable or on a protected chip does nothing, a busy chip
 * answers its status only. Included by the nor tests, which run the shipped nor_chip.h on it. */

#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NOR_BUS_MAX 64u
#include "duneos/nor_chip.h"

#define SIM_BYTES (8u << 20)

typedef struct {
    uint8_t *mem;
    uint8_t  id[3];
    uint8_t  protect;            /* status bits 2..4 */
    bool     ignores_enable, stuck, deaf_to_reset;
    bool     enabled;
    uint32_t busy_us;
    uint32_t program_us, erase_us;
    unsigned resets, commands, writes;
    uint64_t waited_us;
    unsigned cut_at;             /* the power goes at that write command, 0: never */
    unsigned cut_how;            /* 0: before it takes effect, 1: half way, 2: just after */
    unsigned fail_at;            /* that command never leaves the controller, 0: never */
    bool     reset_armed;
    unsigned forbidden;          /* commands nobody may send */
    uint32_t low, high;          /* the addresses written so far */
    uint32_t seed;
    jmp_buf  power;
} nor_sim_t;

static uint32_t sim_rand(nor_sim_t *s)
{
    s->seed = s->seed * 1103515245u + 12345u;
    return s->seed >> 8;
}

static inline void sim_init(nor_sim_t *s)
{
    uint8_t *mem = s->mem ? s->mem : malloc(SIM_BYTES);
    memset(s, 0, sizeof *s);
    s->mem = mem;
    memset(mem, 0xFF, SIM_BYTES);
    s->id[0] = 0xC8, s->id[1] = 0x40, s->id[2] = 0x17;
    s->program_us = 700;
    s->erase_us = 45000;
    s->low = UINT32_MAX;
    s->seed = 1;
}

/* Power comes back: what the chip kept in RAM is gone. */
static inline void sim_power_on(nor_sim_t *s)
{
    s->enabled = s->reset_armed = false;
    s->busy_us = 0;
    s->cut_at = 0;
}

static void sim_program(nor_sim_t *s, uint32_t addr, const uint8_t *d, uint32_t n, bool half)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t at = (addr & ~0xFFu) | ((addr + i) & 0xFFu);
        uint8_t keep = half ? (uint8_t)sim_rand(s) : 0;     /* bits not yet cleared */
        s->mem[at % SIM_BYTES] &= (uint8_t)(d[i] | keep);
    }
}

static void sim_erase(nor_sim_t *s, uint32_t addr, bool half)
{
    uint8_t *p = s->mem + (addr & ~0xFFFu) % SIM_BYTES;
    if (!half) memset(p, 0xFF, 4096);
    else for (unsigned i = 0; i < 4096; i++) p[i] |= (uint8_t)sim_rand(s);
}

static void sim_write(nor_sim_t *s, const duneos_nor_cmd_t *c)
{
    bool ok = s->enabled && !s->protect;
    s->enabled = false;
    if (!ok) return;
    s->writes++;
    uint32_t n = c->op == NOR_OP_PROGRAM ? c->n : 4096;
    uint32_t from = c->op == NOR_OP_PROGRAM ? c->addr : c->addr & ~0xFFFu;
    if (from < s->low) s->low = from;
    if (from + n > s->high) s->high = from + n;
    bool cut = s->cut_at && s->writes == s->cut_at;
    if (!cut || s->cut_how) {
        bool half = cut && s->cut_how == 1;
        if (c->op == NOR_OP_PROGRAM) sim_program(s, c->addr, c->tx, c->n, half);
        else sim_erase(s, c->addr, half);
    }
    if (cut) longjmp(s->power, 1);
    s->busy_us = c->op == NOR_OP_PROGRAM ? s->program_us : s->erase_us;
}

static nor_sim_t *sim_of(void *bus);     /* the test says which chip NULL is */
#ifndef SIM_TOUCH
#define SIM_TOUCH(p, n) ((void)0)         /* the memory a command takes its bytes from, or puts them in */
#endif

static bool nor_bus_run(void *bus, const duneos_nor_cmd_t *c)
{
    nor_sim_t *s = sim_of(bus);
    SIM_TOUCH(c->tx ? c->tx : c->rx, c->n);
    if (++s->commands == s->fail_at) return false;
    bool busy = s->stuck || s->busy_us;
    bool armed = s->reset_armed;
    s->reset_armed = false;
    switch (c->op) {
    case NOR_OP_STATUS:
        *(uint8_t *)c->rx = (uint8_t)((busy ? 1u : 0u) | (s->enabled ? 2u : 0u) | s->protect);
        return true;
    case NOR_OP_RESET_ENABLE:
        s->reset_armed = true;
        return true;
    case NOR_OP_RESET:
        if (armed) {
            s->resets++;
            s->enabled = false;
            if (!s->deaf_to_reset) { s->stuck = false; s->busy_us = 0; }
        }
        return true;
    }
    if (busy) { s->forbidden++; return true; }
    switch (c->op) {
    case NOR_OP_WRITE_ENABLE:  if (!s->ignores_enable) s->enabled = true; return true;
    case NOR_OP_WRITE_DISABLE: s->enabled = false; return true;
    case NOR_OP_ID:            memcpy(c->rx, s->id, 3); return true;
    case 0x0B:      /* fast read */
        if (c->addr_bytes != 3 || c->dummy != 8 || c->n == 0 || c->n > NOR_BUS_MAX || c->addr + c->n > SIM_BYTES) s->forbidden++;
        else memcpy(c->rx, s->mem + c->addr, c->n);
        return true;
    case NOR_OP_PROGRAM:
        if (c->n == 0 || c->n > NOR_BUS_MAX || (c->addr & 0xFF) + c->n > 256) s->forbidden++;
        sim_write(s, c);
        return true;
    case NOR_OP_ERASE_4K:
        sim_write(s, c);
        return true;
    }
    s->forbidden++;
    return true;
}

static void nor_bus_wait_us(void *bus, uint32_t us)
{
    nor_sim_t *s = sim_of(bus);
    s->waited_us += us;
    s->busy_us = s->busy_us > us ? s->busy_us - us : 0;
}
