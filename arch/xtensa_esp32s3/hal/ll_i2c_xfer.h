#pragma once

/*
 * The I2C master transfer engine on hal/i2c_ll.h (HAL-LL-01 stage LL-5, ADR 085).
 *
 * Header only and free of any SDK call but the LL functions, so the host suite compiles this same
 * text against a register-level fake of the I2C block (tests/host/fake_i2c). What touches the SDK
 * (the clock-gate lock, the pads, the semaphore, the clock) comes in through ll_i2c_env_t.
 *
 * Each transfer is a program of command segments, each ending on END (the hardware stops and waits
 * for the next list) or on STOP. The segment shapes are those of ESP-IDF 6.1.1's driver
 * (esp_driver_i2c/i2c_master.c): on a chip whose STOP is an independent command (the ESP32,
 * SOC_I2C_STOP_INDEPENDENT) the STOP is a list of its own and the last byte of a read is a segment
 * of its own; elsewhere the STOP closes the last list. The caller holds the bus lock; the only
 * thing that runs outside it is ll_i2c_isr(), which reads and clears the status and records it.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef LL_I2C_HOST_TEST
#include "ll_idf.h"
#endif

#include "hal/i2c_ll.h"
#include "hal/i2c_types.h"
#include "soc/soc_caps.h"

#if SOC_I2C_STOP_INDEPENDENT
#define LL_I2C_STOP_INDEP 1
#else
#define LL_I2C_STOP_INDEP 0
#endif

/* The hardware recovery (a state-machine reset, then a bus clear that reports when it is done) only
 * where both exist: the ESP32-P4. The ESP32-S3 has a bus clear whose "done" bit is hard-wired to
 * false, so a START could go out during its nine pulses: it recovers by hand like the ESP32. */
#if defined(I2C_LL_SUPPORT_HW_FSM_RST) && I2C_LL_SUPPORT_HW_FSM_RST && \
    defined(I2C_LL_SUPPORT_HW_CLR_BUS) && I2C_LL_SUPPORT_HW_CLR_BUS
#define LL_I2C_HW_RECOVER 1
#else
#define LL_I2C_HW_RECOVER 0
#endif

#define LL_I2C_EV_NACK        ((uint32_t)I2C_LL_INTR_NACK)
#define LL_I2C_EV_TIMEOUT     ((uint32_t)I2C_LL_INTR_TIMEOUT)
#define LL_I2C_EV_COMPLETE    ((uint32_t)I2C_LL_INTR_MST_COMPLETE)
#define LL_I2C_EV_ARBITRATION ((uint32_t)I2C_LL_INTR_ARBITRATION)
#define LL_I2C_EV_END         ((uint32_t)I2C_LL_INTR_END_DETECT)
#define LL_I2C_EV_ERRORS      (LL_I2C_EV_NACK | LL_I2C_EV_TIMEOUT | LL_I2C_EV_ARBITRATION)
#define LL_I2C_EV_ALL         (LL_I2C_EV_ERRORS | LL_I2C_EV_COMPLETE | LL_I2C_EV_END)

/* ESP-IDF's default glitch filter and SCL-low timeout, the values the previous backend ran with. */
#define LL_I2C_FILTER_CYCLES  7u
#define LL_I2C_STRETCH_TOUT_US    2000u
/* An address-only probe waits longer for a slave that stretches: the driver's 20 ms. */
#define LL_I2C_PROBE_TOUT_US  20000u

/* An address-only probe runs at 100 kHz whatever the bus runs at, as the previous backend did. */
#define LL_I2C_PROBE_RATE_KBPS  100u

/* The longest read a segment carries: below the FIFO, as the driver's own limit is. */
#define LL_I2C_READ_CHUNK     30u

/* A STOP on a bus that does not answer: the wire time of one byte at 10 kHz, then a recovery. */
#define LL_I2C_STOP_WAIT_US   2000u
#define LL_I2C_STOP_POLL_US   10u
/* The hardware bus clear of the P4: nine pulses take 0.9 ms at 10 kHz. */
#define LL_I2C_CLEAR_WAIT_US  2000u
/* A task that was preempted past a deadline waits this once more, so an interrupt that is only late
 * is not taken for a dead bus. */
#define LL_I2C_GRACE_MS       2u

