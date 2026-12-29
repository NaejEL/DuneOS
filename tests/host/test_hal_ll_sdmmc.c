/*
 * The transfer engine of the SDMMC controller (arch/riscv32/hal/ll_sdmmc_xfer.h), the shipped file, on a
 * simulated controller with a card on each slot (sdmmc_sim.h).
 */
#include "sdmmc_sim.h"
#include "ll_sdmmc_xfer.h"
#include "tassert.h"

#define SECTORS 256u

static struct {
    uint8_t  mem[SECTORS][512];
    uint32_t lba, gone;
    uint32_t access_us, busy_us;
    unsigned stops;
} card[2];

static int card_command(void *ctx, unsigned index, uint32_t arg, uint32_t r[4])
{
    unsigned c = (unsigned)(uintptr_t)ctx;
    if (index == 12) { card[c].stops++; r[0] = 0x900; return 1; }
    if (index == 0 || index == 63) return 0;
    if (index == 2) { r[0] = 1; r[1] = 2; r[2] = 3; r[3] = 0x03534453; return 2; }
    if (index == 17 || index == 18 || index == 24 || index == 25) card[c].lba = arg;
    card[c].gone = 0;
    r[0] = arg ^ 0xA5A50000u ^ index;
    return 1;
}
static bool card_send(void *ctx, uint8_t *b, unsigned n, uint32_t *wait_us)
{
    unsigned c = (unsigned)(uintptr_t)ctx;
    if (card[c].lba >= SECTORS) return false;
    *wait_us = card[c].gone++ ? 5 : card[c].access_us;
    memcpy(b, card[c].mem[card[c].lba++], n);
    return true;
}
static int card_take(void *ctx, const uint8_t *b, unsigned n, uint32_t *busy_us)
{
    unsigned c = (unsigned)(uintptr_t)ctx;
    memcpy(card[c].mem[card[c].lba++], b, n);
    *busy_us = card[c].busy_us;
    return 0;
}

static ll_sdmmc_t *x = (ll_sdmmc_t *)(void *)sim_ram;
static uint8_t    *buf = sim_ram + 65536, *buf2 = sim_ram + 131072;
static uint32_t    io_said;

static bool env_wait(void *ctx, uint32_t ms)
{
    (void)ctx;
    uint64_t end = sim.ns + ms * 1000000ull;
    while (sim.ns < end && sim_until_interrupt((uint32_t)((end - sim.ns + 999999u) / 1000000u))) {
        uint32_t said = ll_sdmmc_isr(x);
        io_said |= said & ~LL_SDMMC_WOKE;
        if (said & LL_SDMMC_WOKE) return true;
    }
    return false;
}
static const ll_sdmmc_env_t env = { .wait = env_wait, .sync = sim_sync, .now_us = sim_now_us, .relax = sim_relax };

static void begin(void)
{
    sim_start();
    memset(card, 0, sizeof card);
    for (unsigned c = 0; c < 2; c++) {
        sim.card[c] = (sim_card_t){ (void *)(uintptr_t)c, card_command, card_send, card_take };
        for (unsigned l = 0; l < SECTORS; l++)
            for (unsigned i = 0; i < 512; i++) card[c].mem[l][i] = (uint8_t)(l * 7 + i * 3 + c * 91 + (i >> 8));
        card[c].access_us = 300;
    }
    memset(x, 0, sizeof *x);
    x->hw = &sim.hw;
    x->env = &env;
    x->allowed[0] = x->allowed[1] = ~0ull;
    io_said = 0;
    CHECK(ll_sdmmc_init(x));
    CHECK(ll_sdmmc_set_clock(x, 0, 20000));
    CHECK(ll_sdmmc_set_clock(x, 1, 40000));
    ll_sdmmc_set_lines(x, 0, 4);
    ll_sdmmc_set_lines(x, 1, 4);
}

static int plain(unsigned slot, unsigned index, uint32_t arg, unsigned answer, uint32_t *reply)
{
    duneos_sdmmc_xfer_t t = { .index = (uint8_t)index, .arg = arg, .answer = (uint8_t)answer, .ms = 100 };
    int rc = ll_sdmmc_do(x, slot, &t);
    if (reply) *reply = t.reply[0];
    return rc;
}

