#pragma once

/*
 * A register-level stand-in for ESP-IDF's hal/i2c_ll.h that behaves like the I2C block: the shipped
 * transfer engine (ll_i2c_xfer.h) runs against it unchanged. Command lists run when
 * i2c_ll_start_trans() is called, up to the first END, STOP or NACK, and raise the same interrupt
 * bits. It also records every way the engine could break the hardware's rules (a FIFO overrun, a
 * start without an update on the chips that need one, a list with no end, a STOP after an ACKed
 * read, the filter set after the timing) in `viol`, which the test reads.
 * Chip shape: FAKE_ESP32 (STOP is its own list, 16 commands, no update), FAKE_S3 (8 commands,
 * update before a start; a bus clear whose "done" bit is hard-wired to false, no FSM reset),
 * FAKE_P4 (the S3's, with a hardware FSM reset and a bus clear that reports when it is done).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hal/i2c_types.h"
#include "soc/soc_caps.h"

#define I2C_LL_FIFO_LEN 32

#if defined(FAKE_ESP32)
#define I2C_LL_CMD_REG_NUM 16
#define I2C_LL_CMD_RESTART 0
#define I2C_LL_CMD_WRITE   1
#define I2C_LL_CMD_READ    2
#define I2C_LL_CMD_STOP    3
#define I2C_LL_CMD_END     4
#define FAKE_NEEDS_UPDATE  0
#else
#define I2C_LL_CMD_REG_NUM 8
#define I2C_LL_CMD_RESTART 6
#define I2C_LL_CMD_WRITE   1
#define I2C_LL_CMD_READ    3
#define I2C_LL_CMD_STOP    2
#define I2C_LL_CMD_END     4
#define FAKE_NEEDS_UPDATE  1
#endif
#if defined(FAKE_P4)
#define I2C_LL_SUPPORT_HW_FSM_RST 1
#define I2C_LL_SUPPORT_HW_CLR_BUS 1
#define I2C_LL_RESET_SLV_SCL_PULSE_NUM_DEFAULT 9
#elif defined(FAKE_S3)
#define I2C_LL_SUPPORT_HW_CLR_BUS 1
#define I2C_LL_RESET_SLV_SCL_PULSE_NUM_DEFAULT 9
#endif

typedef enum {
    I2C_LL_INTR_NACK = (1 << 10),
    I2C_LL_INTR_TIMEOUT = (1 << 8),
    I2C_LL_INTR_MST_COMPLETE = (1 << 7),
    I2C_LL_INTR_ARBITRATION = (1 << 5),
    I2C_LL_INTR_END_DETECT = (1 << 3),
} i2c_ll_master_intr_t;
#define I2C_LL_INTR_MASK 0x3fffu

#ifndef FAKE_TOUT_MAX
#define FAKE_TOUT_MAX 0xFFFFF
#endif
#define I2C_LL_MAX_TIMEOUT FAKE_TOUT_MAX

typedef union {
    struct {
        uint32_t byte_num : 8, ack_en : 1, ack_exp : 1, ack_val : 1, op_code : 3, reserved14 : 17, done : 1;
    };
    uint32_t val;
} i2c_ll_hw_cmd_t;

enum { FAKE_OK, FAKE_HANG, FAKE_SCL_HELD, FAKE_ARB_LOST };

typedef struct i2c_dev {
    i2c_ll_hw_cmd_t cmd[I2C_LL_CMD_REG_NUM];
    uint8_t txf[256]; int txn, txpos;
    uint8_t rxf[256]; int rxn, rxpos;
    uint32_t int_ena, int_raw;
    bool updated, bus_busy;
    /* what the engine configured */
    int master, od, arb, fifo_mode, ctrl_clock, src_set, filter, filter_set, tout, tout_at_start;
    int timing_calls, rst_count, fsm_rst_count, start_count, clr_polls, restarts, stops;
    uint32_t cal_src, cal_freq;
    /* the world */
    int mode;
    bool present[128], sda_stuck, stuck_visible, clr_pending, clr_never_done, nack_with_complete;
    bool nack_read[128], stop_late, busy_clear;
    int stop_hangs, read_addr_seen, cal_freq_at_start;
    uint64_t *clock, seg_cost_us;
    uint8_t mem[128][256], ptr[128];
    int nack_at_write[128];
    /* The ESP32-P4's and the ESP32-S3's controller after a NACK that aborts a WRITE with bytes still to be sent (seen on the
     * Guition): every command list that starts with a START is NACKed until the state machine is reset;
     * a one-byte address probe lets the controller out of it, as ESP-IDF's probe does. */
    bool wedged;
    int fsm_rst_while_busy;   /* state-machine resets taken while the bus was still busy */
    /* the controller's state across segments */
    bool addr_pending, in_read, first_write, last_read_acked;
    int cur;
    int writes_seen[128];
    int viol; char why[160];
} i2c_dev_t;