typedef struct {
    /* 1 when woken by the interrupt, 0 when ms ran out. */
    int      (*wait)(void *ctx, uint32_t ms);
    void     (*delay_us)(uint32_t us);
    uint64_t (*now_us)(void);
    /* Reset the controller's registers (clock gate and reset line, under the RCC lock). */
    void     (*periph_reset)(void *ctx);
    /* Select the controller's source clock and switch the controller clock on (under the RCC lock:
     * on the ESP32-P4 both are bits of a register shared with other peripherals). */
    void     (*set_source)(void *ctx);
    /* Nine clocks and a stop by hand, where the controller cannot (every chip but the P4); the
     * pads end connected to the controller again. */
    void     (*clear_bus)(void *ctx);
} ll_i2c_env_t;

#ifdef HAL_I2C_PROBE_BUILD
/* The comparison build's record of a failed transfer (hal_i2c.c logs it, hal_i2c_probe.c explains it):
 * what the controller held at the start of the transfer, at the failure, and after the recovery. */
#if defined(LL_I2C_HOST_TEST)
#define LL_I2C_SR(hw)     0u
#define LL_I2C_RAW(hw)    0u
#define LL_I2C_CMD(hw, i) 0u
#elif defined(CONFIG_IDF_TARGET_ESP32)
#define LL_I2C_SR(hw)     ((hw)->status_reg.val)
#define LL_I2C_RAW(hw)    ((hw)->int_raw.val)
#define LL_I2C_CMD(hw, i) ((hw)->command[i].val)
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
#define LL_I2C_SR(hw)     ((hw)->sr.val)
#define LL_I2C_RAW(hw)    ((hw)->int_raw.val)
#define LL_I2C_CMD(hw, i) ((hw)->comd[i].val)
#else
#define LL_I2C_SR(hw)     ((hw)->sr.val)
#define LL_I2C_RAW(hw)    ((hw)->int_raw.val)
#define LL_I2C_CMD(hw, i) ((hw)->command[i].val)
#endif
typedef struct {
    int      rc;
    int      phase;
    uint32_t sr_entry, busy_entry;          /* at the start of the transfer */
    uint32_t got;                           /* the events the failing wait took */
    uint32_t sr_fail, raw_fail, cmd_fail[4], busy_fail;
    uint32_t stop_busy, stop_ok;            /* the STOP after a NACK: bus busy before it, and its verdict */
    uint32_t sr_end, busy_end, cmd_end[4];  /* after the recovery */
} ll_i2c_trace_t;
#endif

typedef struct {
    i2c_dev_t          *hw;
    const ll_i2c_env_t *env;
    void               *ctx;
    uint32_t            src_hz;
    uint32_t            freq_hz;
    uint32_t            tout_reg;        /* SCL-low timeout of a transfer, as the register takes it */
    uint32_t            tout_probe_reg;  /* the same, for a probe */
    uint32_t            events;   /* set by ll_i2c_isr(), consumed with an atomic exchange */
    i2c_hal_clk_config_t clk_run;    /* the bus timing of freq_hz */
    i2c_hal_clk_config_t clk_probe;  /* the bus timing of a probe */
#ifdef HAL_I2C_PROBE_BUILD
    ll_i2c_trace_t      tr;
#endif
} ll_i2c_t;

enum { LL_I2C_PHASE_WRITE, LL_I2C_PHASE_READ, LL_I2C_PHASE_STOP, LL_I2C_PHASE_DONE };

typedef struct {
    const uint8_t *tx;
    uint32_t       txn;
    uint8_t       *rx;
    uint32_t       rxn;
    uint8_t        addr;
    bool           probe;
    bool           started_w;
    bool           started_r;
    int            phase;
} ll_i2c_job_t;

typedef struct {
    uint8_t nrd;    /* bytes to take from the RX FIFO when the segment is done */
    uint8_t wire;   /* bytes the segment clocks */
    bool    stop;   /* the segment ends on STOP: MST_COMPLETE, not END_DETECT */
} ll_i2c_seg_t;

static inline uint32_t ll_i2c_ev_take(ll_i2c_t *x)
{
    return __atomic_exchange_n(&x->events, 0u, __ATOMIC_ACQ_REL);
}

/* The interrupt handler: short, no heap, nothing from flash but this text. Returns true when a
 * task is to be woken. */
