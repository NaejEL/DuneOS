/*
 * HAL-LL-01 LL-5 (AC16, AC20) — the I2C transfer engine of hal_i2c.c (ll_i2c_xfer.h), the shipped text,
 * against a register-level fake of the I2C block (fake_i2c/hal/i2c_ll.h). One binary per chip shape:
 * FAKE_ESP32 (STOP is its own list), FAKE_S3 (an update before each start), FAKE_P4 (hardware FSM
 * reset and bus clear). Each error the bus can show is driven through the engine, and the fake
 * records any rule of the hardware the engine breaks. tools/dbt/tests/test_hal_i2c_mutations.py
 * breaks the engine on purpose and requires this file to fail.
 */

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "ll_i2c_xfer.h"
#include "tassert.h"

static i2c_dev_t hw;
static ll_i2c_t x;
static uint64_t now_us;
static int wait_calls, clear_calls, spurious_wakes, late_irqs, two_wakes, delay_calls;
static uint64_t now_step;

static int env_wait(void *ctx, uint32_t ms)
{
    (void)ctx;
    if (++wait_calls > 200000) {
        fprintf(stderr, "  runaway: the engine never returns\n");
        _exit(3);
    }
    if (ms == 0)
        fake_viol(&hw, "a wait of 0 ms: the engine spins on the time left");
    if (late_irqs > 0) {
        late_irqs--;
        now_us += (uint64_t)ms * 1000u;
        return 0;
    }
    if (spurious_wakes > 0 || (two_wakes && two_wakes++ % 3)) {
        spurious_wakes -= spurious_wakes > 0;
        now_us += 1000;
        return 1;
    }
    if (hw.int_raw & hw.int_ena) {
        (void)ll_i2c_isr(&x);
        if (hw.int_raw & hw.int_ena)
            fake_viol(&hw, "an interrupt the handler left set");
        return 1;
    }
    now_us += (uint64_t)ms * 1000u;
    return 0;
}
static void env_delay(uint32_t us)
{
    if (++delay_calls > 2000000) {
        fprintf(stderr, "  runaway: a poll loop never ends\n");
        _exit(3);
    }
    now_us += us;
}
static uint64_t env_now(void)
{
    now_us += now_step;
    return now_us;
}
static void env_reset(void *ctx) { (void)ctx; fake_reset_registers(&hw); }
static void env_source(void *ctx)
{
    (void)ctx;
    hw.src_set = 1;
    hw.ctrl_clock = 1;
}
static void env_clear(void *ctx)
{
    (void)ctx;
    clear_calls++;
    hw.sda_stuck = hw.stuck_visible = false;
}

static const ll_i2c_env_t env = {env_wait, env_delay, env_now, env_reset, env_source, env_clear};

#define SRC_HZ  80000000u
#define SLACK   3u

static void setup(uint32_t freq)
{
    memset(&hw, 0, sizeof hw);
    for (int i = 0; i < 128; i++)
        hw.nack_at_write[i] = -1;
    hw.present[0x50] = true;
    for (int i = 0; i < 256; i++)
        hw.mem[0x50][i] = (uint8_t)(i ^ 0x5A);
    memset(&x, 0, sizeof x);
    x.hw = &hw;
    x.env = &env;
    x.src_hz = SRC_HZ;
    x.freq_hz = freq;
    now_us = 1000000;
    wait_calls = clear_calls = spurious_wakes = late_irqs = two_wakes = delay_calls = 0;
    now_step = 0;
    ll_i2c_hw_setup(&x);
}

static void clean(const char *what)
{
    if (hw.viol)
        fprintf(stderr, "  %s: the engine broke a rule of the hardware: %s\n", what, hw.why);
    CHECK_INT(hw.viol, 0);
    CHECK_INT(hw.int_raw & hw.int_ena, 0);
    CHECK_INT(x.events, 0);
}

