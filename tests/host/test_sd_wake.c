/*
 * SD-WAKE-01: the recovery sequence of kernel/duneos_kernel/src/sd_wake.c, from the
 * shipped source, against a fake SPI-mode card that is stuck in each state a reset
 * can leave it in.
 */
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "duneos/sd_wake.h"
#include "tassert.h"

typedef enum { S_IDLE, S_READ, S_MREAD, S_WDATA, S_MWAIT, S_BUSY, S_ABSENT, S_DEAD } st_t;

typedef struct {
    st_t     st;
    unsigned rem;        /* S_READ: bytes left; S_WDATA: bytes still wanted; S_BUSY: busy bytes left */
    bool     multi;      /* S_WDATA: a CMD25 block */
    st_t     after;      /* S_BUSY: where it goes */
    uint8_t  q[4];
    int      qn;
    uint8_t  cmd[6];
    int      cmdn;
    bool     reset_seen; /* CMD0 answered 0x01 */
    unsigned data_bytes_taken;
    unsigned cs_low_bytes;
    unsigned cs_high_bytes;
} card_t;

static void push(card_t *c, uint8_t b) { c->q[c->qn++] = b; }

static void cmd_done(card_t *c)
{
    unsigned idx = c->cmd[0] & 0x3Fu;
    if (c->st == S_IDLE) {
        push(c, 0xFF);
        if (idx == 0) { c->reset_seen = true; push(c, 0x01); }
        else push(c, 0x05);
    } else if (c->st == S_MREAD && idx == 12) {
        c->st = S_IDLE;
        push(c, 0xFF);
        push(c, 0x00);
    }
}

static uint8_t card_byte(card_t *c, uint8_t in)
{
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
        if (c->qn) { uint8_t b = c->q[0]; memmove(c->q, c->q + 1, --c->qn); return b; }
        return 0xFF;
    case S_READ:
        if (c->rem == 0) { c->st = S_IDLE; return 0xFF; }
        c->rem--;
        if (c->rem == 0) c->st = S_IDLE;
        return 0xA5;
    case S_MREAD:
        if (c->qn) { uint8_t b = c->q[0]; memmove(c->q, c->q + 1, --c->qn); return b; }
        return 0xA5;
    case S_WDATA:
        c->data_bytes_taken++;
        if (--c->rem == 0) {
            c->st = S_BUSY; c->rem = 100; c->after = c->multi ? S_MWAIT : S_IDLE;
            return 0xE5;
        }
        return 0xFF;
    case S_MWAIT:
        if (in == 0xFD) { c->st = S_BUSY; c->rem = 50; c->after = S_IDLE; }
        else if (in == 0xFC) { c->st = S_WDATA; c->rem = 514; c->multi = true; }
        return 0xFF;
    case S_BUSY:
        if (c->rem == 0) { c->st = c->after; return 0xFF; }
        if (--c->rem == 0) c->st = c->after;
        return 0x00;
    default:
        return 0xFF;
    }
}

static int f_clocks(void *ctx, size_t n) { ((card_t *)ctx)->cs_high_bytes += (unsigned)n; return 0; }

static int f_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n)
{
    card_t *c = ctx;
    c->cs_low_bytes += (unsigned)n;
    for (size_t i = 0; i < n; i++) {
        uint8_t o = card_byte(c, tx ? tx[i] : 0xFF);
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
    CHECK(r.bytes <= SD_WAKE_MAX_BYTES);
    CHECK(r.bytes == c.cs_low_bytes + c.cs_high_bytes);
    CHECK(r.full);
}

static void test_each_stuck_state_comes_back(void)
{
    expect_woken((card_t){ .st = S_READ, .rem = 515 }, "read block, nothing read yet");
    expect_woken((card_t){ .st = S_READ, .rem = 300 }, "mid read block");
    expect_woken((card_t){ .st = S_MREAD }, "multi-block read");
    expect_woken((card_t){ .st = S_WDATA, .rem = 400 }, "mid write block");
    expect_woken((card_t){ .st = S_WDATA, .rem = 514, .multi = true }, "start of a multi-block write block");
    expect_woken((card_t){ .st = S_WDATA, .rem = 20, .multi = true }, "end of a multi-block write block");
    expect_woken((card_t){ .st = S_MWAIT }, "multi-block write waiting for a token");
    expect_woken((card_t){ .st = S_BUSY, .rem = 12000, .after = S_IDLE }, "busy for 240 ms");
    expect_woken((card_t){ .st = S_BUSY, .rem = 3000, .after = S_MWAIT }, "busy, then a multi write wait");
}

static void test_a_healthy_card_costs_a_fast_path(void)
{
    card_t c = { .st = S_IDLE };
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, false, &r), 0);
    CHECK(!r.full);
    CHECK(r.bytes <= 64);
    CHECK_INT(c.data_bytes_taken, 0);
    CHECK(c.st == S_IDLE);
    CHECK(r.bytes * 20u <= 2000u);
}

static void test_forced_full_on_a_healthy_card_changes_nothing(void)
{
    card_t c = { .st = S_IDLE };
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, true, &r), 0);
    CHECK(r.full);
    CHECK_INT(c.data_bytes_taken, 0);
    CHECK(c.st == S_IDLE);
    CHECK(r.bytes <= 1000);
}

static void test_an_absent_card_is_no_device_and_cheap(void)
{
    card_t c = { .st = S_ABSENT };
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, false, &r), -ENODEV);
    CHECK(!r.heard);
    CHECK(r.bytes <= 1200);
    CHECK_INT(c.data_bytes_taken, 0);
}

static void test_a_card_busy_forever_stays_inside_the_budget(void)
{
    card_t c = { .st = S_DEAD };
    sd_wake_io_t io = io_of(&c);
    sd_wake_result_t r;
    CHECK_INT(sd_wake_run(&io, false, &r), -EIO);
    CHECK(r.heard);
    CHECK(r.bytes <= SD_WAKE_MAX_BYTES);
    CHECK(r.bytes * 20u <= 800000u);
}

static int f_xfer_fail(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n)
{
    (void)ctx; (void)tx; (void)rx; (void)n;
    return -EIO;
}

static void test_a_transport_error_is_returned_as_is(void)
{
    card_t c = { .st = S_IDLE };
    sd_wake_io_t io = { &c, f_clocks, f_xfer_fail };
    CHECK_INT(sd_wake_run(&io, false, NULL), -EIO);
}

int main(void)
{
    test_each_stuck_state_comes_back();
    test_a_healthy_card_costs_a_fast_path();
    test_forced_full_on_a_healthy_card_changes_nothing();
    test_an_absent_card_is_no_device_and_cheap();
    test_a_card_busy_forever_stays_inside_the_budget();
    test_a_transport_error_is_returned_as_is();
    return t_report("test_sd_wake");
}