static inline bool ll_i2c_isr(ll_i2c_t *x)
{
    uint32_t st = 0;
    i2c_ll_get_intr_mask(x->hw, &st);
    st &= LL_I2C_EV_ALL;
    if (st == 0)
        return false;
    i2c_ll_clear_intr_mask(x->hw, st);
    __atomic_fetch_or(&x->events, st, __ATOMIC_ACQ_REL);
    return true;
}

/* Twice the wire time of a segment (nine clocks a byte, four bytes for the starts and the stop) plus
 * slack_ms. Each segment has its own: a task preempted between two of them does not lose the transfer. */
static inline uint64_t ll_i2c_bound_us(uint32_t bytes, uint32_t freq_hz, uint32_t slack_ms)
{
    return 2u * ((uint64_t)(bytes + 4u) * 9u * 1000000u) / freq_hz + slack_ms * 1000u;
}

static inline i2c_ll_hw_cmd_t ll_i2c_cmd(uint8_t op, uint8_t n, bool ack_en, uint8_t ack_val)
{
    i2c_ll_hw_cmd_t c;
    c.val = 0;
    c.op_code = op;
    c.byte_num = n;
    c.ack_en = ack_en;
    c.ack_val = ack_val;
    return c;
}

/* The controller's registers from reset: mode, pads open drain, FIFOs, clock, the timing of
 * freq_hz, the filter and the SCL timeout. Runs at init and again after a reset. */
static inline void ll_i2c_hw_setup(ll_i2c_t *x)
{
    i2c_dev_t *hw = x->hw;

    x->env->set_source(x->ctx);
    i2c_ll_set_mode(hw, I2C_BUS_MODE_MASTER);
    i2c_ll_enable_pins_open_drain(hw, true);
    i2c_ll_enable_arbitration(hw, false);
    i2c_ll_master_rx_full_ack_level(hw, false);
    i2c_ll_set_data_mode(hw, I2C_DATA_MODE_MSB_FIRST, I2C_DATA_MODE_MSB_FIRST);
    i2c_ll_txfifo_rst(hw);
    i2c_ll_rxfifo_rst(hw);
    i2c_ll_enable_fifo_mode(hw, true);
    i2c_ll_disable_intr_mask(hw, I2C_LL_INTR_MASK);
    i2c_ll_clear_intr_mask(hw, I2C_LL_INTR_MASK);

    /* The filter first: on the ESP32 the SCL high time is shortened by its threshold. */
    i2c_ll_master_set_filter(hw, LL_I2C_FILTER_CYCLES);
    i2c_ll_master_cal_bus_clk(x->src_hz, x->freq_hz, &x->clk_run);
    i2c_ll_master_cal_bus_clk(x->src_hz, LL_I2C_PROBE_RATE_KBPS * 1000u, &x->clk_probe);
    i2c_ll_master_set_bus_timing(hw, &x->clk_run);
    i2c_ll_master_set_fractional_divider(hw, 0, 0);
    i2c_ll_update(hw);

    x->tout_reg = i2c_ll_calculate_timeout_us_to_reg_val(x->src_hz, LL_I2C_STRETCH_TOUT_US);
    if (x->tout_reg > I2C_LL_MAX_TIMEOUT)
        x->tout_reg = I2C_LL_MAX_TIMEOUT;
    x->tout_probe_reg = i2c_ll_calculate_timeout_us_to_reg_val(x->src_hz, LL_I2C_PROBE_TOUT_US);
    if (x->tout_probe_reg > I2C_LL_MAX_TIMEOUT)
        x->tout_probe_reg = I2C_LL_MAX_TIMEOUT;
    i2c_ll_set_tout(hw, (int)x->tout_reg);
    i2c_ll_update(hw);
}

static inline void ll_i2c_recover(ll_i2c_t *x, bool clear_bus)
{
#if LL_I2C_HW_RECOVER
    i2c_ll_master_fsm_rst(x->hw);
    if (clear_bus) {
        i2c_ll_master_clr_bus(x->hw, I2C_LL_RESET_SLV_SCL_PULSE_NUM_DEFAULT, true);
        uint64_t t0 = x->env->now_us();
        while (i2c_ll_master_is_bus_clear_done(x->hw)) {
            if (x->env->now_us() - t0 > LL_I2C_CLEAR_WAIT_US) {
                i2c_ll_master_clr_bus(x->hw, 0, false);
                break;
            }
            x->env->delay_us(LL_I2C_STOP_POLL_US);
        }
        i2c_ll_update(x->hw);
    }
#else
    x->env->periph_reset(x->ctx);
    ll_i2c_hw_setup(x);
    if (clear_bus)
        x->env->clear_bus(x->ctx);
#endif
}

