#pragma once

/*
 * The commands of a serial NOR flash, over a transport the including file provides. Everything is
 * inline: on a chip that runs its code from the same flash, these functions run while nothing can
 * be fetched from it, so they are to become part of a function in internal RAM, and the transport
 * another one.
 *
 * There is no command here that writes a status register, erases a block or erases the chip: this
 * code cannot change a chip's protection or its quad mode. A page or a sector is written only when
 * it is wholly inside one range of duneos_nor_writable_t, looked at here, just before the command.
 *
 * What a caller may rely on, and what LittleFS needs (tests/host/test_nor_lfs.c cuts the power at
 * each command):
 *   - 0 from duneos_nor_program: the chip said the bytes are stored, a later power cut leaves it so;
 *   - 0 from duneos_nor_erase: the whole sector is 0xFF and stays so;
 *   - a power cut in the middle leaves any content in that page or that sector, and changes no
 *     other byte of the chip.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/nor_table.h"

typedef struct {
    uint8_t     op;
    uint8_t     addr_bytes;     /* 0 or 3 */
    uint32_t    addr;
    const void *tx;             /* one of the two, or none */
    void       *rx;
    uint32_t    n;              /* NOR_BUS_MAX at most */
    uint8_t     dummy;          /* clocks between the address and rx */
} duneos_nor_cmd_t;

/* The including file defines NOR_BUS_MAX, what one command can carry, a power of two up to 256, and
 * these two functions. false: the controller did not finish the command. */
static bool nor_bus_run(void *bus, const duneos_nor_cmd_t *c);
static void nor_bus_wait_us(void *bus, uint32_t us);

#define DUNEOS_NOR_FN static inline __attribute__((always_inline))
/* Used from several places: one copy each, where the including file says. */
#ifndef DUNEOS_NOR_SHARED
#define DUNEOS_NOR_SHARED static __attribute__((unused))
#endif

enum {
    NOR_OP_PROGRAM = 0x02, NOR_OP_STATUS = 0x05, NOR_OP_WRITE_ENABLE = 0x06, NOR_OP_WRITE_DISABLE = 0x04,
    NOR_OP_ERASE_4K = 0x20, NOR_OP_ID = 0x9F, NOR_OP_RESET_ENABLE = 0x66, NOR_OP_RESET = 0x99,
};

#define NOR_ST_BUSY     0x01u
#define NOR_ST_ENABLED  0x02u
#define NOR_ST_PROTECT  0x1Cu     /* BP0..BP2, on every chip kind of our boards */

#define NOR_ADDR_LIMIT  (1u << 24)     /* three address bytes */

/* The slowest chip of the kinds we know: a page 5 ms, a sector 400 ms. */
#define NOR_PROGRAM_STEP_US   20u
#define NOR_PROGRAM_LIMIT_US  50000u
#define NOR_ERASE_STEP_US     200u
#define NOR_ERASE_LIMIT_US    2000000u
#define NOR_RESET_LIMIT_US    50000u

DUNEOS_NOR_FN bool nor_status(void *bus, uint8_t *st)
{
    const duneos_nor_cmd_t c = { .op = NOR_OP_STATUS, .rx = st, .n = 1 };
    return nor_bus_run(bus, &c);
}

DUNEOS_NOR_SHARED bool nor_simple(void *bus, uint8_t op)
{
    const duneos_nor_cmd_t c = { .op = op };
    return nor_bus_run(bus, &c);
}

DUNEOS_NOR_SHARED int nor_wait(void *bus, uint32_t step_us, uint32_t limit_us)
{
    for (uint32_t waited = 0;; waited += step_us) {
        uint8_t st;
        if (!nor_status(bus, &st)) return -EIO;
        if (!(st & NOR_ST_BUSY)) return 0;
        if (waited >= limit_us) return -ETIMEDOUT;
        nor_bus_wait_us(bus, step_us);
    }
}

/* A chip that stays busy cannot be read either, so the code in it is out of reach: the reset
 * command is the last resort before a restart. */
DUNEOS_NOR_FN int nor_rescue(void *bus)
{
    if (!nor_simple(bus, NOR_OP_RESET_ENABLE) || !nor_simple(bus, NOR_OP_RESET)) return -EIO;
    nor_bus_wait_us(bus, 100);
    return nor_wait(bus, 100, NOR_RESET_LIMIT_US);
}

