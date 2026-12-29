/*
 * A memory card in SD mode: sd_card.c over sd_native.c over the SDMMC engine, the shipped files, on a
 * simulated controller and card.
 */
#include "sdmmc_sim_hal.h"
#include "sd_native_sim.h"
#include "duneos/osal.h"
#include "duneos/sd_native.h"
#include "tassert.h"

static uint8_t *buf = sim_ram + 65536;
static uint8_t  elsewhere[65536 + 4];
static duneos_sd_native_t native;
static duneos_sd_card_t   card;

/* The other slot: a chip that moves 4 KB each time the memory card's driver sleeps. */
static bool     chip_on;
static unsigned chip_moves;
static int  chip_command(void *ctx, unsigned i, uint32_t arg, uint32_t r[4]) { (void)ctx; (void)i; (void)arg; r[0] = 0x1000; return 1; }
static bool chip_send(void *ctx, uint8_t *b, unsigned n, uint32_t *w) { (void)ctx; *w = 2; memset(b, 0xC6, n); return true; }
static int  chip_take(void *ctx, const uint8_t *b, unsigned n, uint32_t *w) { (void)ctx; (void)b; (void)n; *w = 0; return 0; }

uint32_t osal_uptime_ms(void) { return (uint32_t)(sim.ns / 1000000u); }
void osal_delay_ms(uint32_t ms)
{
    uint64_t end = sim.ns + ms * 1000000ull;
    if (chip_on) {
        duneos_sdmmc_xfer_t t = { .index = 53, .answer = DUNEOS_SDMMC_SHORT, .data = sim_ram + 32768, .blocks = 8, .blklen = 512, .ms = 100 };
        CHECK_INT(duneos_hal_sdmmc_transfer(1, &t), 0);
        chip_moves++;
    }
    if (sim.ns < end) sim.ns = end;
}

static int start(uint64_t allowed, unsigned lines, uint32_t khz)
{
    hal_start();
    sim.card[0] = n_card;
    sim.card[1] = (sim_card_t){ NULL, chip_command, chip_send, chip_take };
    duneos_sdmmc_slot_t cfg = { .lines = (uint8_t)lines, .allowed = allowed }, chip = { .lines = 4, .allowed = 1ull << 53 };
    CHECK_INT(duneos_hal_sdmmc_open(0, &cfg), 0);
    CHECK_INT(duneos_hal_sdmmc_open(1, &chip), 0);
    CHECK_INT(duneos_hal_sdmmc_set_khz(1, 40000), 40000);
    duneos_hal_sdmmc_set_lines(1, 4);
    duneos_sd_native_init(&native, 0, lines);
    return duneos_sd_card_init(&card, &native.host, khz);
}

static void insert(void)
{
    memset(&nc, 0, sizeof nc);
    nc.high_capacity = nc.can_high_speed = true;
    nc.access_us = 300;
    nc.gap_us = 5;
    nc.init_us = 100000;
    for (unsigned l = 0; l < NSECTORS; l++)
        for (unsigned i = 0; i < 512; i++) nc.mem[l][i] = (uint8_t)(l * 11 + i * 3 + (l >> 8) + (i >> 8));
    chip_on = false;
    chip_moves = 0;
}

static void ready(void)
{
    insert();
    CHECK_INT(start(DUNEOS_SD_ALL_COMMANDS, 4, 20000), 0);
}

static void clean(void)
{
    CHECK_INT(sim.viol, 0);
    CHECK_INT(nc.wrong, 0);
}

static void fill(uint8_t *b, unsigned n, unsigned seed)
{
    for (unsigned i = 0; i < n * 512; i++) b[i] = (uint8_t)(i * 7 + seed + (i >> 8));
}

