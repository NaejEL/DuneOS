/* The commands of a NOR flash (nor_chip.h) and the partition table with its list of what may be
 * written (nor_table.c), on a simulated chip. */
#include "tassert.h"
#include "nor_sim.h"

static nor_sim_t sim;
static nor_sim_t *sim_of(void *bus) { return bus; }
static uint8_t page[256];

static duneos_nor_writable_t W = { { 0x500000, 0x7E0000 }, { 0x7E0000, 0x800000 }, 2 };

static void test_identify(void)
{
    uint8_t id[3];
    sim_init(&sim);
    CHECK_INT(duneos_nor_identify(&sim, id), 8u << 20);
    static const uint8_t bad[][3] = { { 0, 0, 0 }, { 0xFF, 0xFF, 0xFF }, { 0xC8, 0x40, 0x30 }, { 0xC8, 0x40, 0x05 } };
    for (unsigned i = 0; i < 4; i++) {
        memcpy(sim.id, bad[i], 3);
        CHECK_INT(duneos_nor_identify(&sim, id), 0);
    }
    sim.fail_at = sim.commands + 1;
    CHECK_INT(duneos_nor_identify(&sim, id), 0);
}

static void test_write(void)
{
    sim_init(&sim);
    for (unsigned i = 0; i < 256; i++) page[i] = (uint8_t)(i * 7);
    CHECK_INT(duneos_nor_program(&sim, &W, 0x500000, page, 256), 0);
    CHECK_INT(memcmp(sim.mem + 0x500000, page, 256), 0);
    CHECK_INT(sim.busy_us, 0);
    CHECK_INT(duneos_nor_program(&sim, &W, 0x5001F0, page, 16), 0);
    CHECK_INT(memcmp(sim.mem + 0x5001F0, page, 16), 0);
    CHECK_INT(duneos_nor_erase(&sim, &W, 0x500000), 0);
    for (unsigned i = 0; i < 4096; i++) if (sim.mem[0x500000 + i] != 0xFF) { CHECK(0); break; }
    /* Over the end of a page the chip would wrap; half sectors do not exist. */
    unsigned writes = sim.writes;
    CHECK_INT(duneos_nor_program(&sim, &W, 0x5001F1, page, 16), -EPERM);
    CHECK_INT(duneos_nor_program(&sim, &W, 0x500000, page, 257), -EPERM);
    CHECK_INT(duneos_nor_program(&sim, &W, 0x500000, page, 0), -EPERM);
    CHECK_INT(duneos_nor_erase(&sim, &W, 0x500800), -EPERM);
    CHECK_INT(sim.writes, writes);
    CHECK_INT(sim.forbidden, 0);
}

/* Every sector and every page of the chip, and past its end: a write goes through in the list and
 * nowhere else, whatever the list says. */
static void sweep(const duneos_nor_writable_t *w)
{
    unsigned wrong = 0;
    sim_init(&sim);
    memset(page, 0, sizeof page);
    for (uint32_t a = 0; a < 0x1100000; a += 256) {
        bool in = false;
        for (unsigned i = 0; i < w->count; i++) in |= a >= w->from[i] && a < w->to[i];
        unsigned before = sim.writes;
        int rc = duneos_nor_program(&sim, w, a, page, 256);
        wrong += rc != (in ? 0 : -EPERM) || sim.writes != before + (in ? 4 : 0);
        if (a % 4096) continue;
        before = sim.writes;
        rc = duneos_nor_erase(&sim, w, a);
        wrong += rc != (in ? 0 : -EPERM) || sim.writes != before + in;
    }
    CHECK_INT(wrong, 0);
    unsigned touched = 0;
    for (uint32_t a = 0; a < SIM_BYTES; a++) {
        bool in = false;
        for (unsigned i = 0; i < w->count; i++) in |= a >= w->from[i] && a < w->to[i];
        if (!in && sim.mem[a] != 0xFF) touched++;
    }
    CHECK_INT(touched, 0);
}

