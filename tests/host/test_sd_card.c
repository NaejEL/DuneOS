/*
 * The SD card protocol (sd_card.c) over its SPI framing (sd_spi.c), the shipped sources, against a
 * simulated card (sd_card_sim.h). What must hold whatever the card does: an operation ends within
 * its bound, one that says 0 moved the right bytes, one that fails left each sector whole, and a
 * card that is still there is usable afterwards.
 */
#include <stdio.h>

#include "duneos/sd_card.h"
#include "duneos/sd_spi.h"
#include "sd_card_sim.h"
#include "tassert.h"

static sim_t sim;
static duneos_sd_spi_t spi;
static duneos_sd_card_t card;
static int locks, lock_errors;
static uint64_t longest_command_us, longest_hold_us, held_since;
static uint8_t a[256 * 512], b[256 * 512];

static int h_begin(void *ctx) { (void)ctx; if (locks++) lock_errors++; held_since = sim_us(&sim); return 0; }
static void h_end(void *ctx)
{
    (void)ctx;
    if (--locks) lock_errors++;
    uint64_t us = sim_us(&sim) - held_since;
    if (us > longest_hold_us) longest_hold_us = us;
}
static int h_command(void *ctx, duneos_sd_cmd_t *c)
{
    (void)ctx;
    if (!locks) lock_errors++;
    uint64_t t0 = sim_us(&sim);
    int rc = duneos_sd_spi_command(&spi, c);
    if (sim.selected) lock_errors++;
    if (sim_us(&sim) - t0 > longest_command_us) longest_command_us = sim_us(&sim) - t0;
    return rc;
}
static int h_khz(void *ctx, uint32_t khz) { (void)ctx; sim.khz = khz; return (int)khz; }
static uint32_t h_now(void *ctx) { (void)ctx; return sim_now_us(&sim) / 1000u; }
static void h_sleep(void *ctx, uint32_t ms) { (void)ctx; sim_sleep(&sim, ms); }

static const duneos_sd_host_t host = { NULL, h_begin, h_end, h_command, h_khz, h_now, h_sleep, NULL, 1 };
static const duneos_sd_spi_io_t io = { &sim, sim_xfer, sim_select, sim_now_us, sim_sleep };

typedef enum { SDHC, SDSC, V1 } flavour_t;

static void insert(flavour_t f)
{
    sim_reset(&sim);
    sim.present = true;
    sim.high_capacity = f == SDHC;
    sim.version1 = f == V1;
    sim.r1_delay = 1;
    sim.access_us = 200;
    sim.gap_us = 5;
    sim.busy_us = 30;
    sim.init_us = 20000;
    sim.khz = 400;
    sim.pull_out_in = sim.cut_xfer_in = -1;
    sim.seed = 1;
    duneos_sd_spi_init(&spi, &io);
    longest_command_us = longest_hold_us = 0;
}

static int start(flavour_t f)
{
    insert(f);
    return duneos_sd_card_init(&card, &host, 20000);
}

static void fill(uint8_t *p, size_t n, unsigned seed)
{
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)(seed + i * 13 + (i >> 9) * 5);
}

static bool on_card(const uint8_t *p, uint32_t lba, uint32_t n)
{
    return memcmp(sim.mem[lba], p, n * 512u) == 0;
}

/* Everything a healthy card must be able to do, after whatever happened to it. */
static void usable(uint32_t lba)
{
    fill(a, 3 * 512, lba + 1);
    CHECK_INT(duneos_sd_card_write(&card, a, lba, 3), 0);
    CHECK(on_card(a, lba, 3));
    CHECK_INT(duneos_sd_card_write(&card, a, lba + 5, 1), 0);
    CHECK_INT(duneos_sd_card_read(&card, b, lba, 3), 0);
    CHECK(memcmp(a, b, 3 * 512) == 0);
}

static void clean(void)
{
    CHECK_INT(sim.viol, 0);
    CHECK_INT(locks, 0);
    CHECK_INT(lock_errors, 0);
    lock_errors = 0;
    CHECK(longest_command_us <= DUNEOS_SD_SPI_TOTAL_MS * 1000u + 5000u);
}