static int rd(uint8_t addr, uint8_t reg, uint8_t *buf, uint32_t n)
{
    return ll_i2c_xfer(&x, addr, &reg, 1, buf, n, SLACK);
}

static void test_registers_after_setup(void)
{
    setup(100000);
    CHECK_INT(hw.master, 1);
    CHECK_INT(hw.od, 1);
    CHECK_INT(hw.arb, 0);
    CHECK_INT(hw.fifo_mode, 1);
    CHECK_INT(hw.ctrl_clock, 1);
    CHECK_INT(hw.src_set, 1);
    CHECK_INT(hw.filter, 7);
    CHECK_INT(hw.timing_calls, 1);
    CHECK_INT(hw.cal_src, 80);
    CHECK_INT(hw.cal_freq, 100);
    CHECK_INT(hw.tout, 160000);
    CHECK_INT(x.tout_reg, 160000);
    CHECK_INT(x.tout_probe_reg, I2C_LL_MAX_TIMEOUT);
    clean("setup");

    setup(400000);
    CHECK_INT(hw.cal_freq, 400);
}

static void test_scl_timeout_follows_the_kind_of_transfer(void)
{
    setup(100000);
    CHECK_INT(ll_i2c_probe(&x, 0x50, SLACK), 0);
    CHECK_INT(hw.tout_at_start, I2C_LL_MAX_TIMEOUT);
    uint8_t b[2];
    CHECK_INT(rd(0x50, 0, b, 1), 0);
    CHECK_INT(hw.tout_at_start, 160000);
    clean("tout");
}

static void test_write_one_register(void)
{
    setup(100000);
    const uint8_t tx[] = {0x10, 1, 2, 3};
    CHECK_INT(ll_i2c_xfer(&x, 0x50, tx, sizeof tx, NULL, 0, SLACK), 0);
    CHECK_INT(hw.mem[0x50][0x10], 1);
    CHECK_INT(hw.mem[0x50][0x11], 2);
    CHECK_INT(hw.mem[0x50][0x12], 3);
    CHECK_INT(hw.stops, 1);
    CHECK_INT(hw.bus_busy, 0);
    clean("write");
}

static void test_read_after_a_repeated_start(void)
{
    setup(100000);
    uint8_t b[5];
    CHECK_INT(rd(0x50, 0x20, b, sizeof b), 0);
    for (int i = 0; i < 5; i++)
        CHECK_INT(b[i], (uint8_t)((0x20 + i) ^ 0x5A));
    CHECK_INT(hw.restarts, 2);
    CHECK_INT(hw.stops, 1);
    CHECK_INT(hw.bus_busy, 0);
    clean("write then read");
}

/* On the chips whose STOP closes a list, a write then a read that fits is one command list, so
 * one interrupt: a preemption between two lists would hold SCL low past the timeout. */
static void test_write_then_read_is_one_list_where_it_fits(void)
{
    static const unsigned txs[] = {1, 2, 29, 30, 31, 32};
    for (unsigned k = 0; k < sizeof txs / sizeof txs[0]; k++) {
        setup(100000);
        uint8_t tx[40], b[40];
        tx[0] = 0x10;
        memset(tx + 1, 0x77, sizeof tx - 1);
        CHECK_INT(ll_i2c_xfer(&x, 0x50, tx, txs[k], b, 30, SLACK), 0);
        for (int i = 0; i < 30; i++)
            CHECK_INT(b[i], (uint8_t)((0x10 + txs[k] - 1 + i) ^ 0x5A));
        clean("write then read, one list");
#if LL_I2C_STOP_INDEP
        CHECK(hw.start_count > 1);
#else
        CHECK_INT(hw.start_count, txs[k] <= 30 ? 1 : (txs[k] == 31 ? 2 : 3));
#endif
    }
}

static void test_read_only(void)
{
    setup(100000);
    uint8_t b[4];
    CHECK_INT(ll_i2c_xfer(&x, 0x50, NULL, 0, b, sizeof b, SLACK), 0);
    CHECK_INT(hw.restarts, 1);
    for (int i = 0; i < 4; i++)
        CHECK_INT(b[i], (uint8_t)(i ^ 0x5A));
    clean("read");
}