static inline void fake_viol(i2c_dev_t *hw, const char *msg)
{
    if (!hw->viol++)
        snprintf(hw->why, sizeof hw->why, "%s", msg);
}

static inline void i2c_ll_update(i2c_dev_t *hw) { hw->updated = true; }
static inline void i2c_ll_set_mode(i2c_dev_t *hw, i2c_bus_mode_t m) { hw->master = m == I2C_BUS_MODE_MASTER; }
static inline void i2c_ll_enable_pins_open_drain(i2c_dev_t *hw, bool e) { hw->od = e; }
static inline void i2c_ll_enable_arbitration(i2c_dev_t *hw, bool e) { hw->arb = e; }
static inline void i2c_ll_master_rx_full_ack_level(i2c_dev_t *hw, int l) { (void)hw; (void)l; }
static inline void i2c_ll_set_data_mode(i2c_dev_t *hw, i2c_trans_mode_t a, i2c_trans_mode_t b) { (void)hw; (void)a; (void)b; }
static inline void i2c_ll_enable_controller_clock(i2c_dev_t *hw, bool e) { hw->ctrl_clock = e; }
static inline void i2c_ll_enable_fifo_mode(i2c_dev_t *hw, bool e) { hw->fifo_mode = e; }
static inline void i2c_ll_txfifo_rst(i2c_dev_t *hw) { hw->txn = hw->txpos = 0; }
static inline void i2c_ll_rxfifo_rst(i2c_dev_t *hw) { hw->rxn = hw->rxpos = 0; }
static inline void i2c_ll_enable_intr_mask(i2c_dev_t *hw, uint32_t m) { hw->int_ena |= m; }
static inline void i2c_ll_disable_intr_mask(i2c_dev_t *hw, uint32_t m) { hw->int_ena &= ~m; }
static inline void i2c_ll_clear_intr_mask(i2c_dev_t *hw, uint32_t m) { hw->int_raw &= ~m; }
static inline void i2c_ll_get_intr_mask(i2c_dev_t *hw, uint32_t *st)
{
    if (hw->busy_clear) {
        hw->bus_busy = false;
        hw->busy_clear = false;
    }
    *st = hw->int_raw & hw->int_ena;
}
static inline void i2c_ll_set_tout(i2c_dev_t *hw, int t)
{
    if (t < 0 || t > I2C_LL_MAX_TIMEOUT)
        fake_viol(hw, "SCL timeout above the register's range");
    hw->tout = t;
}
static inline uint32_t i2c_ll_calculate_timeout_us_to_reg_val(uint32_t src, uint32_t us) { return (src / 1000000u) * us; }
static inline void i2c_ll_master_set_filter(i2c_dev_t *hw, uint8_t n) { hw->filter = n; hw->filter_set = 1; }
static inline void i2c_ll_master_cal_bus_clk(uint32_t src, uint32_t freq, i2c_hal_clk_config_t *c)
{
    memset(c, 0, sizeof *c);
    c->clkm_div = (uint16_t)(src / 1000000u);
    c->scl_low = c->scl_high = (uint16_t)(freq / 1000u);
}
static inline void i2c_ll_master_set_bus_timing(i2c_dev_t *hw, i2c_hal_clk_config_t *c)
{
    if (!hw->filter_set)
        fake_viol(hw, "bus timing set before the glitch filter");
    hw->timing_calls++;
    hw->cal_src = c->clkm_div;
    hw->cal_freq = c->scl_low;
    hw->tout = 10;   /* as the real function: ten bus cycles, whatever was set before */
}
static inline void i2c_ll_master_set_fractional_divider(i2c_dev_t *hw, uint8_t a, uint8_t b) { (void)hw; (void)a; (void)b; }
static inline void i2c_ll_master_write_cmd_reg(i2c_dev_t *hw, i2c_ll_hw_cmd_t c, int idx)
{
    if (idx < 0 || idx >= I2C_LL_CMD_REG_NUM) {
        fake_viol(hw, "command register out of range");
        return;
    }
    hw->cmd[idx] = c;
}
static inline void i2c_ll_write_txfifo(i2c_dev_t *hw, const uint8_t *p, uint8_t n)
{
    if (hw->txn - hw->txpos + n > I2C_LL_FIFO_LEN) {
        fake_viol(hw, "TX FIFO overrun");
        return;
    }
    memcpy(hw->txf + hw->txn, p, n);
    hw->txn += n;
}
static inline void i2c_ll_read_rxfifo(i2c_dev_t *hw, uint8_t *p, uint8_t n)
{
    if (hw->rxn - hw->rxpos < n) {
        fake_viol(hw, "RX FIFO read of bytes that are not there");
        memset(p, 0xEE, n);
        return;
    }
    memcpy(p, hw->rxf + hw->rxpos, n);
    hw->rxpos += n;
}
#define FAKE_NACK(hw)                                                                         \
    do {                                                                                      \
        (hw)->int_raw |= I2C_LL_INTR_NACK;                                                    \
        if ((hw)->nack_with_complete)                                                         \
            (hw)->int_raw |= I2C_LL_INTR_MST_COMPLETE | I2C_LL_INTR_END_DETECT;               \
    } while (0)