static void test_crcs(void)
{
    static const uint8_t cmd0[5] = { 0x40 }, cmd8[5] = { 0x48, 0, 0, 1, 0xAA };
    CHECK_INT(duneos_sd_crc7(cmd0, 5), 0x4A);
    CHECK_INT(duneos_sd_crc7(cmd8, 5), 0x43);
    memset(a, 0xFF, 512);
    CHECK_INT(duneos_sd_crc16(a, 512), 0x7FA1);
    for (unsigned s = 0; s < 40; s++) {
        fill(a, 512, s);
        CHECK_INT(duneos_sd_crc16(a, 512), sim_crc16(a, 512));
        CHECK_INT(duneos_sd_crc7(a, 5), sim_crc7(a, 5));
    }
}

static void test_flavours(void)
{
    for (int f = SDHC; f <= V1; f++) {
        for (unsigned delay = 0; delay < 8; delay++) {
            insert((flavour_t)f);
            sim.r1_delay = delay;
            CHECK_INT(duneos_sd_card_init(&card, &host, 20000), 0);
            CHECK_INT(card.sectors, SIM_SECTORS);
            CHECK_INT(card.high_capacity, f == SDHC);
            CHECK_INT(card.khz, 20000);
            CHECK_STR(card.name, "SIM42");
            CHECK(sim.crc_on);
            CHECK_INT(card.erase_unit, f == SDHC ? 1 : 32);

            CHECK_INT(duneos_sd_card_read(&card, b, 100, 200), 0);
            CHECK(on_card(b, 100, 200));
            CHECK_INT(duneos_sd_card_read(&card, b, SIM_SECTORS - 1, 1), 0);
            CHECK(on_card(b, SIM_SECTORS - 1, 1));
            CHECK_INT(duneos_sd_card_read(&card, b, SIM_SECTORS - 64, 64), 0);
            CHECK_INT(duneos_sd_card_read(&card, b, SIM_SECTORS, 1), -EINVAL);
            CHECK_INT(duneos_sd_card_write(&card, b, SIM_SECTORS - 1, 2), -EINVAL);
            fill(a, 200 * 512, 9);
            CHECK_INT(duneos_sd_card_write(&card, a, 300, 200), 0);
            CHECK(on_card(a, 300, 200));
            usable(1000);
            CHECK_INT(card.retries, 0);
            CHECK_INT(spi.recoveries, 0);
            clean();
        }
    }
}

static void test_speed(void)
{
    insert(SDHC);
    CHECK_INT(duneos_sd_card_init(&card, &host, 40000), 0);
    CHECK_INT(card.khz, 25000);
    insert(SDHC);
    sim.can_high_speed = true;
    CHECK_INT(duneos_sd_card_init(&card, &host, 40000), 0);
    CHECK_INT(card.khz, 40000);
    CHECK(sim.high_speed);
    usable(10);
    clean();
}

static void test_nobody(void)
{
    for (int low = 0; low < 2; low++) {
        insert(SDHC);
        sim.present = false;
        sim.no_pullup = low;
        CHECK(duneos_sd_card_init(&card, &host, 20000) < 0);
        CHECK(sim_us(&sim) < 1000000);
        clean();
    }
    insert(SDHC);
    sim.init_us = 60000000;                       /* never ready */
    CHECK_INT(duneos_sd_card_init(&card, &host, 20000), -ETIMEDOUT);
    CHECK(sim_us(&sim) < 3000000);
    clean();
}

static void test_register_read_again(void)
{
    insert(SDHC);
    sim.truncate = 1;
    CHECK_INT(duneos_sd_card_init(&card, &host, 20000), 0);
    usable(10);
    clean();
    insert(SDHC);
    sim.truncate = 100;
    CHECK(duneos_sd_card_init(&card, &host, 20000) < 0);
    clean();
}

/* A slow card is waited for asleep: the driver looks at the line a few times a millisecond at
 * most. */