static void test_transfers_longer_than_the_fifo(void)
{
    static const unsigned reads[] = {1, 2, 29, 30, 31, 32, 33, 59, 60, 61, 62, 90, 200};
    for (unsigned k = 0; k < sizeof reads / sizeof reads[0]; k++) {
        setup(100000);
        uint8_t b[256];
        memset(b, 0, sizeof b);
        CHECK_INT(rd(0x50, 0, b, reads[k]), 0);
        int bad = 0;
        for (unsigned i = 0; i < reads[k]; i++)
            bad += b[i] != (uint8_t)(i ^ 0x5A);
        if (bad)
            fprintf(stderr, "  read of %u: %d bytes wrong\n", reads[k], bad);
        CHECK_INT(bad, 0);
        CHECK_INT(hw.stops, 1);
        clean("long read");
    }
    static const unsigned writes[] = {0, 1, 30, 31, 32, 33, 62, 63, 64, 65, 100, 200};
    for (unsigned k = 0; k < sizeof writes / sizeof writes[0]; k++) {
        setup(100000);
        uint8_t tx[256];
        tx[0] = 0x00;
        for (unsigned i = 0; i < writes[k]; i++)
            tx[1 + i] = (uint8_t)(i * 7 + 1);
        CHECK_INT(ll_i2c_xfer(&x, 0x50, tx, writes[k] + 1u, NULL, 0, SLACK), 0);
        int bad = 0;
        for (unsigned i = 0; i < writes[k]; i++)
            bad += hw.mem[0x50][i] != (uint8_t)(i * 7 + 1);
        if (bad)
            fprintf(stderr, "  write of %u: %d bytes wrong\n", writes[k], bad);
        CHECK_INT(bad, 0);
        CHECK_INT(hw.stops, 1);
        clean("long write");
    }
    setup(100000);
    uint8_t tx[70], b[70];
    memset(tx, 0x55, sizeof tx);
    tx[0] = 0x80;
    CHECK_INT(ll_i2c_xfer(&x, 0x50, tx, 70, b, 70, SLACK), 0);
    CHECK_INT(hw.restarts, 2);
    CHECK_INT(hw.stops, 1);
    int bad = 0;
    for (int i = 0; i < 70; i++)
        bad += b[i] != (uint8_t)(((0xC5 + i) & 0xFF) ^ 0x5A);
    CHECK_INT(bad, 0);
    CHECK_INT(hw.mem[0x50][0xC4], 0x55);
    clean("long write then long read");
}

static void test_zero_length_touches_nothing(void)
{
    setup(100000);
    CHECK_INT(ll_i2c_xfer(&x, 0x50, NULL, 0, NULL, 0, SLACK), 0);
    CHECK_INT(hw.start_count, 0);
}

/* ESP-IDF's driver resets the controller after every failed transfer (i2c_master.c, `err:`); on the
 * ESP32-P4 and the ESP32-S3 a NACK that aborts a WRITE with bytes still to send otherwise leaves it unable to
 * run the next write-then-read. The P4 resets only its state machine, the S3 the whole block (it has no
 * state-machine reset): no bus clear on either. */
#if defined(FAKE_P4) || defined(FAKE_S3)
#define NACK_FSM_RESETS 1
#else
#define NACK_FSM_RESETS 0
#endif
#if defined(FAKE_S3)
#define NACK_PERIPH_RESETS 1
#else
#define NACK_PERIPH_RESETS 0
#endif

