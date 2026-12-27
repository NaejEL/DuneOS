#pragma once
/*
 * A fake of the ESP32-P4's SDMMC controller for test_hal_ll_sdmmc.c: the LL functions that ll_sdmmc_xfer.h
 * calls, over the simulated controller of sdmmc_sim.h. The types and the bits are ESP-IDF's.
 */
#include <stdbool.h>
#include <stdint.h>

#define SDMMC_LL_EVENT_IO_SLOT1  (1<<17)
#define SDMMC_LL_EVENT_IO_SLOT0  (1<<16)
#define SDMMC_LL_EVENT_EBE       (1<<15)
#define SDMMC_LL_EVENT_ACD       (1<<14)
#define SDMMC_LL_EVENT_SBE       (1<<13)
#define SDMMC_LL_EVENT_HLE       (1<<12)
#define SDMMC_LL_EVENT_FRUN      (1<<11)
#define SDMMC_LL_EVENT_HTO       (1<<10)
#define SDMMC_LL_EVENT_DTO       (1<<9)
#define SDMMC_LL_EVENT_RTO       (1<<8)
#define SDMMC_LL_EVENT_DCRC      (1<<7)
#define SDMMC_LL_EVENT_RCRC      (1<<6)
#define SDMMC_LL_EVENT_DATA_OVER (1<<3)
#define SDMMC_LL_EVENT_CMD_DONE  (1<<2)
#define SDMMC_LL_EVENT_RESP_ERR  (1<<1)
#define SDMMC_LL_EVENT_DMA_TI    (1<<0)
#define SDMMC_LL_EVENT_DMA_RI    (1<<1)
#define SDMMC_LL_EVENT_DMA_NI    (1<<8)
#define SDMMC_LL_EVENT_DMA_MASK  0x1f

typedef enum { SD_BUS_WIDTH_1_BIT = 1, SD_BUS_WIDTH_4_BIT = 4 } sd_bus_width_t;

typedef struct {
    uint32_t cmd_index: 6, response_expect: 1, response_long: 1, check_response_crc: 1, data_expected: 1, rw: 1,
             stream_mode: 1, send_auto_stop: 1, wait_complete: 1, stop_abort_cmd: 1, send_init: 1, card_num: 5,
             update_clk_reg: 1, volt_switch: 1, use_hold_reg: 1, start_command: 1;
} sdmmc_hw_cmd_t;

typedef struct {
    struct { uint32_t disable_int_on_completion: 1, last_descriptor: 1, first_descriptor: 1, second_address_chained: 1,
                      owned_by_idmac: 1; };
    struct { uint32_t buffer1_size: 13; };
    void *buffer1_ptr;
    void *next_desc_ptr;
    uint32_t reserved[10];
} sdmmc_desc_t;
_Static_assert(sizeof(sdmmc_desc_t) == 64, "one cache line, as the chip's");

typedef struct {
    uint32_t resp[4];
    uint32_t rintsts, intmask, idsts, idinten;
    uint32_t arg, bytes, desc, dma_en, data_timeout, resp_timeout;
    uint32_t blksiz;
    sdmmc_hw_cmd_t cmd;
    uint8_t  div[2], clk_en, clk_low_power, width4, ddr;
    bool     int_enable, demand, busy_reset;
} sdmmc_dev_t;

void sim_command(sdmmc_dev_t *hw);          /* the start bit was written */
bool sim_taken(sdmmc_dev_t *hw);
void sim_reset_controller(sdmmc_dev_t *hw);