static int move(unsigned slot, bool write, uint32_t lba, uint8_t *b, unsigned blocks)
{
    duneos_sdmmc_xfer_t t = { .index = (uint8_t)((write ? 24 : 17) + (blocks > 1)), .answer = DUNEOS_SDMMC_SHORT, .write = write,
                              .stop = blocks > 1, .arg = lba, .data = b, .blocks = blocks, .blklen = 512, .ms = 500 };
    return ll_sdmmc_do(x, slot, &t);
}

static void test_clock(void)
{
    begin();
    static const struct { uint32_t ask, get; } k[] = { { 400, 400 }, { 100, 100 }, { 1, 78 }, { 20000, 20000 }, { 25000, 20000 },
                                                       { 39999, 20000 }, { 40000, 40000 }, { 50000, 40000 }, { 26, 78 }, { 3000, 2857 } };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        CHECK(ll_sdmmc_set_clock(x, 0, k[i].ask));
        CHECK_INT(x->khz[0], k[i].get);
        CHECK_INT(sim_khz(0), k[i].get);
        CHECK_INT(sim_khz(1), 40000);               /* the other slot's is its own */
    }
    CHECK(ll_sdmmc_set_clock(x, 0, 0));
    CHECK(!sim.live[0].on && sim.live[1].on);
    CHECK_INT(sim.hw.clk_low_power & 2u, 2);
    CHECK_INT(sim.viol, 0);

    sim.fault.no_reset = true;
    CHECK(!ll_sdmmc_init(x));
}

static void test_commands(void)
{
    begin();
    uint32_t r = 0;
    CHECK_INT(plain(0, 0, 0, DUNEOS_SDMMC_NONE, NULL), 0);
    CHECK_INT(plain(0, 13, 0x1234, DUNEOS_SDMMC_SHORT, &r), 0);
    CHECK_INT(r, 0x1234 ^ 0xA5A50000 ^ 13);
    duneos_sdmmc_xfer_t t = { .index = 2, .answer = DUNEOS_SDMMC_LONG, .ms = 100 };
    CHECK_INT(ll_sdmmc_do(x, 0, &t), 0);
    CHECK_INT(t.reply[3], 0x03534453);
    CHECK_INT(plain(0, 63, 0, DUNEOS_SDMMC_SHORT, NULL), -ENODEV);
    CHECK_INT(plain(1, 13, 5, DUNEOS_SDMMC_SHORT, &r), 0);      /* and the next one is fine */
    sim.fault.reply_crc = true;
    CHECK_INT(plain(0, 13, 0, DUNEOS_SDMMC_SHORT, NULL), -EILSEQ);
    sim.fault.reply_crc = true;
    CHECK_INT(plain(0, 41, 0, DUNEOS_SDMMC_SHORT_PLAIN, NULL), 0);
    CHECK_INT(sim.viol, 0);
}

static void test_what_a_slot_may_not_send(void)
{
    begin();
    x->allowed[0] = 1ull << 13 | 1ull << 17;
    unsigned sent = sim.commands;
    CHECK_INT(move(0, true, 3, buf, 1), -EPERM);
    CHECK_INT(move(0, true, 3, buf, 4), -EPERM);
    CHECK_INT(move(0, false, 3, buf, 4), -EPERM);
    CHECK_INT(plain(0, 38, 0, DUNEOS_SDMMC_SHORT, NULL), -EPERM);
    CHECK_INT(plain(0, 64 + 13, 0, DUNEOS_SDMMC_SHORT, NULL), -EINVAL);
    CHECK_INT(sim.commands, sent);
    CHECK_INT(move(0, false, 3, buf, 1), 0);
    CHECK_INT(move(1, true, 3, buf, 4), 0);
    duneos_sdmmc_xfer_t t = { .index = 17, .answer = DUNEOS_SDMMC_SHORT, .data = buf, .blocks = 65, .blklen = 512, .ms = 10 };
    CHECK_INT(ll_sdmmc_do(x, 0, &t), -EINVAL);
    t.blocks = 1u << 31; t.blklen = 512;
    CHECK_INT(ll_sdmmc_do(x, 0, &t), -EINVAL);
    CHECK_INT(sim.viol, 0);
}