static void test_an_absent_address(void)
{
    setup(100000);
    CHECK_INT(ll_i2c_probe(&x, 0x33, 50), -ENXIO);
    CHECK_INT(hw.bus_busy, 0);
    CHECK_INT(hw.rst_count + hw.fsm_rst_count, 0);
    clean("absent probe");
    uint8_t b[2];
    CHECK_INT(rd(0x33, 0, b, 2), -ENXIO);
    CHECK_INT(hw.bus_busy, 0);
    CHECK_INT(hw.rst_count + hw.fsm_rst_count, NACK_FSM_RESETS);
    CHECK_INT(hw.rst_count, NACK_PERIPH_RESETS);
    clean("absent transfer");
    CHECK_INT(ll_i2c_probe(&x, 0x50, 50), 0);
    CHECK_INT(rd(0x50, 4, b, 2), 0);
    CHECK_INT(b[0], 4 ^ 0x5A);
    clean("after a NACK");
}

/* The Guition, one command after the other: a good read, a write-then-read to an address nobody answers
 * (a NACK with the register byte still to send), then good reads of the first device. On the P4 the model
 * NACKs every list until the state machine is reset or an address probe goes through. */
static void test_a_nack_on_a_write_does_not_break_the_next_transfers(void)
{
    setup(100000);
    uint8_t b[1];
    CHECK_INT(rd(0x50, 3, b, 1), 0);
    CHECK_INT(rd(0x33, 0, b, 1), -ENXIO);
    CHECK_INT(rd(0x50, 3, b, 1), 0);
    CHECK_INT(rd(0x50, 3, b, 1), 0);
    CHECK_INT(hw.wedged, 0);
    clean("after the aborted write");
    hw.nack_read[0x34] = true;
    hw.present[0x34] = true;
    CHECK_INT(ll_i2c_xfer(&x, 0x34, NULL, 0, b, 1, SLACK), -ENXIO);
    CHECK_INT(rd(0x50, 3, b, 1), 0);
    const uint8_t tx[] = {0x00, 1, 2};
    CHECK_INT(ll_i2c_xfer(&x, 0x33, tx, sizeof tx, NULL, 0, SLACK), -ENXIO);
    CHECK_INT(ll_i2c_xfer(&x, 0x50, tx, sizeof tx, NULL, 0, SLACK), 0);
    CHECK_INT(rd(0x50, 3, b, 1), 0);
    clean("after every kind of NACK");
}

static void test_a_nack_in_the_middle_of_a_write(void)
{
    setup(100000);
    hw.nack_at_write[0x50] = 2;
    const uint8_t tx[] = {0x00, 1, 2, 3, 4, 5};
    CHECK_INT(ll_i2c_xfer(&x, 0x50, tx, sizeof tx, NULL, 0, SLACK), -ENXIO);
    CHECK_INT(hw.bus_busy, 0);
    clean("nack mid write");
    hw.nack_at_write[0x50] = -1;
    uint8_t b[1];
    CHECK_INT(rd(0x50, 1, b, 1), 0);
    clean("after the nack");
}

static void expect_recovered(const char *what)
{
#if defined(FAKE_P4)
    CHECK_INT(hw.fsm_rst_count, 1);
    CHECK_INT(hw.rst_count, 0);
#else
    CHECK_INT(hw.rst_count, 1);
    CHECK_INT(hw.filter, 7);
    CHECK_INT(hw.ctrl_clock, 1);
    CHECK_INT(hw.master, 1);
    CHECK_INT(hw.od, 1);
    CHECK_INT(hw.fifo_mode, 1);
    CHECK_INT(hw.src_set, 1);
    CHECK_INT(hw.tout, 160000);
    CHECK_INT(hw.timing_calls, 2);
    CHECK_INT(clear_calls, 1);
#endif
    CHECK_INT(hw.bus_busy, 0);
    clean(what);
}

static void test_a_line_held_low(void)
{
    setup(100000);
    hw.mode = FAKE_SCL_HELD;
    uint8_t b[3];
    CHECK_INT(rd(0x50, 0, b, 3), -ETIMEDOUT);
    expect_recovered("scl held");
    hw.mode = FAKE_OK;
    CHECK_INT(rd(0x50, 0, b, 3), 0);
    CHECK_INT(b[2], 2 ^ 0x5A);
    clean("after scl held");
}