static void test_slow(void)
{
    CHECK_INT(start(SDHC), 0);
    sim.busy_us = 2000;
    sim.long_busy_us = 260000;
    sim.access_us = 90000;
    fill(a, 64 * 512, 3);
    uint64_t t0 = sim_us(&sim), x0 = sim.xfers, s0 = sim.slept_ms;
    CHECK_INT(duneos_sd_card_write(&card, a, 0, 64), 0);
    CHECK(on_card(a, 0, 64));
    uint64_t us = sim_us(&sim) - t0;
    CHECK(us > 1000000);
    CHECK((sim.slept_ms - s0) * 1000 > us * 8 / 10);
    CHECK(sim.xfers - x0 < 64 * 100 + us / 500);
    t0 = sim_us(&sim); s0 = sim.slept_ms;
    CHECK_INT(duneos_sd_card_read(&card, b, 0, 64), 0);
    CHECK(memcmp(a, b, 64 * 512) == 0);
    CHECK(sim.slept_ms - s0 >= 80);
    CHECK_INT(card.retries, 0);
    clean();
}

/* The wait for a sector sleeps the time the card has been taking, and no tick more. */
static void test_steady_access(void)
{
    static const uint32_t access[] = { 200, 900, 1700, 2600, 5300 };
    for (unsigned k = 0; k < 5; k++) {
        CHECK_INT(start(SDHC), 0);
        sim.access_us = access[k];
        for (unsigned i = 0; i < 10; i++) CHECK_INT(duneos_sd_card_read(&card, b, i * 7, 1), 0);
        uint64_t t0 = sim_us(&sim), s0 = sim.slept_ms;
        for (unsigned i = 0; i < 100; i++) CHECK_INT(duneos_sd_card_read(&card, b, i * 7, 1), 0);
        uint64_t each = (sim_us(&sim) - t0) / 100;
        CHECK(each < access[k] + 210 + 120);
        CHECK((sim.slept_ms - s0) * 10 + 900 >= access[k] - access[k] % 1000);
        sim.busy_us = access[k];                  /* the same for storing */
        for (unsigned i = 0; i < 10; i++) CHECK_INT(duneos_sd_card_write(&card, a, i * 7, 1), 0);
        t0 = sim_us(&sim), s0 = sim.slept_ms;
        for (unsigned i = 0; i < 100; i++) CHECK_INT(duneos_sd_card_write(&card, a, i * 7, 1), 0);
        CHECK((sim_us(&sim) - t0) / 100 < access[k] + 210 + 150);
        CHECK((sim.slept_ms - s0) * 10 + 900 >= access[k] - access[k] % 1000);
        sim.access_us = 90000;                    /* one stall is not a habit */
        CHECK_INT(duneos_sd_card_read(&card, b, 3, 1), 0);
        sim.access_us = access[k];
        t0 = sim_us(&sim);
        CHECK_INT(duneos_sd_card_read(&card, b, 3, 1), 0);
        CHECK(sim_us(&sim) - t0 < access[k] + 210 + 120 + 1000);
        sim.access_us = 300;                      /* and it follows a card that gets faster */
        for (unsigned i = 0; i < 30; i++) CHECK_INT(duneos_sd_card_read(&card, b, i * 7, 1), 0);
        t0 = sim_us(&sim);
        for (unsigned i = 0; i < 20; i++) CHECK_INT(duneos_sd_card_read(&card, b, i * 7, 1), 0);
        CHECK((sim_us(&sim) - t0) / 20 < 300 + 210 + 120 + 300);
        clean();
    }
}

/* Busy for longer than anything is allowed to be. */
static void test_stuck_busy(void)
{
    CHECK_INT(start(SDHC), 0);
    sim.busy_us = 30000000;
    fill(a, 8 * 512, 3);
    uint64_t t0 = sim_us(&sim);
    CHECK_INT(duneos_sd_card_write(&card, a, 0, 8), -ETIMEDOUT);
    CHECK(sim_us(&sim) - t0 < 3000000);
    t0 = sim_us(&sim);
    CHECK_INT(duneos_sd_card_read(&card, b, 0, 1), -ETIMEDOUT);
    CHECK(sim_us(&sim) - t0 < 500000);            /* the next ones do not each wait two seconds */
    clean();
    sim.busy_us = 30;
    sim_sleep(&sim, 40000);
    usable(500);
    clean();
}