static void test_identification(void)
{
    static const struct { bool hc, v1, one, hs; unsigned wired; uint32_t ask; unsigned lines; uint32_t khz; } k[] = {
        { true,  false, false, true,  4, 20000, 4, 20000 },
        { true,  false, false, true,  4, 40000, 4, 40000 },
        { true,  false, false, false, 4, 40000, 4, 20000 },         /* no high speed: 25 MHz at most */
        { true,  false, true,  true,  4, 20000, 1, 20000 },
        { true,  false, false, true,  1, 20000, 1, 20000 },
        { false, false, false, true,  4, 20000, 4, 20000 },
        { false, true,  false, false, 4, 20000, 4, 20000 },
    };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        insert();
        nc.high_capacity = k[i].hc;
        nc.version1 = k[i].v1;
        nc.one_line = k[i].one;
        nc.can_high_speed = k[i].hs;
        CHECK_INT(start(DUNEOS_SD_READ_COMMANDS, k[i].wired, k[i].ask), 0);
        CHECK_INT(card.lines, k[i].lines);
        CHECK_INT(card.khz, k[i].khz);
        CHECK_INT(nc.high_speed, k[i].khz > 25000);
        CHECK_INT(card.high_capacity, k[i].hc);
        CHECK_INT(card.sectors, NSECTORS);
        CHECK(strcmp(card.name, "SDSIM") == 0);
        CHECK_INT(duneos_sd_card_read(&card, buf, 77, 5), 0);
        CHECK(memcmp(buf, nc.mem[77], 5 * 512) == 0);
        clean();
    }
    insert();                                   /* a slow start, then one without an end */
    nc.init_us = 900000;
    CHECK_INT(start(DUNEOS_SD_READ_COMMANDS, 4, 20000), 0);
    insert();
    nc.init_us = 60000000;
    CHECK_INT(start(DUNEOS_SD_READ_COMMANDS, 4, 20000), -ETIMEDOUT);
    CHECK(sim.ns < 3000000000ull);
    insert();
    nc.absent = true;
    CHECK_INT(start(DUNEOS_SD_READ_COMMANDS, 4, 20000), -ENODEV);
    CHECK(sim.ns < 100000000ull);
}

static void test_sectors(void)
{
    static const unsigned count[] = { 1, 2, 8, 9, 63, 64, 65, 128 };
    for (unsigned kind = 0; kind < 2; kind++) {
        insert();
        nc.high_capacity = kind == 0;
        CHECK_INT(start(DUNEOS_SD_ALL_COMMANDS, 4, 20000), 0);
        for (unsigned way = 0; way < 2; way++)
            for (unsigned i = 0; i < sizeof count / sizeof count[0]; i++) {
                uint8_t *b = way ? elsewhere + 1 : buf;     /* copied, or by DMA */
                unsigned n = count[i], at = 1000 * (i + 1);
                CHECK_INT(duneos_sd_card_read(&card, b, at, n), 0);
                CHECK(memcmp(b, nc.mem[at], n * 512) == 0);
                fill(b, n, i + way * 40);
                CHECK_INT(duneos_sd_card_write(&card, b, at + 3, n), 0);
                CHECK(memcmp(b, nc.mem[at + 3], n * 512) == 0);
                unsigned next = at + 3 + n;
                CHECK_INT(nc.mem[next][0], (uint8_t)(next * 11 + (next >> 8)));
            }
        CHECK_INT(card.retries, 0);
        CHECK_INT(duneos_sd_card_read(&card, buf, NSECTORS - 1, 1), 0);
        CHECK_INT(duneos_sd_card_read(&card, buf, NSECTORS - 8, 8), 0);
        CHECK_INT(card.retries, 0);
        CHECK_INT(duneos_sd_card_read(&card, buf, NSECTORS - 1, 2), -EINVAL);
        CHECK_INT(duneos_sd_card_erase(&card, 0, 128), 0);
        CHECK_INT(nc.cmds[38], 1);
        clean();
    }
}