static inline void ll_i2c_start(ll_i2c_t *x)
{
    i2c_ll_update(x->hw);
    i2c_ll_start_trans(x->hw);
}

/* Write the next command list and its TX bytes; the job says where it stands. */
static inline void ll_i2c_build(ll_i2c_t *x, ll_i2c_job_t *j, ll_i2c_seg_t *s)
{
    i2c_dev_t *hw = x->hw;
    int c = 0;
    uint8_t a;
    s->nrd = 0;
    s->wire = 0;
    s->stop = false;

    if (j->phase == LL_I2C_PHASE_WRITE) {
        bool first = !j->started_w;
        uint32_t room = I2C_LL_FIFO_LEN - (first ? 1u : 0u);
        uint32_t n = j->txn < room ? j->txn : room;
        if (first) {
            a = (uint8_t)(j->addr << 1);
            i2c_ll_write_txfifo(hw, &a, 1);
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_RESTART, 0, false, 0), c++);
        }
        if (n)
            i2c_ll_write_txfifo(hw, j->tx, (uint8_t)n);
#if !LL_I2C_STOP_INDEP
        /* Write then read in one command list, one interrupt, as ESP-IDF's driver does when both
         * fit: a preemption or a flash erase between two lists would otherwise hold SCL low. */
        if (first && j->txn == n && j->rxn > 0 && j->rxn <= LL_I2C_READ_CHUNK &&
            n + 2u <= I2C_LL_FIFO_LEN) {
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_WRITE, (uint8_t)(n + 1u), true, 0), c++);
            a = (uint8_t)((j->addr << 1) | 1u);
            i2c_ll_write_txfifo(hw, &a, 1);
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_RESTART, 0, false, 0), c++);
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_WRITE, 1, true, 0), c++);
            if (j->rxn > 1)
                i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_READ, (uint8_t)(j->rxn - 1), false, 0), c++);
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_READ, 1, false, 1), c++);
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_STOP, 0, false, 0), c++);
            s->nrd = (uint8_t)j->rxn;
            s->wire = (uint8_t)(n + 2u + j->rxn);
            s->stop = true;
            j->tx += n;
            j->txn = 0;
            j->rxn = 0;
            j->started_w = j->started_r = true;
            j->phase = LL_I2C_PHASE_DONE;
            return;
        }
#endif
        i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_WRITE, (uint8_t)(n + (first ? 1u : 0u)), true, 0), c++);
        s->wire = (uint8_t)(n + 1u);
        j->tx += n;
        j->txn -= n;
        j->started_w = true;
        if (j->txn > 0) {
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_END, 0, false, 0), c++);
        } else if (j->rxn > 0) {
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_END, 0, false, 0), c++);
            j->phase = LL_I2C_PHASE_READ;
        } else if (j->probe || !LL_I2C_STOP_INDEP) {
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_STOP, 0, false, 0), c++);
            s->stop = true;
            j->phase = LL_I2C_PHASE_DONE;
        } else {
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_END, 0, false, 0), c++);
            j->phase = LL_I2C_PHASE_STOP;
        }
    } else if (j->phase == LL_I2C_PHASE_READ) {
        if (!j->started_r) {
            a = (uint8_t)((j->addr << 1) | 1u);
            i2c_ll_write_txfifo(hw, &a, 1);
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_RESTART, 0, false, 0), c++);
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_WRITE, 1, true, 0), c++);
            j->started_r = true;
        }
        uint32_t rem = j->rxn;
#if LL_I2C_STOP_INDEP
        uint32_t n = rem > 1 ? (rem - 1 < LL_I2C_READ_CHUNK ? rem - 1 : LL_I2C_READ_CHUNK) : 1;
        i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_READ, (uint8_t)n, false, rem > 1 ? 0 : 1), c++);
        i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_END, 0, false, 0), c++);
        s->nrd = (uint8_t)n;
        j->rxn -= n;
        if (j->rxn == 0)
            j->phase = LL_I2C_PHASE_STOP;