static void test_a_device_that_never_answers_ends_in_a_few_ms(void)
{
    setup(100000);
    hw.mode = FAKE_HANG;
    uint64_t t0 = now_us;
    uint8_t b[3];
    CHECK_INT(rd(0x50, 0, b, 3), -ETIMEDOUT);
    uint64_t took = now_us - t0;
    CHECK(took >= SLACK * 1000u);
    CHECK(took <= 7500u);
    expect_recovered("hang");
    hw.mode = FAKE_OK;
    CHECK_INT(rd(0x50, 0, b, 3), 0);
    clean("after the hang");
}

static void test_a_wake_with_nothing_to_report_does_not_end_the_wait(void)
{
    setup(100000);
    spurious_wakes = 5;
    uint8_t b[3];
    CHECK_INT(rd(0x50, 0, b, 3), 0);
    clean("spurious wakes");

    setup(100000);
    hw.mode = FAKE_HANG;
    spurious_wakes = 2;
    uint64_t t0 = now_us;
    CHECK_INT(rd(0x50, 0, b, 3), -ETIMEDOUT);
    CHECK(now_us - t0 >= SLACK * 1000u);
}

static void test_arbitration_lost(void)
{
    setup(100000);
    hw.mode = FAKE_ARB_LOST;
    uint8_t b[3];
    CHECK_INT(rd(0x50, 0, b, 3), -EIO);
    expect_recovered("arbitration");
    hw.mode = FAKE_OK;
    CHECK_INT(rd(0x50, 0, b, 3), 0);
    clean("after arbitration");
}

static void test_a_bus_a_reset_left_stuck_is_cleared_before_the_transfer(void)
{
    setup(100000);
    hw.sda_stuck = hw.stuck_visible = true;
    uint8_t b[3];
    CHECK_INT(rd(0x50, 0, b, 3), 0);
    CHECK_INT(b[1], 1 ^ 0x5A);
    expect_recovered("stuck, seen");
}

static void test_a_stuck_bus_nobody_sees_costs_one_failed_transfer(void)
{
    setup(100000);
    hw.sda_stuck = true;
    uint8_t b[3];
    CHECK_INT(rd(0x50, 0, b, 3), -ETIMEDOUT);
    expect_recovered("stuck, hidden");
    CHECK_INT(rd(0x50, 0, b, 3), 0);
    clean("after the stuck bus");
}

static void test_a_probe_sends_a_write_address_and_at_100_khz(void)
{
    setup(400000);
    CHECK_INT(hw.cal_freq, 400);
    CHECK_INT(ll_i2c_probe(&x, 0x50, 50), 0);
    CHECK_INT(hw.read_addr_seen, 0);
    CHECK_INT(hw.writes_seen[0x50], 0);
    CHECK_INT(hw.cal_freq_at_start, 100);
    CHECK_INT(hw.cal_freq, 400);
    CHECK_INT(ll_i2c_probe(&x, 0x33, 50), -ENXIO);
    CHECK_INT(hw.cal_freq, 400);
    uint8_t b[1];
    CHECK_INT(rd(0x50, 0, b, 1), 0);
    CHECK_INT(hw.cal_freq_at_start, 400);
    CHECK_INT(hw.read_addr_seen, 1);
    clean("probe");
}

static void test_a_read_address_nobody_acknowledges_fails(void)
{
    setup(100000);
    uint8_t b[4];
    CHECK_INT(ll_i2c_xfer(&x, 0x33, NULL, 0, b, sizeof b, SLACK), -ENXIO);
    CHECK_INT(hw.bus_busy, 0);
    clean("read of an absent address");

    hw.nack_read[0x50] = true;
    CHECK_INT(rd(0x50, 0, b, 4), -ENXIO);
    CHECK_INT(hw.bus_busy, 0);
    clean("read address refused");
    hw.nack_read[0x50] = false;
    CHECK_INT(rd(0x50, 0, b, 4), 0);
    clean("after the refused read address");
}