static void test_every_address(void)
{
    static const duneos_nor_writable_t none = { .count = 0 };
    static const duneos_nor_writable_t odd = { { 0x10100 }, { 0x11000 }, 1 };   /* no whole sector in it */
    sweep(&W);
    sweep(&none);
    CHECK_INT(sim.commands, 0);
    CHECK_INT(duneos_nor_erase(&sim, &odd, 0x10000), -EPERM);
    CHECK_INT(duneos_nor_program(&sim, &odd, 0x10000, page, 256), -EPERM);
    CHECK_INT(duneos_nor_program(&sim, &odd, 0x100F0, page, 32), -EPERM);
    CHECK_INT(duneos_nor_program(&sim, &odd, 0x10100, page, 256), 0);
    /* Two neighbours do not make one range. */
    static const duneos_nor_writable_t two = { { 0x1000, 0x1080 }, { 0x1080, 0x2000 }, 2 };
    CHECK_INT(duneos_nor_program(&sim, &two, 0x1000, page, 256), -EPERM);
    CHECK_INT(duneos_nor_program(&sim, &W, 0xFFFFFF00u, page, 256), -EPERM);
}

static void test_a_chip_that_refuses(void)
{
    sim_init(&sim);
    for (uint8_t bp = 4; bp <= 0x1C; bp += 4) {
        sim.protect = bp;
        CHECK_INT(duneos_nor_program(&sim, &W, 0x500000, page, 256), -EROFS);
        CHECK_INT(duneos_nor_erase(&sim, &W, 0x500000), -EROFS);
        CHECK(!sim.enabled);
    }
    sim.protect = 0;
    sim.ignores_enable = true;
    CHECK_INT(duneos_nor_erase(&sim, &W, 0x500000), -EROFS);
    CHECK_INT(sim.writes, 0);
}

static void test_a_chip_that_hangs(void)
{
    sim_init(&sim);
    sim.stuck = true;
    CHECK_INT(duneos_nor_program(&sim, &W, 0x500000, page, 256), -EBUSY);
    CHECK_INT(sim.writes, 0);
    CHECK(sim.waited_us < 200000);

    /* An erase that never ends: the reset command brings the chip back. */
    sim_init(&sim);
    sim.erase_us = UINT32_MAX;
    CHECK_INT(duneos_nor_erase(&sim, &W, 0x500000), -EIO);
    CHECK_INT(sim.resets, 1);
    CHECK(sim.waited_us < 3000000);
    CHECK_INT(duneos_nor_program(&sim, &W, 0x501000, page, 256), 0);

    sim_init(&sim);
    sim.program_us = UINT32_MAX;
    sim.deaf_to_reset = true;
    CHECK_INT(duneos_nor_program(&sim, &W, 0x500000, page, 256), -ETIMEDOUT);
    CHECK(sim.waited_us < 3000000);
}

/* The controller drops each command in turn: an error comes out, never a success. */
static void test_a_controller_that_fails(void)
{
    for (unsigned op = 0; op < 2; op++) {
        for (unsigned at = 1; at < 60; at++) {
            sim_init(&sim);
            sim.erase_us = 2000;
            sim.fail_at = at;
            int rc = op ? duneos_nor_erase(&sim, &W, 0x500000) : duneos_nor_program(&sim, &W, 0x500000, page, 256);
            if (sim.commands < at) { CHECK_INT(rc, 0); break; }
            CHECK(rc == -EIO || rc == -EBUSY);
            CHECK(sim.writes || rc != 0);
        }
    }
    CHECK_INT(sim.forbidden, 0);
}

/* ---- the table ------------------------------------------------------------- */

static uint8_t raw[DUNEOS_NOR_TABLE_BYTES];
static unsigned rows;

static void sum(const void *p, size_t n, uint8_t out[16])     /* stands for MD5 */
{
    memset(out, 0x5A, 16);
    for (size_t i = 0; i < n; i++) out[i % 16] = (uint8_t)(out[i % 16] * 31 + ((const uint8_t *)p)[i]);
}

static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

static void row(uint8_t type, uint8_t sub, uint32_t at, uint32_t size, const char *label, uint32_t flags)
{
    uint8_t *e = raw + 32 * rows++;
    memset(e, 0, 32);
    e[0] = 0xAA, e[1] = 0x50, e[2] = type, e[3] = sub;
    put32(e + 4, at), put32(e + 8, size), put32(e + 28, flags);
    memcpy(e + 12, label, strlen(label));
}

static void seal(void)
{
    uint8_t *e = raw + 32 * rows;
    memset(e, 0xFF, 32);
    e[0] = e[1] = 0xEB;
    sum(raw, 32 * rows, e + 16);
}