#if defined(FAKE_P4) || defined(FAKE_S3)
#define FAKE_WEDGE_IF_BYTES_LEFT(hw, c, k)  \
    do {                                    \
        if ((c).byte_num > (k) + 1u)        \
            (hw)->wedged = true;            \
    } while (0)
#else
#define FAKE_WEDGE_IF_BYTES_LEFT(hw, c, k) ((void)0)
#endif

static inline bool i2c_ll_is_bus_busy(i2c_dev_t *hw) { return hw->bus_busy || hw->stuck_visible; }

static inline void fake_run_list(i2c_dev_t *hw)
{
#if defined(FAKE_P4) || defined(FAKE_S3)
    if (hw->wedged && hw->cmd[0].op_code != I2C_LL_CMD_STOP) {
        const bool probe = hw->cmd[1].op_code == I2C_LL_CMD_WRITE && hw->cmd[1].byte_num == 1 &&
                           hw->cmd[2].op_code == I2C_LL_CMD_STOP;
        if (!probe) {
            FAKE_NACK(hw);
            return;
        }
        hw->wedged = false;
    }
#endif
    for (int i = 0; i < I2C_LL_CMD_REG_NUM; i++) {
        i2c_ll_hw_cmd_t c = hw->cmd[i];
        switch (c.op_code) {
        case I2C_LL_CMD_RESTART:
            hw->restarts++;
            hw->bus_busy = true;
            hw->addr_pending = true;
            break;
        case I2C_LL_CMD_WRITE:
            for (unsigned k = 0; k < c.byte_num; k++) {
                if (hw->txpos >= hw->txn) {
                    fake_viol(hw, "WRITE of bytes the TX FIFO does not hold");
                    return;
                }
                uint8_t b = hw->txf[hw->txpos++];
                const bool is_addr = hw->addr_pending;
                if (is_addr) {
                    hw->addr_pending = false;
                    hw->cur = b >> 1;
                    hw->in_read = b & 1;
                    hw->first_write = true;
                    if (hw->in_read)
                        hw->read_addr_seen++;
                    if (!hw->present[hw->cur] || (hw->in_read && hw->nack_read[hw->cur])) {
                        if (c.ack_en)
                            FAKE_NACK(hw);
                        FAKE_WEDGE_IF_BYTES_LEFT(hw, c, k);
                        return;
                    }
                } else if (hw->first_write) {
                    hw->ptr[hw->cur] = b;
                    hw->first_write = false;
                } else {
                    hw->mem[hw->cur][hw->ptr[hw->cur]++] = b;
                }
                if (!is_addr && hw->nack_at_write[hw->cur] >= 0 &&
                    hw->writes_seen[hw->cur]++ == hw->nack_at_write[hw->cur]) {
                    FAKE_NACK(hw);
                    FAKE_WEDGE_IF_BYTES_LEFT(hw, c, k);
                    return;
                }
            }
            break;
        case I2C_LL_CMD_READ:
            for (unsigned k = 0; k < c.byte_num; k++) {
                if (hw->rxn >= I2C_LL_FIFO_LEN + hw->rxpos) {
                    fake_viol(hw, "RX FIFO overrun");
                    return;
                }
                hw->rxf[hw->rxn++] = hw->mem[hw->cur][hw->ptr[hw->cur]++];
            }
            hw->last_read_acked = c.ack_val == 0;
            break;
        case I2C_LL_CMD_STOP:
            if (hw->last_read_acked)
                fake_viol(hw, "STOP after a read whose last byte was ACKed");
            hw->last_read_acked = false;
            if (hw->stop_hangs > 0) {
                hw->stop_hangs--;
                return;
            }
            hw->stops++;
            if (hw->stop_late) {
                hw->busy_clear = true;
            } else {
                hw->bus_busy = false;
            }
            hw->int_raw |= I2C_LL_INTR_MST_COMPLETE;
            return;
        case I2C_LL_CMD_END:
            hw->int_raw |= I2C_LL_INTR_END_DETECT;
            return;
        default:
            fake_viol(hw, "unknown command");
            return;
        }
    }
    fake_viol(hw, "command list with no END or STOP");
}

