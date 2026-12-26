/*
 * SD-WAKE-01: the recovery sequence of kernel/duneos_kernel/src/sd_wake.c, from the
 * shipped source, against a fake SPI-mode card that is stuck in each state a reset
 * can leave it in. The fake checks the block CRC16 (CMD59 on, as sdmmc_card_init
 * leaves every card DuneOS mounts) and keeps a sector, so a block completed with
 * filler is seen to be rejected and the old content to stay.
 */
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "duneos/sd_wake.h"
#include "tassert.h"

typedef enum { S_UNDRIVEN, S_IDLE, S_READ, S_MREAD, S_WTOKEN, S_WDATA, S_MWAIT, S_BUSY, S_ABSENT, S_DEAD } st_t;

#define OLD 0x5A

typedef struct {
    st_t     st;
    unsigned rem;        /* S_READ: bytes left; S_WDATA: bytes still wanted; S_BUSY: busy bytes left */
    bool     multi;      /* S_WDATA: a CMD25 block */
    bool     crc_on;
    bool     miss_first_cmd0;
    st_t     after;
    uint8_t  q[4];
    int      qn;
    uint8_t  cmd[6];
    int      cmdn;
    uint8_t  sector[512];
    uint8_t  buf[514];
    unsigned bufn;
    bool     reset_seen;
    uint8_t  undriven_level; /* S_UNDRIVEN: the byte an undriven line reads (0x00 or 0xFF) until the first CMD0 */
    unsigned lead;       /* S_BUSY: 0xFF bytes before the line goes low (a card late to pull it) */
    unsigned token_as_data;
    unsigned stored, rejected, cmd0_in_busy, data_bytes_taken, cs_low_bytes, cs_high_bytes;
} card_t;