static void test_data(void)
{
    static const unsigned blocks[] = { 1, 2, 7, 8, 9, 63, 64 };
    begin();
    for (unsigned slot = 0; slot < 2; slot++)
        for (unsigned i = 0; i < sizeof blocks / sizeof blocks[0]; i++) {
            unsigned n = blocks[i], stops = card[slot].stops;
            memset(buf, 0x77, 65536);
            CHECK_INT(move(slot, false, 100 + i, buf, n), 0);
            CHECK(memcmp(buf, card[slot].mem[100 + i], n * 512) == 0);
            CHECK_INT(buf[n * 512], 0x77);
            CHECK_INT(card[slot].stops - stops, n > 1);
            for (unsigned k = 0; k < n * 512; k++) buf2[k] = (uint8_t)(k * 13 + i + slot);
            CHECK_INT(move(slot, true, 3 + i, buf2, n), 0);
            CHECK(memcmp(buf2, card[slot].mem[3 + i], n * 512) == 0);
        }
    CHECK_INT(sim.viol, 0);
}

/* The cache is what a wrong byte would come from: with no maintenance the data must be wrong here. */
static void no_sync(void *ctx, void *p, size_t n, bool to_dma)
{
    if (to_dma && p == (void *)x->desc) sim_sync(ctx, p, n, to_dma);
}
static void test_the_simulation_sees_a_forgotten_cache(void)
{
    begin();
    ll_sdmmc_env_t blind = env;
    blind.sync = no_sync;
    x->env = &blind;
    CHECK_INT(move(0, false, 9, buf, 4), 0);
    CHECK(memcmp(buf, card[0].mem[9], 4 * 512) != 0);
    memset(buf2, 0x5A, 512);
    CHECK_INT(move(0, true, 9, buf2, 1), 0);
    CHECK(memcmp(buf2, card[0].mem[9], 512) != 0);
}

static void test_the_slots_do_not_disturb_each_other(void)
{
    begin();
    unsigned updates = sim.clock_updates;
    for (unsigned i = 0; i < 50; i++) {
        CHECK_INT(move(0, i & 1, i, buf, 1 + i % 64), 0);
        CHECK_INT(plain(1, 13, 0, DUNEOS_SDMMC_SHORT, NULL), 0);
        CHECK_INT(move(1, !(i & 1), i, buf2, 1 + (i * 5) % 8), 0);
    }
    CHECK_INT(sim.clock_updates, updates);          /* no clock register written */
    CHECK_INT(sim.viol, 0);
}

static void after_a_fault(const char *what)
{
    int rc = plain(0, 12, 0, DUNEOS_SDMMC_SHORT, NULL), rd = move(0, false, 20, buf, 8);
    if (rc != 0 || rd != 0) fprintf(stderr, "  after %s: %d, %d\n", what, rc, rd);
    CHECK_INT(rc, 0);
    CHECK_INT(rd, 0);
    CHECK(memcmp(buf, card[0].mem[20], 8 * 512) == 0);
    CHECK_INT(move(1, false, 21, buf2, 8), 0);
    CHECK(memcmp(buf2, card[1].mem[21], 8 * 512) == 0);
}

static void test_faults(void)
{
    begin();
    for (int b = 1; b <= 8; b++) {
        sim.fault.data_crc_at = b;
        CHECK_INT(move(0, false, 30, buf, 8), -EILSEQ);
        after_a_fault("a bad CRC in a read");
        sim.fault.data_crc_at = b;
        CHECK_INT(move(0, true, 30, buf, 8), -EILSEQ);
        after_a_fault("a refused block");
        sim.fault.no_start_at = b;
        CHECK_INT(move(0, false, 30, buf, 8), -EILSEQ);
        after_a_fault("no start bit");
    }
    uint64_t t0 = sim.ns;
    sim.fault.silent_card = true;
    CHECK_INT(move(0, false, 30, buf, 8), -ETIMEDOUT);
    CHECK((sim.ns - t0) / 1000000u <= LL_SDMMC_DATA_MS + 2u);
    after_a_fault("a card that sends nothing");

    sim.fault.reply_crc = true;
    CHECK_INT(move(0, false, 30, buf, 8), -EILSEQ);
    after_a_fault("a bad answer to a data command");

    t0 = sim.ns;
    sim.fault.stuck = true;                         /* the controller takes no command */
    CHECK_INT(move(0, false, 30, buf, 8), -ETIMEDOUT);
    CHECK((sim.ns - t0) / 1000000u < 50u);
    after_a_fault("a stuck controller");

    card[0].access_us = 99000;                      /* the slowest card there may be */
    CHECK_INT(move(0, false, 30, buf, 1), 0);
    CHECK_INT(sim.viol, 0);
}