static void test_faults_are_repaired(void)
{
    ready();
    for (int at = 1; at <= 16; at++) {
        sim.fault.data_crc_at = at;
        CHECK_INT(duneos_sd_card_read(&card, buf, 40, 16), 0);
        CHECK(memcmp(buf, nc.mem[40], 16 * 512) == 0);
        sim.fault.no_start_at = at;
        CHECK_INT(duneos_sd_card_read(&card, buf, 40, 16), 0);
        CHECK(memcmp(buf, nc.mem[40], 16 * 512) == 0);
        fill(buf, 16, (unsigned)at);
        sim.fault.data_crc_at = at;
        CHECK_INT(duneos_sd_card_write(&card, buf, 300, 16), 0);
        CHECK(memcmp(buf, nc.mem[300], 16 * 512) == 0);
        fill(buf, 16, (unsigned)at + 100);
        nc.refuse_at = 300u + (unsigned)at;             /* taken, and not stored: only the status says so */
        CHECK_INT(duneos_sd_card_write(&card, buf, 300, 16), 0);
        CHECK(memcmp(buf, nc.mem[300], 16 * 512) == 0);
        fill(elsewhere, 16, (unsigned)at + 200);
        nc.refuse_at = 300u + (unsigned)at;
        CHECK_INT(duneos_sd_card_write(&card, elsewhere, 300, 16), 0);
        CHECK(memcmp(elsewhere, nc.mem[300], 16 * 512) == 0);
    }
    CHECK_INT(card.retries, 16 * 5);
    fill(buf, 1, 77);
    nc.refuse_at = 300;                                 /* one sector: no stop command to say it either */
    CHECK_INT(duneos_sd_card_write(&card, buf, 299, 1), 0);
    CHECK(memcmp(buf, nc.mem[299], 512) == 0);
    for (int one = 0; one < 2; one++) {
        sim.fault.reply_crc = true;
        CHECK_INT(duneos_sd_card_read(&card, buf, 40, one ? 1 : 8), 0);
        nc.mute = 1;
        CHECK_INT(duneos_sd_card_read(&card, buf, 40, one ? 1 : 8), 0);
        sim.fault.silent_card = true;
        CHECK_INT(duneos_sd_card_read(&card, buf, 40, one ? 1 : 8), 0);
        CHECK(memcmp(buf, nc.mem[40], 512) == 0);
        sim.fault.stuck = true;
        CHECK_INT(duneos_sd_card_read(&card, buf, 40, one ? 1 : 8), 0);
    }
    clean();
}

/* The start has data of its own: the card's register of widths, twice. */
static void test_faults_at_the_start(void)
{
    ready();
    for (int i = 0; i < 3; i++) {
        if (i == 0) sim.fault.silent_card = true;
        if (i == 1) sim.fault.data_crc_at = 1;
        if (i == 2) sim.fault.no_start_at = 1;
        CHECK_INT(duneos_sd_card_init(&card, &native.host, 40000), 0);
        CHECK_INT(card.lines, 4);
        CHECK_INT(card.khz, 40000);
    }
    clean();
}

static void test_a_card_that_refuses(void)
{
    ready();
    nc.protected = true;
    CHECK_INT(duneos_sd_card_write(&card, buf, 5, 8), -EIO);
    CHECK_INT(card.last.status & 0x2000, 0x2000);
    CHECK_INT(card.retries, 0);
    CHECK_INT(duneos_sd_card_read(&card, buf, 5, 8), 0);
    clean();
}

static void test_pulled_out(void)
{
    for (unsigned at = 1; at <= 64; at += 9)
        for (int write = 0; write < 2; write++) {
            ready();
            nc.pull_out_in = at;
            uint64_t t0 = sim.ns;
            int rc = write ? duneos_sd_card_write(&card, buf, 9, 64) : duneos_sd_card_read(&card, buf, 9, 64);
            CHECK_INT(rc, -ENODEV);
            CHECK((sim.ns - t0) / 1000000u < 200u);
            CHECK_INT(duneos_sd_card_status(&card, NULL), -ENODEV);
            /* another one in its place */
            nc.absent = false;
            CHECK_INT(duneos_sd_card_init(&card, &native.host, 20000), 0);
            CHECK_INT(duneos_sd_card_read(&card, buf, 9, 64), 0);
            CHECK(memcmp(buf, nc.mem[9], 64 * 512) == 0);
            clean();
        }
}