/* The controller gives up at every possible byte of a write: the card may be inside the block, or
 * storing one. Afterwards each sector is whole, and the same write goes through. */
static void test_transfer_cut_in_a_write(void)
{
    static const uint32_t busy[] = { 30, 3000, 400000 };
    for (unsigned k = 0; k < 3; k++) {
        for (unsigned n = 1; n <= 3; n += 2) {
            for (long at = 0; at < (long)n * 530 + 60; at += k == 0 ? 1 : 23) {
                CHECK_INT(start(at & 1 ? SDHC : SDSC), 0);
                static uint8_t old[3 * 512];
                memcpy(old, sim.mem[40], sizeof old);
                sim.busy_us = busy[k];
                fill(a, n * 512, 77);
                sim.cut_xfer_in = at;
                uint64_t t0 = sim_us(&sim);
                int rc = duneos_sd_card_write(&card, a, 40, n);
                CHECK(sim_us(&sim) - t0 < 9000000);
                for (unsigned i = 0; i < n; i++)
                    CHECK(on_card(a + i * 512, 40 + i, 1) || on_card(old + i * 512, 40 + i, 1));
                if (rc == 0) CHECK(on_card(a, 40, n));
                CHECK_INT(rc, 0);
                sim.busy_us = 30;
                usable(900);
                clean();
            }
        }
    }
}

static void test_transfer_cut_in_a_read(void)
{
    for (unsigned n = 1; n <= 3; n += 2) {
        for (long at = 0; at < (long)n * 530 + 60; at++) {
            CHECK_INT(start(SDHC), 0);
            sim.cut_xfer_in = at;
            CHECK_INT(duneos_sd_card_read(&card, b, 40, n), 0);
            CHECK(on_card(b, 40, n));
            usable(900);
            clean();
        }
    }
}

/* Pulled out at every byte of a write, then put back: an error in bounded time, the sectors whole,
 * errors until the card is identified again, and then a card that works. */
static void test_pulled_out(void)
{
    for (int low = 0; low < 2; low++) {
        for (long at = 0; at < 3 * 530; at += 11) {
            CHECK_INT(start(SDHC), 0);
            static uint8_t old[3 * 512];
            memcpy(old, sim.mem[40], sizeof old);
            sim.no_pullup = low;
            fill(a, 3 * 512, 77);
            sim.pull_out_in = at;
            uint64_t t0 = sim_us(&sim);
            int rc = duneos_sd_card_write(&card, a, 40, 3);
            CHECK(rc < 0);
            CHECK(sim_us(&sim) - t0 < (low ? 5000000u : 20000u));
            for (unsigned i = 0; i < 3; i++)
                CHECK(on_card(a + i * 512, 40 + i, 1) || on_card(old + i * 512, 40 + i, 1));
            t0 = sim_us(&sim);
            CHECK(duneos_sd_card_read(&card, b, 0, 1) < 0);
            CHECK(sim_us(&sim) - t0 < 500000);

            sim.present = true;
            CHECK(duneos_sd_card_read(&card, b, 0, 1) < 0);
            CHECK(duneos_sd_card_write(&card, a, 0, 1) < 0);
            duneos_sd_spi_init(&spi, &io);
            CHECK_INT(duneos_sd_card_init(&card, &host, 20000), 0);
            usable(900);
            clean();
        }
    }
    /* Its supply dipped: it answers, and has forgotten its initialisation. */
    CHECK_INT(start(SDHC), 0);
    sim.idle = true;
    sim.ready = sim.crc_on = false;
    CHECK_INT(duneos_sd_card_status(&card, NULL), -ENODEV);
    CHECK_INT(duneos_sd_card_write(&card, a, 40, 3), -ENODEV);
    clean();

    CHECK_INT(start(SDHC), 0);
    sim.pull_out_in = 5000;
    CHECK(duneos_sd_card_read(&card, b, 0, 200) < 0);
    clean();
}