static inline void sdmmc_ll_set_command_arg(sdmmc_dev_t *hw, uint32_t arg)
{
    if (sim_taken(hw)) hw->arg = arg;
    else hw->rintsts |= SDMMC_LL_EVENT_HLE;     /* locked while a command starts */
}
static inline void sdmmc_ll_set_command(sdmmc_dev_t *hw, sdmmc_hw_cmd_t c) { hw->cmd = c; if (c.start_command) sim_command(hw); }
static inline bool sdmmc_ll_is_command_taken(sdmmc_dev_t *hw) { return sim_taken(hw); }
static inline void sdmmc_ll_set_data_transfer_len(sdmmc_dev_t *hw, uint32_t n) { hw->bytes = n; }
static inline void sdmmc_ll_set_block_size(sdmmc_dev_t *hw, uint32_t n) { hw->blksiz = n; }
static inline void sdmmc_ll_set_desc_addr(sdmmc_dev_t *hw, uint32_t a) { hw->desc = a; }
static inline void sdmmc_ll_init_dma(sdmmc_dev_t *hw) { hw->idinten = SDMMC_LL_EVENT_DMA_NI | SDMMC_LL_EVENT_DMA_RI | SDMMC_LL_EVENT_DMA_TI; }
static inline void sdmmc_ll_enable_dma(sdmmc_dev_t *hw, bool on) { hw->dma_en = on; }
static inline void sdmmc_ll_stop_dma(sdmmc_dev_t *hw) { hw->dma_en = 0; }
static inline void sdmmc_ll_poll_demand(sdmmc_dev_t *hw) { hw->demand = true; }
static inline void sdmmc_ll_reset_controller(sdmmc_dev_t *hw) { sim_reset_controller(hw); }
static inline void sdmmc_ll_reset_dma(sdmmc_dev_t *hw) { (void)hw; }
static inline void sdmmc_ll_reset_fifo(sdmmc_dev_t *hw) { (void)hw; }
static inline bool sdmmc_ll_is_controller_reset_done(sdmmc_dev_t *hw) { return !hw->busy_reset; }
static inline bool sdmmc_ll_is_dma_reset_done(sdmmc_dev_t *hw) { return !hw->busy_reset; }
static inline bool sdmmc_ll_is_fifo_reset_done(sdmmc_dev_t *hw) { return !hw->busy_reset; }
static inline void sdmmc_ll_set_data_timeout(sdmmc_dev_t *hw, uint32_t n) { hw->data_timeout = n > 0xffffff ? 0xffffff : n; }
static inline void sdmmc_ll_set_response_timeout(sdmmc_dev_t *hw, uint32_t n) { hw->resp_timeout = n; }
static inline void sdmmc_ll_set_card_width(sdmmc_dev_t *hw, uint32_t slot, sd_bus_width_t w)
{
    hw->width4 = (uint8_t)(w == SD_BUS_WIDTH_4_BIT ? hw->width4 | 1u << slot : hw->width4 & ~(1u << slot));
}
static inline void sdmmc_ll_set_card_clock_div(sdmmc_dev_t *hw, uint32_t slot, uint32_t d) { hw->div[slot] = (uint8_t)d; }
static inline void sdmmc_ll_enable_card_clock(sdmmc_dev_t *hw, uint32_t slot, bool on)
{
    hw->clk_en = (uint8_t)(on ? hw->clk_en | 1u << slot : hw->clk_en & ~(1u << slot));
}
static inline void sdmmc_ll_enable_card_clock_low_power(sdmmc_dev_t *hw, uint32_t slot, bool on)
{
    hw->clk_low_power = (uint8_t)(on ? hw->clk_low_power | 1u << slot : hw->clk_low_power & ~(1u << slot));
}
static inline uint32_t sdmmc_ll_get_intr_status(sdmmc_dev_t *hw) { return hw->rintsts & hw->intmask; }
uint32_t sim_raw(sdmmc_dev_t *hw);          /* looking takes time too */
static inline uint32_t sdmmc_ll_get_interrupt_raw(sdmmc_dev_t *hw) { return sim_raw(hw); }
static inline void sdmmc_ll_enable_interrupt(sdmmc_dev_t *hw, uint32_t m, bool on) { hw->intmask = on ? hw->intmask | m : hw->intmask & ~m; }
static inline void sdmmc_ll_clear_interrupt(sdmmc_dev_t *hw, uint32_t m) { hw->rintsts &= ~m; }
static inline void sdmmc_ll_enable_global_interrupt(sdmmc_dev_t *hw, bool on) { hw->int_enable = on; }
static inline uint32_t sdmmc_ll_get_idsts_interrupt_raw(sdmmc_dev_t *hw) { return hw->idsts; }
static inline void sdmmc_ll_clear_idsts_interrupt(sdmmc_dev_t *hw, uint32_t m) { hw->idsts &= ~m; }