static uint16_t crc16(const uint8_t *d, size_t n)
{
    uint16_t c = 0;
    for (size_t i = 0; i < n; i++) {
        c ^= (uint16_t)(d[i] << 8);
        for (int b = 0; b < 8; b++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

static card_t mk(st_t st)
{
    card_t c = { .st = st, .crc_on = true };
    memset(c.sector, OLD, sizeof c.sector);
    return c;
}

static card_t cs(st_t st, unsigned rem, st_t after)
{
    card_t c = mk(st);
    c.rem = rem;
    c.after = after;
    return c;
}

static card_t cut_write(unsigned got, bool multi, bool crc_on)
{
    card_t c = mk(S_WDATA);
    c.multi = multi;
    c.crc_on = crc_on;
    c.bufn = got;
    memset(c.buf, 0xA1, got);
    c.rem = 514 - got;
    return c;
}

static void push(card_t *c, uint8_t b) { c->q[c->qn++] = b; }
static uint8_t pop(card_t *c) { uint8_t b = c->q[0]; memmove(c->q, c->q + 1, --c->qn); return b; }

static void cmd_done(card_t *c)
{
    unsigned idx = c->cmd[0] & 0x3Fu;
    if (c->st == S_IDLE) {
        push(c, 0xFF);
        if (idx == 0) {
            if (c->miss_first_cmd0) { c->miss_first_cmd0 = false; c->qn = 0; return; }
            c->reset_seen = true;
            push(c, 0x01);
        } else push(c, 0x05);
    } else if (c->st == S_MREAD && idx == 12) {
        c->st = S_IDLE;
        push(c, 0xFF);
        push(c, 0x00);
    }
}

static uint8_t card_byte(card_t *c, uint8_t in)
{
    if (c->st == S_UNDRIVEN) {
        if (in == 0x40) { c->st = S_IDLE; c->reset_seen = true; push(c, 0xFF); push(c, 0x01); c->cmdn = 1; c->cmd[0] = in; }
        return c->undriven_level;
    }
    if (c->st == S_ABSENT) return 0xFF;
    if (c->st == S_DEAD) return 0x00;

    if (c->st == S_IDLE || c->st == S_READ || c->st == S_MREAD) {
        if (c->cmdn == 0 && (in & 0xC0u) == 0x40u) c->cmd[c->cmdn++] = in;
        else if (c->cmdn > 0) {
            c->cmd[c->cmdn++] = in;
            if (c->cmdn == 6) { c->cmdn = 0; cmd_done(c); }
        }
    }

    switch (c->st) {
    case S_IDLE:
        return c->qn ? pop(c) : 0xFF;
    case S_READ:
        if (c->rem == 0) { c->st = S_IDLE; return 0xFF; }
        if (--c->rem == 0) c->st = S_IDLE;
        return 0xA5;
    case S_MREAD:
        return c->qn ? pop(c) : 0xA5;
    case S_WTOKEN:
        if (in == 0xFE) { c->st = S_WDATA; c->rem = 514; c->bufn = 0; c->multi = false; }
        return 0xFF;
    case S_WDATA:
        c->data_bytes_taken++;
        if (in == 0xFE) c->token_as_data++;
        if (c->bufn < sizeof c->buf) c->buf[c->bufn++] = in;
        if (--c->rem) return 0xFF;
        if (c->crc_on && crc16(c->buf, 512) != (uint16_t)(c->buf[512] << 8 | c->buf[513])) {
            c->rejected++;
            c->st = c->multi ? S_MWAIT : S_IDLE;
            return 0xEB;
        }
        memcpy(c->sector, c->buf, 512);
        c->stored++;
        c->st = S_BUSY; c->rem = 100; c->after = c->multi ? S_MWAIT : S_IDLE;
        return 0xE5;
    case S_MWAIT:
        if (in == 0xFD) { c->st = S_BUSY; c->rem = 50; c->after = S_IDLE; }
        else if (in == 0xFC) { c->st = S_WDATA; c->rem = 514; c->bufn = 0; c->multi = true; }
        return 0xFF;
    case S_BUSY:
        if (in == 0x40) c->cmd0_in_busy++;
        if (c->lead) { c->lead--; return 0xFF; }
        if (c->rem == 0) { c->st = c->after; return 0xFF; }
        if (--c->rem == 0) c->st = c->after;
        return 0x00;
    default:
        return 0xFF;
    }
}

static int f_clocks(void *ctx, size_t n) { ((card_t *)ctx)->cs_high_bytes += (unsigned)n; return 0; }

static int f_xfer(void *ctx, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t n)
{
    card_t *c = ctx;
    c->cs_low_bytes += (unsigned)n;
    for (size_t i = 0; i < n; i++) {
        uint8_t o = card_byte(c, tx && i < tx_len ? tx[i] : 0xFF);
        if (rx) rx[i] = o;
    }
    return 0;
}

static sd_wake_io_t io_of(card_t *c) { return (sd_wake_io_t){ c, f_clocks, f_xfer }; }

static void expect_woken(card_t c, const char *what)
{
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    int rc = sd_wake_run(&io, false, &r);
    if (rc != 0) fprintf(stderr, "  case %s: rc %d\n", what, rc);
    CHECK_INT(rc, 0);
    CHECK(c.st == S_IDLE);
    CHECK(c.reset_seen);
    CHECK_INT(c.cmd0_in_busy, 0);
    CHECK_INT(c.token_as_data, 0);
    CHECK(r.bytes <= SD_WAKE_MAX_BYTES);
    CHECK(r.bytes == c.cs_low_bytes + c.cs_high_bytes);
    CHECK(c.sector[0] == OLD && c.stored == 0);
}

static void test_each_stuck_state_comes_back(void)
{
    expect_woken(cs(S_READ, 515, S_IDLE), "read block, nothing read yet");
    expect_woken(cs(S_READ, 300, S_IDLE), "mid read block");
    expect_woken(cs(S_MREAD, 0, S_IDLE), "multi-block read");
    expect_woken(cs(S_WTOKEN, 0, S_IDLE), "CMD24 answered, token not sent");
    expect_woken(cut_write(114, false, true), "mid write block");
    expect_woken(cut_write(0, true, true), "start of a multi-block write block");
    expect_woken(cut_write(494, true, true), "end of a multi-block write block");
    expect_woken(cs(S_MWAIT, 0, S_IDLE), "multi-block write waiting for a token");
    expect_woken(cs(S_BUSY, 12000, S_IDLE), "busy for 240 ms");
    expect_woken(cs(S_BUSY, 3000, S_MWAIT), "busy, then a multi write wait");
    expect_woken(cs(S_BUSY, 30000, S_IDLE), "busy for 600 ms");
}

static void test_a_card_undriven_until_cmd0(void)
{
    card_t hi = mk(S_UNDRIVEN);
    hi.undriven_level = 0xFF;
    sd_wake_io_t io = io_of(&hi);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, false, &r), 0);
    CHECK(hi.reset_seen && hi.st == S_IDLE);

    card_t lo = mk(S_UNDRIVEN);
    lo.undriven_level = 0x00;
    io = io_of(&lo);
    int rc = sd_wake_run(&io, false, &r);
    CHECK_INT(rc, -EBUSY);
    CHECK(!r.nonzero);
    CHECK(!lo.reset_seen);
    CHECK(r.bytes <= SD_WAKE_MAX_BYTES);
    CHECK(sd_wake_mount_may_proceed(rc, &r, true));
    CHECK(!sd_wake_mount_may_proceed(rc, &r, false));
}

static void test_only_a_busy_line_that_never_showed_a_byte_passes_at_power_on(void)
{
    sd_wake_result_t seen = { .nonzero = true };
    sd_wake_result_t none = { .nonzero = false };
    CHECK(!sd_wake_mount_may_proceed(-EBUSY, &seen, true));
    CHECK(!sd_wake_mount_may_proceed(-EBUSY, &seen, false));
    CHECK(sd_wake_mount_may_proceed(-EBUSY, &none, true));
    CHECK(!sd_wake_mount_may_proceed(-EBUSY, &none, false));
    CHECK(sd_wake_mount_may_proceed(0, &none, false));
    CHECK(sd_wake_mount_may_proceed(-ENODEV, &none, false));
    CHECK(sd_wake_mount_may_proceed(-EIO, &seen, false));
}

static void test_a_card_late_to_pull_the_line_low_gets_no_cmd0(void)
{
    for (unsigned lead = 1; lead <= 3; lead++) {
        card_t c = cs(S_BUSY, 12000, S_IDLE);
        c.lead = lead;
        sd_wake_io_t io = io_of(&c);
        CHECK_INT(sd_wake_run(&io, false, NULL), 0);
        CHECK_INT(c.cmd0_in_busy, 0);
        CHECK(c.st == S_IDLE);
    }
}

static void test_the_start_token_is_a_last_resort_that_a_healthy_card_never_sees(void)
{
    card_t h = mk(S_IDLE);
    sd_wake_io_t io = io_of(&h);
    CHECK_INT(sd_wake_run(&io, true, NULL), 0);
    CHECK_INT(h.token_as_data, 0);
    card_t w = cs(S_WTOKEN, 0, S_IDLE);
    io = io_of(&w);
    CHECK_INT(sd_wake_run(&io, false, NULL), 0);
    CHECK_INT(w.rejected, 1);
    CHECK(w.sector[0] == OLD);
}

static void test_a_cut_write_block_is_rejected_by_the_crc_and_the_old_sector_stays(void)
{
    card_t s = cut_write(114, false, true);
    card_t m = cut_write(114, true, true);
    sd_wake_io_t io = io_of(&s);
    CHECK_INT(sd_wake_run(&io, false, NULL), 0);
    CHECK_INT(s.rejected, 1);
    CHECK_INT(s.stored, 0);
    CHECK(s.sector[0] == OLD && s.sector[511] == OLD);
    io = io_of(&m);
    CHECK_INT(sd_wake_run(&io, false, NULL), 0);
    CHECK_INT(m.rejected, 1);
    CHECK_INT(m.stored, 0);
    CHECK(m.sector[0] == OLD);
}

static void test_a_card_with_crc_off_stores_the_filler(void)
{
    card_t c = cut_write(114, false, false);
    sd_wake_io_t io = io_of(&c);
    CHECK_INT(sd_wake_run(&io, false, NULL), 0);
    CHECK_INT(c.rejected, 0);
    CHECK_INT(c.stored, 1);
    CHECK(c.sector[0] != OLD);
}

static void test_a_healthy_card_costs_a_fast_path(void)
{
    card_t c = mk(S_IDLE);
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, false, &r), 0);
    CHECK(!r.full);
    CHECK(r.bytes <= 80);
    CHECK_INT(c.data_bytes_taken, 0);
    CHECK(c.st == S_IDLE);
    CHECK(r.bytes * 20u <= 2000u);
}