/* A card that takes the block and says only in its status that it did not store it. */
static void test_refused_writes(void)
{
    fill(a, 4 * 512, 5);
    CHECK_INT(start(SDHC), 0);
    sim.refuse_silently = 1000;
    sim.refuse_status = 0x2000;
    CHECK_INT(duneos_sd_card_write(&card, a, 40, 4), -EIO);
    CHECK_INT(card.last.cmd, 25);
    CHECK_INT(card.last.status, 0x2000);
    CHECK_INT(card.last.arg, 40);
    CHECK_INT(card.retries, 0);                   /* write protection does not go away */
    CHECK_INT(duneos_sd_card_write(&card, a, 40, 1), -EIO);
    CHECK_INT(card.last.cmd, 24);
    clean();

    CHECK_INT(start(SDHC), 0);
    sim.refuse_silently = 1;
    sim.refuse_status = 0x0400;                   /* a general error, once */
    CHECK_INT(duneos_sd_card_write(&card, a, 40, 4), 0);
    CHECK(on_card(a, 40, 4));
    CHECK_INT(card.retries, 1);
    clean();

    CHECK_INT(start(SDHC), 0);
    sim.refuse_block = 1;
    sim.refuse_status = 0x0400;
    CHECK_INT(duneos_sd_card_write(&card, a, 40, 4), 0);
    CHECK(on_card(a, 40, 4));
    clean();

    CHECK_INT(start(SDHC), 0);
    sim.refuse_block = 1000;
    sim.refuse_status = 0x0400;
    CHECK_INT(duneos_sd_card_write(&card, a, 40, 4), -EIO);
    CHECK_INT(card.last.status, 0x0400);
    clean();
}

/* A bad line: whatever is flipped, an operation that says 0 is right, one that fails left whole
 * sectors, and none takes longer than its bound. */
static void test_noise(void)
{
    static const unsigned rates[] = { 3000, 20000, 100000 };
    unsigned good[3] = { 0 }, bad[3] = { 0 };
    static uint8_t old[24 * 512];
    for (unsigned r = 0; r < 3; r++) {
        for (unsigned seed = 1; seed <= 30; seed++) {
            CHECK_INT(start(seed & 1 ? SDHC : SDSC), 0);
            sim.seed = seed * 7919;
            sim.noise = rates[r];
            sim.noise_on = true;
            for (unsigned op = 0; op < 20; op++) {
                uint32_t lba = sim_rand(&sim) % 4000, n = 1 + sim_rand(&sim) % 24;
                uint64_t t0 = sim_us(&sim);
                int rc;
                if (op & 1) {
                    memcpy(old, sim.mem[lba], n * 512);
                    fill(a, n * 512, seed + op);
                    rc = duneos_sd_card_write(&card, a, lba, n);
                    for (unsigned i = 0; i < n; i++)
                        CHECK(on_card(a + i * 512, lba + i, 1) || on_card(old + i * 512, lba + i, 1));
                    if (rc == 0) CHECK(on_card(a, lba, n));
                } else {
                    rc = duneos_sd_card_read(&card, b, lba, n);
                    if (rc == 0) CHECK(on_card(b, lba, n));
                }
                *(rc == 0 ? &good[r] : &bad[r]) += 1;
                CHECK(sim_us(&sim) - t0 < 10000000);
            }
            sim.noise_on = false;
            sim_sleep(&sim, 1000);
            (void)duneos_sd_card_status(&card, NULL);
            usable(900);
            clean();
        }
    }
    printf("  noise: %u/%u, %u/%u, %u/%u operations went through\n", good[0], good[0] + bad[0], good[1],
           good[1] + bad[1], good[2], good[2] + bad[2]);
    CHECK(good[2] >= 595);
    CHECK(good[1] >= 550);
}