static void test_a_nack_wins_over_a_completion_raised_with_it(void)
{
    setup(100000);
    hw.nack_with_complete = true;
    uint8_t b[2];
    CHECK_INT(rd(0x33, 0, b, 2), -ENXIO);
    CHECK_INT(ll_i2c_probe(&x, 0x33, 50), -ENXIO);
    hw.nack_at_write[0x50] = 1;
    const uint8_t tx[] = {0, 1, 2, 3};
    CHECK_INT(ll_i2c_xfer(&x, 0x50, tx, sizeof tx, NULL, 0, SLACK), -ENXIO);
}

static void test_a_stop_after_a_nack_that_never_completes_is_recovered(void)
{
    setup(100000);
    hw.stop_hangs = 1;
    uint8_t b[2];
    CHECK_INT(rd(0x33, 0, b, 2), -ENXIO);
    CHECK_INT(hw.rst_count + hw.fsm_rst_count, 1);
    CHECK_INT(hw.bus_busy, 0);
    clean("stop that hangs");
    CHECK_INT(rd(0x50, 0, b, 2), 0);
    clean("after the stop that hung");
}

static void test_the_stop_after_a_nack_is_waited_for_not_polled(void)
{
    setup(100000);
    hw.stop_late = true;
    uint8_t b[2];
    CHECK_INT(rd(0x33, 0, b, 2), -ENXIO);
    CHECK_INT(hw.rst_count + hw.fsm_rst_count, NACK_FSM_RESETS);
    CHECK_INT(hw.fsm_rst_while_busy, 0);
    CHECK_INT(hw.bus_busy, 0);
    hw.stop_late = false;
    clean("late stop");
}

/* Each list is waited for with the time of its own bytes: a long transfer, or a task preempted between two
 * lists, is not cut by a bound made for one. */
static void test_each_segment_has_its_own_deadline(void)
{
    setup(100000);
    hw.clock = &now_us;
    hw.seg_cost_us = 3500;
    two_wakes = 1;
    uint8_t b[100];
    CHECK_INT(rd(0x50, 0, b, sizeof b), 0);
    CHECK_INT(b[99], 99 ^ 0x5A);
    hw.clock = NULL;
    clean("slow segments");

    CHECK_INT(ll_i2c_bound_us(2, 100000, 3), 4080);
    CHECK_INT(ll_i2c_bound_us(31, 100000, 3), 9300);
    CHECK_INT(ll_i2c_bound_us(31, 400000, 3), 4575);
}

static void test_an_interrupt_that_is_only_late_is_not_a_timeout(void)
{
    setup(100000);
    late_irqs = 1;
    uint8_t b[3];
    CHECK_INT(rd(0x50, 0, b, 3), 0);
    CHECK_INT(b[2], 2 ^ 0x5A);
    CHECK_INT(hw.rst_count + hw.fsm_rst_count, 0);
    clean("late interrupt");
}

static void test_the_time_left_is_never_waited_as_zero(void)
{
    setup(100000);
    now_step = 300;
    hw.mode = FAKE_HANG;
    uint8_t b[3];
    CHECK_INT(rd(0x50, 0, b, 3), -ETIMEDOUT);
    hw.mode = FAKE_OK;
    now_step = 333;
    CHECK_INT(rd(0x50, 0, b, 3), 0);
    clean("fractional milliseconds");
}

static void test_a_hardware_bus_clear_that_never_finishes_is_given_up(void)
{
#if defined(FAKE_P4)
    setup(100000);
    hw.clr_never_done = true;
    hw.sda_stuck = hw.stuck_visible = true;
    uint8_t b[3];
    CHECK_INT(rd(0x50, 0, b, 3), -ETIMEDOUT);
    CHECK(delay_calls <= 402);
#endif
}