DUNEOS_NOR_FN bool nor_may_write(const duneos_nor_writable_t *w, uint32_t addr, uint32_t n)
{
    if (n == 0 || addr >= NOR_ADDR_LIMIT || n > NOR_ADDR_LIMIT - addr) return false;
    for (unsigned i = 0; i < w->count && i < DUNEOS_NOR_PARTS_MAX; i++)
        if (addr >= w->from[i] && addr < w->to[i] && n <= w->to[i] - addr) return true;
    return false;
}

/* -EBUSY: the chip is still busy with something else, so it could not be read before this either;
 * -EROFS: it is protected, or it ignores write-enable. Nothing was written in either case. */
DUNEOS_NOR_SHARED int nor_enable(void *bus)
{
    uint8_t st;
    if (nor_wait(bus, NOR_PROGRAM_STEP_US, NOR_PROGRAM_LIMIT_US) != 0) return -EBUSY;
    if (!nor_simple(bus, NOR_OP_WRITE_ENABLE) || !nor_status(bus, &st)) return -EIO;
    if ((st & NOR_ST_ENABLED) && !(st & NOR_ST_PROTECT)) return 0;
    (void)nor_simple(bus, NOR_OP_WRITE_DISABLE);
    return -EROFS;
}

/* After the command: 0, -EIO when the chip had to be reset (the page or the sector then holds
 * anything), or -ETIMEDOUT when it does not come back: nothing may be fetched from it any more. */
DUNEOS_NOR_SHARED int nor_finish(void *bus, bool sent, uint32_t step_us, uint32_t limit_us)
{
    if (sent && nor_wait(bus, step_us, limit_us) == 0) return 0;
    return nor_rescue(bus) == 0 ? -EIO : -ETIMEDOUT;
}

/* One page or less, inside one page of the chip; `data` in internal RAM. */
DUNEOS_NOR_FN int duneos_nor_program(void *bus, const duneos_nor_writable_t *w, uint32_t addr, const void *data,
                                     uint32_t n)
{
    if (n > DUNEOS_NOR_PAGE || addr % DUNEOS_NOR_PAGE + n > DUNEOS_NOR_PAGE || !nor_may_write(w, addr, n))
        return -EPERM;
    const uint8_t *from = data;
    while (n) {
        uint32_t part = n < NOR_BUS_MAX ? n : NOR_BUS_MAX;
        int rc = nor_enable(bus);
        if (rc != 0) return rc;
        const duneos_nor_cmd_t c = { .op = NOR_OP_PROGRAM, .addr_bytes = 3, .addr = addr, .tx = from, .n = part };
        rc = nor_finish(bus, nor_bus_run(bus, &c), NOR_PROGRAM_STEP_US, NOR_PROGRAM_LIMIT_US);
        if (rc != 0) return rc;
        addr += part;
        from += part;
        n -= part;
    }
    return 0;
}

DUNEOS_NOR_FN int duneos_nor_erase(void *bus, const duneos_nor_writable_t *w, uint32_t addr)
{
    if (addr % DUNEOS_NOR_SECTOR || !nor_may_write(w, addr, DUNEOS_NOR_SECTOR)) return -EPERM;
    int rc = nor_enable(bus);
    if (rc != 0) return rc;
    const duneos_nor_cmd_t c = { .op = NOR_OP_ERASE_4K, .addr_bytes = 3, .addr = addr };
    return nor_finish(bus, nor_bus_run(bus, &c), NOR_ERASE_STEP_US, NOR_ERASE_LIMIT_US);
}

/* The size the chip's identification gives, 0 when it makes no sense. */
DUNEOS_NOR_FN uint32_t duneos_nor_identify(void *bus, uint8_t id[3])
{
    const duneos_nor_cmd_t c = { .op = NOR_OP_ID, .rx = id, .n = 3 };
    if (!nor_bus_run(bus, &c) || id[0] == 0 || id[0] == 0xFF) return 0;
    return id[2] >= 0x14 && id[2] <= 0x1A ? 1u << id[2] : 0;
}