static void good_table(void)
{
    rows = 0;
    memset(raw, 0xFF, sizeof raw);
    row(1, 2, 0x9000, 0x6000, "nvs", 0);
    row(1, 1, 0xF000, 0x1000, "phy_init", 2);
    row(0, 0, 0x10000, 0x280000, "factory", 0);
    row(1, 0x83, 0x290000, 0x200000, "sysbin", 0);
    row(1, 0x83, 0x490000, 0x370000, "a_label_of_16_ch", 0);
    seal();
}

static void test_table(void)
{
    duneos_nor_table_t t;
    duneos_nor_writable_t w;
    good_table();
    CHECK_INT(duneos_nor_table_parse(raw, 0x8000, SIM_BYTES, sum, &t), 0);
    CHECK_INT(t.count, 5);
    const duneos_nor_part_t *p = duneos_nor_table_find(&t, 1, "sysbin");
    CHECK(p && p->at == 0x290000 && p->size == 0x200000);
    CHECK(duneos_nor_table_find(&t, 1, "a_label_of_16_ch") != NULL);
    CHECK(duneos_nor_table_find(&t, 1, "factory") == NULL);
    CHECK(duneos_nor_table_find(&t, 1, "nv") == NULL);
    duneos_nor_writable_from(&t, &w);
    CHECK_INT(w.count, 3);
    sweep(&w);
    sim_init(&sim);
    CHECK_INT(duneos_nor_erase(&sim, &w, 0x0), -EPERM);         /* bootloader */
    CHECK_INT(duneos_nor_erase(&sim, &w, 0x8000), -EPERM);      /* table */
    CHECK_INT(duneos_nor_erase(&sim, &w, 0xF000), -EPERM);      /* read-only */
    CHECK_INT(duneos_nor_erase(&sim, &w, 0x10000), -EPERM);     /* kernel */
    CHECK_INT(duneos_nor_erase(&sim, &w, 0x290000), 0);

    /* Any byte of the table that changes is seen. */
    for (unsigned i = 0; i < 32 * rows + 32; i++) {
        if (i >= 32 * rows + 2 && i < 32 * rows + 16) continue;     /* the filler of the MD5 row */
        good_table();
        raw[i] ^= 0x11;
        CHECK(duneos_nor_table_parse(raw, 0x8000, SIM_BYTES, sum, &t) < 0);
        CHECK_INT(t.count, 0);
    }
    good_table();
    memset(raw + 32 * rows, 0xFF, 32);
    CHECK_INT(duneos_nor_table_parse(raw, 0x8000, SIM_BYTES, sum, &t), -EILSEQ);
    memset(raw, 0xFF, sizeof raw);
    CHECK_INT(duneos_nor_table_parse(raw, 0x8000, SIM_BYTES, sum, &t), -EILSEQ);
}

static void test_table_that_lies(void)
{
    static const struct { uint32_t at, size; } bad[] = {
        { 0x0, 0x1000 }, { 0x8000, 0x1000 }, { 0x7000, 0x3000 }, { 0x7FF000, 0x2000 }, { 0x900000, 0x1000 },
        { 0x300000, 0xFFFFF000u }, { 0x300800, 0x1000 }, { 0x300000, 0x800 }, { 0x300000, 0 },
        { 0x20000, 0x1000 }, { 0xF000, 0x2000 }, { 0x10000, 0x300000 },
    };
    duneos_nor_table_t t;
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        rows = 0;
        memset(raw, 0xFF, sizeof raw);
        row(0, 0, 0x10000, 0x280000, "factory", 0);
        row(1, 0x83, bad[i].at, bad[i].size, "sysbin", 0);
        seal();
        CHECK_INT(duneos_nor_table_parse(raw, 0x8000, SIM_BYTES, sum, &t), -EINVAL);
        CHECK_INT(t.count, 0);
    }
    rows = 0;
    for (unsigned i = 0; i <= DUNEOS_NOR_PARTS_MAX; i++) row(1, 0x83, 0x10000 + i * 0x1000, 0x1000, "p", 0);
    seal();
    CHECK_INT(duneos_nor_table_parse(raw, 0x8000, SIM_BYTES, sum, &t), -EINVAL);
}

int main(void)
{
    test_identify();
    test_write();
    test_every_address();
    test_a_chip_that_refuses();
    test_a_chip_that_hangs();
    test_a_controller_that_fails();
    test_table();
    test_table_that_lies();
    free(sim.mem);
    return t_report("test_nor_chip");
}