static inline void i2c_ll_start_trans(i2c_dev_t *hw)
{
    if (!hw->ctrl_clock)
        fake_viol(hw, "start with the controller clock off");
    if (FAKE_NEEDS_UPDATE && !hw->updated)
        fake_viol(hw, "start without an update of the registers");
    if (hw->clr_pending)
        fake_viol(hw, "a START while the hardware bus clear is still pulsing");
    hw->updated = false;
    hw->start_count++;
    hw->cal_freq_at_start = (int)hw->cal_freq;
    if (hw->clock)
        *hw->clock += hw->seg_cost_us;
    hw->tout_at_start = hw->tout;
    if (hw->mode == FAKE_HANG)
        return;
    if (hw->mode == FAKE_SCL_HELD || hw->sda_stuck) {
        hw->int_raw |= I2C_LL_INTR_TIMEOUT;
        return;
    }
    if (hw->mode == FAKE_ARB_LOST) {
        hw->int_raw |= I2C_LL_INTR_ARBITRATION;
        return;
    }
    fake_run_list(hw);
}

static inline void fake_reset_registers(i2c_dev_t *hw)
{
    hw->rst_count++;
    if (hw->bus_busy)
        hw->fsm_rst_while_busy++;
    hw->wedged = false;
    hw->master = hw->od = hw->arb = hw->fifo_mode = hw->ctrl_clock = hw->src_set = 0;
    hw->filter = hw->filter_set = hw->tout = 0;
    hw->int_ena = hw->int_raw = 0;
    hw->clr_pending = false;
    hw->bus_busy = false;
    hw->txn = hw->txpos = hw->rxn = hw->rxpos = 0;
    hw->last_read_acked = false;
}

static inline void i2c_ll_master_fsm_rst(i2c_dev_t *hw)
{
    hw->fsm_rst_count++;
    if (hw->bus_busy)
        hw->fsm_rst_while_busy++;
    hw->wedged = false;
    hw->bus_busy = false;
    hw->int_raw = 0;
    hw->txn = hw->txpos = hw->rxn = hw->rxpos = 0;
    hw->last_read_acked = false;
}
static inline void i2c_ll_master_clr_bus(i2c_dev_t *hw, uint32_t pulses, bool en)
{
    hw->clr_pending = en && pulses > 0;
    hw->clr_polls = 3;
}
static inline bool i2c_ll_master_is_bus_clear_done(i2c_dev_t *hw)
{
#if defined(FAKE_S3)
    (void)hw;
    return false;
#else
    if (hw->clr_never_done)
        return hw->clr_pending;
    if (hw->clr_pending && --hw->clr_polls <= 0) {
        hw->clr_pending = false;
        hw->sda_stuck = false;
        hw->stuck_visible = false;
    }
    return hw->clr_pending;
#endif
}