static void test_a_healthy_card_that_misses_the_first_cmd0_is_not_woken(void)
{
    card_t c = mk(S_IDLE);
    c.miss_first_cmd0 = true;
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, false, &r), 0);
    CHECK(!r.full);
    CHECK(c.reset_seen);
}

static void test_forced_full_on_a_healthy_card_changes_nothing(void)
{
    card_t c = mk(S_IDLE);
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, true, &r), 0);
    CHECK(r.full);
    CHECK_INT(c.data_bytes_taken, 0);
    CHECK(c.st == S_IDLE);
    CHECK(c.sector[0] == OLD);
    CHECK(r.bytes <= 1700);
}

static void test_an_absent_card_is_no_device_and_cheap(void)
{
    card_t c = mk(S_ABSENT);
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, false, &r), -ENODEV);
    CHECK(!r.heard);
    CHECK(r.nonzero);
    CHECK(r.bytes <= 2200);
    CHECK_INT(c.data_bytes_taken, 0);
}

static void test_a_card_busy_longer_than_the_budget_gets_no_cmd0(void)
{
    card_t c = mk(S_BUSY);
    c.rem = 60000;
    c.after = S_IDLE;
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, false, &r), -EBUSY);
    CHECK_INT(c.cmd0_in_busy, 0);
    CHECK(r.bytes <= SD_WAKE_MAX_BYTES);
    CHECK(r.bytes * 20u <= 1200000u);
}