static void test_the_handler_keeps_what_an_earlier_interrupt_recorded(void)
{
    setup(100000);
    hw.int_ena = 0xffff;
    hw.int_raw = I2C_LL_INTR_NACK;
    CHECK_INT(ll_i2c_isr(&x), 1);
    hw.int_raw = I2C_LL_INTR_MST_COMPLETE;
    CHECK_INT(ll_i2c_isr(&x), 1);
    CHECK_INT(x.events, I2C_LL_INTR_NACK | I2C_LL_INTR_MST_COMPLETE);
}

static void test_the_handler_takes_only_its_own_bits_and_clears_them(void)
{
    setup(100000);
    CHECK_INT(ll_i2c_isr(&x), 0);
    hw.int_ena = 0xffff;
    hw.int_raw = I2C_LL_INTR_END_DETECT | (1u << 1);
    CHECK_INT(ll_i2c_isr(&x), 1);
    CHECK_INT(x.events, I2C_LL_INTR_END_DETECT);
    CHECK_INT(hw.int_raw, 1u << 1);
    CHECK_INT(ll_i2c_ev_take(&x), I2C_LL_INTR_END_DETECT);
    CHECK_INT(x.events, 0);
}

static pthread_mutex_t bus = PTHREAD_MUTEX_INITIALIZER;
static int thread_bad;

static void *worker(void *arg)
{
    int present = arg != NULL;
    for (int i = 0; i < 300; i++) {
        pthread_mutex_lock(&bus);
        uint8_t b[40];
        if (present) {
            int rc = rd(0x50, (uint8_t)i, b, 33);
            int ok = rc == 0 && b[32] == (uint8_t)((i + 32) ^ 0x5A);
            thread_bad += !ok;
        } else {
            thread_bad += ll_i2c_probe(&x, 0x20, 50) != -ENXIO;
            thread_bad += ll_i2c_probe(&x, 0x50, 50) != 0;
        }
        pthread_mutex_unlock(&bus);
    }
    return NULL;
}

static void test_two_tasks_on_one_bus(void)
{
    setup(100000);
    pthread_t a, b;
    pthread_create(&a, NULL, worker, (void *)1);
    pthread_create(&b, NULL, worker, NULL);
    pthread_join(a, NULL);
    pthread_join(b, NULL);
    CHECK_INT(thread_bad, 0);
    clean("two tasks");
}

int main(void)
{
    test_registers_after_setup();
    test_scl_timeout_follows_the_kind_of_transfer();
    test_write_one_register();
    test_read_after_a_repeated_start();
    test_write_then_read_is_one_list_where_it_fits();
    test_read_only();
    test_transfers_longer_than_the_fifo();
    test_zero_length_touches_nothing();
    test_an_absent_address();
    test_a_nack_on_a_write_does_not_break_the_next_transfers();
    test_a_nack_in_the_middle_of_a_write();
    test_a_line_held_low();
    test_a_device_that_never_answers_ends_in_a_few_ms();
    test_a_wake_with_nothing_to_report_does_not_end_the_wait();
    test_arbitration_lost();
    test_a_bus_a_reset_left_stuck_is_cleared_before_the_transfer();
    test_a_stuck_bus_nobody_sees_costs_one_failed_transfer();
    test_a_probe_sends_a_write_address_and_at_100_khz();
    test_a_read_address_nobody_acknowledges_fails();
    test_a_nack_wins_over_a_completion_raised_with_it();
    test_a_stop_after_a_nack_that_never_completes_is_recovered();
    test_the_stop_after_a_nack_is_waited_for_not_polled();
    test_each_segment_has_its_own_deadline();
    test_an_interrupt_that_is_only_late_is_not_a_timeout();
    test_the_time_left_is_never_waited_as_zero();
    test_a_hardware_bus_clear_that_never_finishes_is_given_up();
    test_the_handler_keeps_what_an_earlier_interrupt_recorded();
    test_the_handler_takes_only_its_own_bits_and_clears_them();
    test_two_tasks_on_one_bus();
    return t_report("test_hal_ll_i2c");
}