#else
        if (rem <= LL_I2C_READ_CHUNK) {
            if (rem > 1)
                i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_READ, (uint8_t)(rem - 1), false, 0), c++);
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_READ, 1, false, 1), c++);
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_STOP, 0, false, 0), c++);
            s->nrd = (uint8_t)rem;
            s->stop = true;
            j->rxn = 0;
            j->phase = LL_I2C_PHASE_DONE;
        } else {
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_READ, LL_I2C_READ_CHUNK, false, 0), c++);
            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_END, 0, false, 0), c++);
            s->nrd = LL_I2C_READ_CHUNK;
            j->rxn -= LL_I2C_READ_CHUNK;
        }
#endif
        s->wire = (uint8_t)(s->nrd + 1u);
    } else {
        i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_STOP, 0, false, 0), c++);
        s->stop = true;
        j->phase = LL_I2C_PHASE_DONE;
    }
}

/* 0 when the segment completed, else -ENXIO (a NACK), -ETIMEDOUT (the SCL timeout or the deadline)
 * or -EIO (arbitration lost). */
static inline int ll_i2c_wait_segment(ll_i2c_t *x, uint64_t deadline_us, uint32_t need)
{
    uint32_t got = 0;
    bool late = false;
    for (;;) {
        got |= ll_i2c_ev_take(x);
#ifdef HAL_I2C_PROBE_BUILD
        x->tr.got = got;
#endif
        if (got & LL_I2C_EV_NACK)
            return -ENXIO;
        if (got & LL_I2C_EV_TIMEOUT)
            return -ETIMEDOUT;
        if (got & LL_I2C_EV_ARBITRATION)
            return -EIO;
        if (got & need)
            return 0;
        uint64_t now = x->env->now_us();
        if (now >= deadline_us) {
            if (late)
                return -ETIMEDOUT;
            late = true;
            (void)x->env->wait(x->ctx, LL_I2C_GRACE_MS);
            continue;
        }
        uint64_t left_ms = (deadline_us - now + 999u) / 1000u;
        (void)x->env->wait(x->ctx, (uint32_t)left_ms);
    }
}

/* After a NACK the controller waits for a command list: close the transfer with a STOP so the bus
 * is free, wait for it to complete (the interrupt, bounded), and tell the caller when it did not. */
static inline bool ll_i2c_stop_after_nack(ll_i2c_t *x)
{
    i2c_dev_t *hw = x->hw;
    if (!i2c_ll_is_bus_busy(hw))
        return true;
#ifdef HAL_I2C_PROBE_BUILD
    x->tr.stop_busy = 1;
#endif
    i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_STOP, 0, false, 0), 0);
    (void)ll_i2c_ev_take(x);
    ll_i2c_start(x);
    uint64_t deadline = x->env->now_us() + LL_I2C_STOP_WAIT_US;
    if (ll_i2c_wait_segment(x, deadline, LL_I2C_EV_COMPLETE) != 0)
        return false;
    return !i2c_ll_is_bus_busy(hw);
}