static void test_erase(void)
{
    static const uint8_t zero[512];
    CHECK_INT(start(SDHC), 0);
    uint8_t before[512], after[512];
    memcpy(before, sim.mem[99], 512);
    memcpy(after, sim.mem[102], 512);
    CHECK_INT(duneos_sd_card_erase(&card, 100, 2), 0);
    CHECK(memcmp(sim.mem[100], zero, 512) == 0 && memcmp(sim.mem[101], zero, 512) == 0);
    CHECK(memcmp(sim.mem[99], before, 512) == 0 && memcmp(sim.mem[102], after, 512) == 0);
    CHECK_INT(duneos_sd_card_erase(&card, SIM_SECTORS - 1, 2), -EINVAL);

    /* This card erases 32 sectors at a time: a range that is not made of whole units is refused. */
    CHECK_INT(start(SDSC), 0);
    memcpy(before, sim.mem[96], 512);
    CHECK_INT(duneos_sd_card_erase(&card, 100, 2), -EINVAL);
    CHECK_INT(duneos_sd_card_erase(&card, 96, 33), -EINVAL);
    CHECK(memcmp(sim.mem[96], before, 512) == 0);
    CHECK_INT(sim.cmds[38], 0);
    CHECK_INT(duneos_sd_card_erase(&card, 96, 32), 0);
    CHECK(memcmp(sim.mem[127], zero, 512) == 0);
    clean();
}

/* Sectors for a high-capacity card, bytes for a small one, up to the last sector of either. */
static uint32_t asked;
static int note_command(void *ctx, duneos_sd_cmd_t *c)
{
    (void)ctx;
    if (c->index != 13) asked = c->arg;
    c->r1 = 0;
    c->done = c->blocks;
    return 0;
}

static void test_addresses(void)
{
    static const duneos_sd_host_t noting = { NULL, h_begin, h_end, note_command, h_khz, h_now, h_sleep, NULL, 1 };
    duneos_sd_card_t big = { .host = &noting, .high_capacity = true, .sectors = 124735488 };
    duneos_sd_card_t small = { .host = &noting, .sectors = 4194304 };
    CHECK_INT(duneos_sd_card_read(&big, b, 32768, 8), 0);
    CHECK_INT(asked, 32768);
    CHECK_INT(duneos_sd_card_write(&big, a, 124735487, 1), 0);
    CHECK_INT(asked, 124735487);
    CHECK_INT(duneos_sd_card_read(&small, b, 32768, 8), 0);
    CHECK_INT(asked, 32768 * 512);
    CHECK_INT(duneos_sd_card_read(&small, b, 4194303, 1), 0);
    CHECK(asked == 4194303u * 512u);
}

static void test_csd(void)
{
    uint64_t n = 0;
    static const uint8_t big[16] = { 0x40, 0x0E, 0, 0x32, 0x5B, 0x59, 0, 0, 0xED, 0xC8, 0x7F, 0x80 };
    CHECK_INT(duneos_sd_csd_sectors(big, &n), 0);
    CHECK_INT(n, 62333952);                       /* a 32 GB card */
    static const uint8_t two_gb[16] = { 0, 0x26, 0, 0x32, 0x5F, 0x5A, 0x83, 0xAE, 0xFE, 0xFB, 0xCF, 0xFF };
    CHECK_INT(duneos_sd_csd_sectors(two_gb, &n), 0);
    CHECK_INT(n, (0x3u << 10 | 0xAEu << 2 | 3u) * 0ULL + (uint64_t)(0xEBB + 1) * 512 * 2);
    static const uint8_t uc[16] = { 0x80 };
    CHECK_INT(duneos_sd_csd_sectors(uc, &n), -EOPNOTSUPP);
}

int main(void)
{
    test_crcs();
    test_csd();
    test_addresses();
    test_flavours();
    test_speed();
    test_nobody();
    test_register_read_again();
    test_slow();
    test_steady_access();
    test_stuck_busy();
    test_transfer_cut_in_a_write();
    test_transfer_cut_in_a_read();
    test_pulled_out();
    test_refused_writes();
    test_noise();
    test_erase();
    return t_report("test_sd_card");
}