static void test_a_line_held_low_ends_inside_the_budget_with_no_command(void)
{
    card_t c = mk(S_DEAD);
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, false, &r), -EBUSY);
    CHECK(!r.nonzero);
    CHECK(r.bytes <= SD_WAKE_MAX_BYTES);
    CHECK(r.bytes * 20u <= 1100000u);
    io = io_of(&c);
    CHECK_INT(sd_wake_run(&io, true, &r), -EBUSY);
    CHECK(r.bytes <= SD_WAKE_MAX_BYTES);
}

static int f_xfer_fail(void *ctx, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t n)
{
    (void)ctx; (void)tx; (void)tx_len; (void)rx; (void)n;
    return -EIO;
}

static void test_a_transport_error_is_returned_as_is(void)
{
    card_t c = mk(S_IDLE);
    sd_wake_io_t io = { &c, f_clocks, f_xfer_fail };
    CHECK_INT(sd_wake_run(&io, false, NULL), -EIO);
}

int main(void)
{
    test_each_stuck_state_comes_back();
    test_a_card_undriven_until_cmd0();
    test_only_a_busy_line_that_never_showed_a_byte_passes_at_power_on();
    test_a_card_late_to_pull_the_line_low_gets_no_cmd0();
    test_the_start_token_is_a_last_resort_that_a_healthy_card_never_sees();
    test_a_cut_write_block_is_rejected_by_the_crc_and_the_old_sector_stays();
    test_a_card_with_crc_off_stores_the_filler();
    test_a_healthy_card_costs_a_fast_path();
    test_a_healthy_card_that_misses_the_first_cmd0_is_not_woken();
    test_forced_full_on_a_healthy_card_changes_nothing();
    test_an_absent_card_is_no_device_and_cheap();
    test_a_card_busy_longer_than_the_budget_gets_no_cmd0();
    test_a_line_held_low_ends_inside_the_budget_with_no_command();
    test_a_transport_error_is_returned_as_is();
    return t_report("test_sd_wake");
}