static inline int ll_i2c_run(ll_i2c_t *x, ll_i2c_job_t *j, uint32_t slack_ms)
{
    i2c_dev_t *hw = x->hw;
    int rc = 0;
    uint8_t *rxp = j->rx;

#ifdef HAL_I2C_PROBE_BUILD
    x->tr = (ll_i2c_trace_t){0};
    x->tr.sr_entry = LL_I2C_SR(hw);
    x->tr.busy_entry = i2c_ll_is_bus_busy(hw);
#endif
    if (i2c_ll_is_bus_busy(hw))
        ll_i2c_recover(x, true);

    /* The bus timing writes the SCL timeout register too (ten bus cycles): the timeout comes last. */
    if (j->probe)
        i2c_ll_master_set_bus_timing(hw, &x->clk_probe);
    i2c_ll_set_tout(hw, (int)(j->probe ? x->tout_probe_reg : x->tout_reg));
    i2c_ll_txfifo_rst(hw);
    i2c_ll_rxfifo_rst(hw);
    i2c_ll_clear_intr_mask(hw, I2C_LL_INTR_MASK);
    (void)ll_i2c_ev_take(x);
    i2c_ll_enable_intr_mask(hw, LL_I2C_EV_ALL);

    uint32_t freq_hz = j->probe ? LL_I2C_PROBE_RATE_KBPS * 1000u : x->freq_hz;
    j->phase = j->txn > 0 || j->probe ? LL_I2C_PHASE_WRITE : LL_I2C_PHASE_READ;

    while (j->phase != LL_I2C_PHASE_DONE) {
        ll_i2c_seg_t seg;
        ll_i2c_build(x, j, &seg);
        ll_i2c_start(x);
        uint64_t deadline = x->env->now_us() + ll_i2c_bound_us(seg.wire, freq_hz, slack_ms);
        rc = ll_i2c_wait_segment(x, deadline, seg.stop ? LL_I2C_EV_COMPLETE : LL_I2C_EV_END);
        if (rc)
            break;
        if (seg.nrd) {
            i2c_ll_read_rxfifo(hw, rxp, seg.nrd);
            rxp += seg.nrd;
        }
    }

#ifdef HAL_I2C_PROBE_BUILD
    if (rc) {
        x->tr.rc = rc;
        x->tr.phase = j->phase;
        x->tr.sr_fail = LL_I2C_SR(hw);
        x->tr.raw_fail = LL_I2C_RAW(hw);
        x->tr.busy_fail = i2c_ll_is_bus_busy(hw);
        for (int i = 0; i < 4; i++)
            x->tr.cmd_fail[i] = LL_I2C_CMD(hw, i);
    }
#endif
    if (rc == -ENXIO) {
        i2c_ll_txfifo_rst(hw);
        i2c_ll_rxfifo_rst(hw);
        i2c_ll_clear_intr_mask(hw, I2C_LL_INTR_MASK);
        bool stopped = ll_i2c_stop_after_nack(x);
#ifdef HAL_I2C_PROBE_BUILD
        x->tr.stop_ok = stopped;
#endif
        if (!stopped)
            ll_i2c_recover(x, true);
#if LL_I2C_HW_RECOVER
        else if (!j->probe)
            /* A NACK that aborts a WRITE with bytes still to send leaves the controller in a state where
             * the next write-then-read fails (seen on the Guition, an ESP32-P4: ESP-IDF's driver resets
             * the state machine after every failed transfer, i2c_master.c `err:`). The bus is already
             * idle here, so no bus clear. */
            i2c_ll_master_fsm_rst(hw);
#elif !LL_I2C_STOP_INDEP
        else if (!j->probe)
            /* The same fault on the ESP32-S3 (seen on the T-Embed): ESP-IDF resets the whole block there
             * (the !I2C_LL_SUPPORT_HW_FSM_RST branch of s_i2c_hw_fsm_reset), so the peripheral reset and
             * the set-up, and no bus clear: the bus is idle. */
            ll_i2c_recover(x, false);
#endif
    } else if (rc) {
        ll_i2c_recover(x, true);
    }
#ifdef HAL_I2C_PROBE_BUILD
    if (rc) {
        x->tr.sr_end = LL_I2C_SR(hw);
        x->tr.busy_end = i2c_ll_is_bus_busy(hw);
        for (int i = 0; i < 4; i++)
            x->tr.cmd_end[i] = LL_I2C_CMD(hw, i);
    }
#endif

    i2c_ll_disable_intr_mask(hw, I2C_LL_INTR_MASK);
    i2c_ll_clear_intr_mask(hw, I2C_LL_INTR_MASK);
    (void)ll_i2c_ev_take(x);
    if (j->probe)
        i2c_ll_master_set_bus_timing(hw, &x->clk_run);
    return rc;
}

/* A write, a read, or a write then a read after a repeated start. 0, or a negative errno:
 * -ENXIO for a NACK, -ETIMEDOUT, -EIO. */
static inline int ll_i2c_xfer(ll_i2c_t *x, uint8_t addr, const uint8_t *tx, uint32_t txn,
                              uint8_t *rx, uint32_t rxn, uint32_t slack_ms)
{
    if (txn == 0 && rxn == 0)
        return 0;
    ll_i2c_job_t j = {.tx = tx, .txn = txn, .rx = rx, .rxn = rxn, .addr = addr};
    return ll_i2c_run(x, &j, slack_ms);
}

/* The address byte alone: 0 when something acknowledged it. */
static inline int ll_i2c_probe(ll_i2c_t *x, uint8_t addr, uint32_t slack_ms)
{
    ll_i2c_job_t j = {.addr = addr, .probe = true};
    return ll_i2c_run(x, &j, slack_ms);
}