/* The bound of one slot's wait: the longest transfer of the other. */
static void test_how_long_a_slot_holds_the_controller(void)
{
    begin();
    uint64_t t0 = sim.ns;
    CHECK_INT(move(0, false, 0, buf, 64), 0);
    uint32_t sd = (uint32_t)((sim.ns - t0) / 1000u) - card[0].access_us;
    t0 = sim.ns;
    card[1].access_us = 5;
    CHECK_INT(move(1, false, 0, buf, 8), 0);
    uint32_t chip = (uint32_t)((sim.ns - t0) / 1000u);
    printf("one turn: SD, 64 sectors at 20 MHz: %u us and the card's access time; companion, 4 KB at 40 MHz: %u us\n",
           (unsigned)sd, (unsigned)chip);
    CHECK(sd <= DUNEOS_SDMMC_SD_TURN_US);
    CHECK(chip <= DUNEOS_SDMMC_CHIP_TURN_US);

    /* A card that stores for 250 ms after the last block: the other slot, and its own status, go on. */
    card[0].busy_us = 0;
    CHECK_INT(move(0, true, 0, buf, 63), 0);
    card[0].busy_us = 250000;
    CHECK_INT(move(0, true, 63, buf, 1), 0);
    t0 = sim.ns;
    CHECK_INT(plain(0, 13, 0, DUNEOS_SDMMC_SHORT, NULL), 0);
    CHECK_INT(move(1, false, 0, buf2, 8), 0);
    CHECK((sim.ns - t0) / 1000u <= 2u * DUNEOS_SDMMC_CHIP_TURN_US);

    /* If the controller counts a busy card as its data path, at least the status gets through. */
    sim.busy_holds_path = true;
    CHECK_INT(move(0, true, 63, buf, 1), 0);
    t0 = sim.ns;
    CHECK_INT(plain(0, 13, 0, DUNEOS_SDMMC_SHORT, NULL), 0);
    CHECK_INT(plain(1, 13, 0, DUNEOS_SDMMC_SHORT, NULL), 0);
    CHECK((sim.ns - t0) / 1000u <= 50u);
    CHECK_INT(sim.viol, 0);
}

static void test_the_cards_interrupt(void)
{
    begin();
    sim.irq_line[1] = true;
    CHECK_INT(move(0, false, 0, buf, 1), 0);
    CHECK_INT(io_said, 0);                          /* not armed */
    ll_sdmmc_io_arm(x, 1, true);
    CHECK_INT(move(0, false, 0, buf, 64), 0);       /* during the other slot's transfer */
    CHECK_INT(io_said, 4);
    io_said = 0;
    CHECK_INT(move(0, false, 0, buf, 64), 0);
    CHECK_INT(io_said, 0);                          /* once per arm, though the line is still low */
    ll_sdmmc_io_arm(x, 1, true);
    ll_sdmmc_io_arm(x, 1, false);
    CHECK_INT(move(1, false, 0, buf, 8), 0);
    CHECK_INT(io_said, 0);
    CHECK_INT(sim.viol, 0);
}

int main(void)
{
    test_clock();
    test_commands();
    test_what_a_slot_may_not_send();
    test_data();
    test_the_simulation_sees_a_forgotten_cache();
    test_the_slots_do_not_disturb_each_other();
    test_faults();
    test_how_long_a_slot_holds_the_controller();
    test_the_cards_interrupt();
    return t_report("test_hal_ll_sdmmc");
}