/* A card that takes a quarter of a second to store does not keep the other slot waiting. */
static void test_a_busy_card_holds_nobody(void)
{
    ready();
    chip_on = true;
    nc.store_us = 250000;
    hal_longest_us[0] = hal_longest_us[1] = 0;
    fill(buf, 64, 9);
    CHECK_INT(duneos_sd_card_write(&card, buf, 100, 64), 0);
    CHECK(memcmp(buf, nc.mem[100], 64 * 512) == 0);
    CHECK_INT(duneos_sd_card_read(&card, buf, 100, 64), 0);
    printf("a card that stores for 250 ms: %u transfers of the other slot meanwhile; the longest turns: %u and %u us\n",
           chip_moves, (unsigned)hal_longest_us[0], (unsigned)hal_longest_us[1]);
    CHECK(chip_moves > 100);
    CHECK(hal_longest_us[0] <= DUNEOS_SDMMC_SD_TURN_US + nc.access_us);
    CHECK(hal_longest_us[1] <= DUNEOS_SDMMC_CHIP_TURN_US);
    nc.store_us = 5000000;                      /* and one that never ends */
    uint64_t t0 = sim.ns;
    CHECK_INT(duneos_sd_card_write(&card, buf, 100, 64), -ETIMEDOUT);
    CHECK((sim.ns - t0) / 1000000u < 1200u);
    nc.busy_until_ns = 0;
    nc.store_us = 900000;                       /* slow at each part of a write cut in eight */
    duneos_sd_cmd_t w = { .index = 25, .arg = 100, .write = true, .data = elsewhere, .blocks = 64, .blklen = 512 };
    t0 = sim.ns;
    CHECK_INT(native.host.command(&native, &w), -ETIMEDOUT);
    CHECK((sim.ns - t0) / 1000000u <= DUNEOS_SD_NATIVE_PARTS_MS + DUNEOS_SD_NATIVE_BUSY_MS);
    clean();
}

/* Opened for reading, nothing that changes the card leaves the controller, whoever asks. */
static void test_read_only(void)
{
    static uint8_t before[NSECTORS][512];
    insert();
    memcpy(before, nc.mem, sizeof before);
    CHECK_INT(start(DUNEOS_SD_READ_COMMANDS, 4, 20000), 0);
    CHECK_INT(duneos_sd_card_write(&card, buf, 5, 1), -EPERM);
    CHECK_INT(duneos_sd_card_write(&card, buf, 5, 64), -EPERM);
    CHECK_INT(duneos_sd_card_write(&card, elsewhere, 5, 64), -EPERM);
    CHECK_INT(duneos_sd_card_erase(&card, 0, 128), -EPERM);
    for (unsigned i = 0; i < 64; i++) {
        duneos_sdmmc_xfer_t t = { .index = (uint8_t)i, .arg = 0, .answer = DUNEOS_SDMMC_SHORT, .ms = 10 };
        if (!(DUNEOS_SD_READ_COMMANDS >> i & 1u)) CHECK_INT(duneos_hal_sdmmc_transfer(0, &t), -EPERM);
    }
    static const uint8_t change[] = { 4, 11, 20, 23, 24, 25, 26, 27, 28, 29, 32, 33, 38, 42, 56 };
    for (unsigned i = 0; i < sizeof change; i++) CHECK_INT(nc.cmds[change[i]], 0);
    CHECK_INT(duneos_sd_card_read(&card, buf, 5, 64), 0);
    CHECK(memcmp(buf, nc.mem[5], 64 * 512) == 0);
    CHECK(memcmp(before, nc.mem, sizeof before) == 0);
    clean();
}

int main(void)
{
    test_identification();
    test_sectors();
    test_faults_are_repaired();
    test_faults_at_the_start();
    test_a_card_that_refuses();
    test_pulled_out();
    test_a_busy_card_holds_nobody();
    test_read_only();
    return t_report("test_sd_native");
}
