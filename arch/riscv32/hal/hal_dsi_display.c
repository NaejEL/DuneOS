/*
 * duneos/hal_dsi_display.h on the ESP32-P4's DSI host, bridge and PHY (hal/mipi_dsi_*_ll.h), one channel of its
 * AXI DMA (hal/dw_gdma_ll.h) and its pixel accelerator (ll_ppa.c). ADR 085.
 *
 * The DMA carries one whole frame from PSRAM to the bridge and stops. Its interrupt starts the next one in the
 * blanking, from internal RAM: a flash write must not make it late. The buffer to show next is changed under
 * the lock that interrupt takes, so a swap is always at a frame's edge.
 */
#include "duneos/hal_dsi_display.h"

#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "ll_dsi_timing.h"
#include "ll_idf.h"
#include "ll_ppa.h"

#include "esp_attr.h"
#include "esp_ldo_regulator.h"
#include "esp_private/cache_utils.h"
#include "hal/cache_ll.h"
#include "hal/dw_gdma_ll.h"
#include "hal/mipi_dsi_brg_ll.h"
#include "hal/mipi_dsi_host_ll.h"
#include "hal/mipi_dsi_ll.h"
#include "hal/mipi_dsi_periph.h"
#include "hal/mipi_dsi_phy_ll.h"
#include "sdkconfig.h"
#include "soc/interrupts.h"
#include "soc/reg_base.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "duneos/dsi";

#define HOST            MIPI_DSI_LL_GET_HOST(0)
#define BRIDGE          MIPI_DSI_LL_GET_BRG(0)
#define DMA             DW_GDMA_LL_GET_HW(0)
#define DMA_CH          0
#define CHANNEL         0u                      /* the virtual channel of the link */
#define RGB565_BYTES    2u
#define LINE            CONFIG_CACHE_L2_CACHE_LINE_SIZE
#define ROOM(bytes)     (((bytes) + LINE - 1u) & ~(size_t)(LINE - 1u))
#define UNCACHED(p)     ((void *)CACHE_LL_L2MEM_NON_CACHE_ADDR(p))

#define LINK_WAIT_MS    100
#define FIFO_WAIT_US    20000u                  /* a full FIFO leaves in about 1 ms at the slow rate */
#define POLL_US         10u
#define FLIP_WAIT_MS    100

/* What ESP-IDF 6.1.1's driver asks of the link, in the units of its registers. */
#define TIMEOUT_CLOCK_HZ   10000000u
#define ESCAPE_CLOCK_HZ    18000000u
#define LP_RX_TIMEOUT      0x7FFFu
#define DATA_HS_TO_LP      50u
#define DATA_LP_TO_HS      104u
#define CLOCK_HS_TO_LP     46u
#define CLOCK_LP_TO_HS     128u
#define READ_MAX_CYCLES    6000u
#define STOP_WAIT          0x3Fu
#define BRIDGE_BURST       256u
#define BRIDGE_EMPTY       (1024u - BRIDGE_BURST)
#define DMA_BURST_LEN      16u
#define DMA_WORD_BYTES     8u
#define DMA_FROM_MEMORY    5u                   /* requests on their way at once */
#define DMA_TO_BRIDGE      2u

#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
#define PLL_SOURCE MIPI_DSI_PHY_PLLREF_CLK_SRC_DEFAULT_LEGACY
#else
#define PLL_SOURCE MIPI_DSI_PHY_PLLREF_CLK_SRC_DEFAULT
#endif

static struct {
    esp_ldo_channel_handle_t  ldo;
    bool                      link, video, scanning;
    ll_dsi_pll_t              pll;
    intr_handle_t             frame_intr, bridge_intr;
    uint16_t                  w, h;
    size_t                    bytes;
    uint16_t                 *fb[2];
    dw_gdma_link_list_item_t *item[2];          /* one descriptor for each buffer, by the DMA's address */
    osal_sem_t                edge;
    uint32_t                  asked_at;         /* the frame count when the swap was asked for */
    bool                      told;
    bool                      rotator;
} s;

/* Shared with the frame interrupt. */
static osal_spinlock_t   s_lock = OSAL_SPINLOCK_INIT;
static uint8_t           s_next;
static volatile uint32_t s_frames;
static volatile uint32_t s_starved;

/* ----- the link ----- */

static bool link_ready(uint8_t lanes)
{
    return mipi_dsi_phy_ll_is_pll_locked(HOST) && mipi_dsi_phy_ll_are_lanes_stopped(HOST, lanes);
}

static void phy_write(uint8_t reg, uint8_t value)
{
    mipi_dsi_phy_ll_write_clock(HOST, 0, false);
    mipi_dsi_phy_ll_write_reg_addr(HOST, reg);
    mipi_dsi_phy_ll_write_clock(HOST, 1, false);
    mipi_dsi_phy_ll_write_clock(HOST, 0, false);
    mipi_dsi_phy_ll_write_reg_val(HOST, value);
    mipi_dsi_phy_ll_write_clock(HOST, 1, false);
    mipi_dsi_phy_ll_write_clock(HOST, 0, false);
}

static int pll_setup(uint16_t lane_mbps)
{
    enum { REG_RANGE = 0x44, REG_FAST = 0x22, REG_USE_MN = 0x19, REG_N = 0x17, REG_M = 0x18 };
    if (!ll_dsi_pll(&s.pll, ll_clk_src_hz(PLL_SOURCE, false), lane_mbps))
        return -EINVAL;
    uint8_t range = 0;
    for (size_t i = 0; i < num_of_soc_mipi_dsi_phy_pll_ranges; i++) {
        const soc_mipi_dsi_phy_pll_freq_range_t *r = &soc_mipi_dsi_phy_pll_ranges[i];
        if (lane_mbps >= r->start_mbps && lane_mbps <= r->end_mbps)
            range = r->hs_freq_range_sel;
    }
    const uint32_t m = s.pll.m - 1u;
    phy_write(REG_RANGE, (uint8_t)(range << 1));
    phy_write(REG_FAST, lane_mbps >= 1000 ? 0x88 : 0x80);
    phy_write(REG_USE_MN, 0x30);
    phy_write(REG_N, (uint8_t)(s.pll.n - 1u));
    phy_write(REG_M, (uint8_t)(m & 0x1F));
    phy_write(REG_M, (uint8_t)(0x80 | ((m >> 5) & 0x0F)));
    return 0;
}

static int link_open(const duneos_hal_dsi_cfg_t *cfg)
{
    if (!cfg->lanes || cfg->lanes > MIPI_DSI_LL_MAX_DATA_LANES || cfg->lane_mbps < MIPI_DSI_LL_MIN_PHY_MBPS ||
        cfg->lane_mbps > MIPI_DSI_LL_MAX_PHY_MBPS)
        return -EINVAL;
    s.link = true;
    if (!ll_clk_src_enable(PLL_SOURCE) | !ll_clk_src_enable(MIPI_DSI_PHY_CFG_CLK_SRC_DEFAULT))
        return -EIO;
    LL_PERIPH_ATOMIC() {
        mipi_dsi_ll_enable_bus_clock(0, true);
        mipi_dsi_ll_reset_register(0);
        mipi_dsi_ll_set_phy_config_clock_source(0, MIPI_DSI_PHY_CFG_CLK_SRC_DEFAULT);
        mipi_dsi_ll_enable_phy_config_clock(0, true);
        mipi_dsi_ll_set_phy_pllref_clock_source(0, PLL_SOURCE);
        mipi_dsi_ll_set_phy_pll_ref_clock_div(0, 1);
        mipi_dsi_ll_enable_phy_pllref_clock(0, true);
    }
    mipi_dsi_phy_ll_set_data_lane_number(HOST, cfg->lanes);
    mipi_dsi_host_ll_power_on_off(HOST, true);
    mipi_dsi_phy_ll_power_on_off(HOST, true);
    mipi_dsi_phy_ll_reset(HOST);
    mipi_dsi_phy_ll_enable_clock_lane(HOST, true);
    mipi_dsi_phy_ll_force_pll(HOST, true);
    mipi_dsi_brg_ll_reset(BRIDGE);
    int rc = pll_setup(cfg->lane_mbps);
    if (rc)
        return rc;
    for (int ms = 0; !link_ready(cfg->lanes); ms++) {
        if (ms == LINK_WAIT_MS) {
            klog_e(TAG, "the link does not start: pll %s", mipi_dsi_phy_ll_is_pll_locked(HOST) ? "locked" : "unlocked");
            return -ETIMEDOUT;
        }
        osal_delay_ms(1);
    }

    const uint32_t byte_hz = cfg->lane_mbps * 125000u;
    mipi_dsi_host_ll_enable_video_mode(HOST, false);
    mipi_dsi_host_ll_set_clock_lane_state(HOST, MIPI_DSI_LL_CLOCK_LANE_STATE_AUTO);
    mipi_dsi_phy_ll_set_switch_time(HOST, DATA_HS_TO_LP, DATA_LP_TO_HS, CLOCK_HS_TO_LP, CLOCK_LP_TO_HS);
    mipi_dsi_host_ll_enable_rx_crc(HOST, true);
    mipi_dsi_host_ll_enable_rx_ecc(HOST, true);
    mipi_dsi_host_ll_enable_tx_eotp(HOST, true, false);
    mipi_dsi_host_ll_set_timeout_clock_division(HOST, ll_dsi_round(byte_hz, TIMEOUT_CLOCK_HZ));
    mipi_dsi_host_ll_set_escape_clock_division(HOST, ll_dsi_round(byte_hz, ESCAPE_CLOCK_HZ));
    mipi_dsi_host_ll_set_timeout_count(HOST, 0, LP_RX_TIMEOUT, 0, 0, 0, 0, 0);
    mipi_dsi_phy_ll_set_max_read_time(HOST, READ_MAX_CYCLES);
    mipi_dsi_phy_ll_set_stop_wait_time(HOST, STOP_WAIT);
    return 0;
}

static void link_close(void)
{
    if (!s.link)
        return;
    s.link = false;
    LL_PERIPH_ATOMIC() {
        mipi_dsi_ll_enable_bus_clock(0, true);      /* an open that failed early had not */
    }
    mipi_dsi_phy_ll_power_on_off(HOST, false);
    mipi_dsi_host_ll_power_on_off(HOST, false);
    LL_PERIPH_ATOMIC() {
        mipi_dsi_ll_enable_phy_pllref_clock(0, false);
        mipi_dsi_ll_enable_phy_config_clock(0, false);
        mipi_dsi_ll_enable_bus_clock(0, false);
    }
    ll_clk_src_disable(PLL_SOURCE);
    ll_clk_src_disable(MIPI_DSI_PHY_CFG_CLK_SRC_DEFAULT);
}

/* ----- commands: slow lanes, every one acknowledged ----- */

static void commands_setup(void)
{
    mipi_dsi_host_ll_enable_te_ack(HOST, false);
    mipi_dsi_host_ll_enable_cmd_ack(HOST, true);
    for (uint8_t params = 0; params < 3; params++) {
        mipi_dsi_host_ll_set_gen_short_wr_speed_mode(HOST, params, MIPI_DSI_LL_TRANS_SPEED_LP);
        mipi_dsi_host_ll_set_gen_short_rd_speed_mode(HOST, params, MIPI_DSI_LL_TRANS_SPEED_LP);
    }
    mipi_dsi_host_ll_set_gen_long_wr_speed_mode(HOST, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_dcs_short_wr_speed_mode(HOST, 0, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_dcs_short_wr_speed_mode(HOST, 1, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_dcs_long_wr_speed_mode(HOST, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_dcs_short_rd_speed_mode(HOST, 0, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_mrps_speed_mode(HOST, MIPI_DSI_LL_TRANS_SPEED_LP);
}

/* Waits while `busy`; -ETIMEDOUT after the limit, or as soon as the host gives a read up. */
static int wait_while(bool (*busy)(dsi_host_dev_t *), bool reading)
{
    for (uint32_t us = 0; busy(HOST); us += POLL_US) {
        if (us >= FIFO_WAIT_US || (reading && mipi_dsi_host_ll_is_lp_rx_timeout(HOST)))
            return -ETIMEDOUT;
        duneos_hal_delay_us(POLL_US);
    }
    return 0;
}

static int header_send(mipi_dsi_data_type_t type, uint32_t value)
{
    int rc = wait_while(mipi_dsi_host_ll_gen_is_cmd_fifo_full, false);
    if (rc == 0)
        mipi_dsi_host_ll_gen_set_packet_header(HOST, CHANNEL, type, (uint8_t)(value >> 8), (uint8_t)value);
    return rc;
}

int duneos_hal_dsi_cmd(uint8_t cmd, const uint8_t *params, size_t n)
{
    if (!s.link)
        return -ENODEV;
    if ((n && !params) || n >= UINT16_MAX)
        return -EINVAL;
    if (n == 0)
        return header_send(MIPI_DSI_DT_DCS_SHORT_WRITE_0, cmd);
    if (n == 1)
        return header_send(MIPI_DSI_DT_DCS_SHORT_WRITE_1, (uint32_t)params[0] << 8 | cmd);

    uint32_t word = cmd;
    size_t at = 1;                              /* bytes of the packet put in words so far */
    for (size_t i = 0; i < n; i++, at++) {
        word |= (uint32_t)params[i] << 8 * (at % 4u);
        if (at % 4u == 3u || i == n - 1u) {
            int rc = wait_while(mipi_dsi_host_ll_gen_is_write_fifo_full, false);
            if (rc)
                return rc;
            mipi_dsi_host_ll_gen_write_payload_fifo(HOST, word);
            word = 0;
        }
    }
    return header_send(MIPI_DSI_DT_DCS_LONG_WRITE, (uint32_t)at);
}

/* The host leaves the video mode for a read: before the scan-out starts only. */
int duneos_hal_dsi_read(uint8_t cmd, uint8_t *out, size_t n)
{
    if (!s.link)
        return -ENODEV;
    if (!out || !n || n > UINT16_MAX)
        return -EINVAL;
    if (s.scanning)
        return -EBUSY;
    int rc = header_send(MIPI_DSI_DT_SET_MAXIMUM_RETURN_PKT, (uint32_t)n);
    if (rc)
        return rc;
    mipi_dsi_host_ll_enable_video_mode(HOST, false);
    mipi_dsi_host_ll_enable_bta(HOST, true);
    mipi_dsi_host_ll_gen_set_rx_vcid(HOST, CHANNEL);
    rc = header_send(MIPI_DSI_DT_DCS_READ_0, cmd);
    if (rc == 0) rc = wait_while(mipi_dsi_host_ll_gen_is_read_cmd_busy, true);
    if (rc == 0) rc = wait_while(mipi_dsi_host_ll_gen_is_read_fifo_empty, true);
    if (rc)
        return rc;
    size_t got = 0;
    while (!mipi_dsi_host_ll_gen_is_read_fifo_empty(HOST)) {
        uint32_t word = mipi_dsi_host_ll_gen_read_payload_fifo(HOST);
        for (int i = 0; i < 4 && got < n; i++)
            out[got++] = (uint8_t)(word >> 8 * i);
    }
    return 0;
}

/* ----- the DMA of the scan-out ----- */

static void IRAM_ATTR frame_send(unsigned idx)
{
    dw_gdma_link_list_item_t *item = s.item[idx];
    dw_gdma_ll_lli_set_block_markers(UNCACHED(item), false, true, true);    /* the DMA took the last mark away */
    dw_gdma_ll_channel_set_link_list_master_port(DMA, DMA_CH, DW_GDMA_LL_MASTER_PORT_MEMORY);
    dw_gdma_ll_channel_set_link_list_head_addr(DMA, DMA_CH, (uint32_t)(uintptr_t)item);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    dw_gdma_ll_channel_enable(DMA, DMA_CH, true);
}

static void IRAM_ATTR on_frame(void *arg)
{
    (void)arg;
    uint32_t events = dw_gdma_ll_channel_get_intr_status(DMA, DMA_CH);
    dw_gdma_ll_channel_clear_intr(DMA, DMA_CH, events);
    if (!(events & DW_GDMA_LL_CHANNEL_EVENT_DMA_TFR_DONE))
        return;
    osal_critical_enter_isr(&s_lock);
    frame_send(s_next);
    s_frames++;
    osal_critical_exit_isr(&s_lock);
    mipi_dsi_brg_ll_enable_interrupt(BRIDGE, MIPI_DSI_BRG_LL_EVENT_UNDERRUN, true);
    /* The semaphore's code is in the flash. A waiter that misses this edge is woken by the next. */
    if (s.edge && spi_flash_cache_enabled()) {
        bool woken = false;
        osal_sem_give_from_isr(s.edge, &woken);
        osal_yield_from_isr(woken);
    }
}

static void item_setup(dw_gdma_link_list_item_t *item, const uint16_t *fb)
{
    const uint32_t from = (uint32_t)(uintptr_t)fb, to = MIPI_DSI_BRG_MEM_BASE;
    dw_gdma_ll_lli_set_next_item_addr(item, 0);
    dw_gdma_ll_lli_set_link_list_master_port(item, DW_GDMA_LL_MASTER_PORT_MEMORY);
    dw_gdma_ll_lli_set_src_addr(item, from);
    dw_gdma_ll_lli_set_dst_addr(item, to);
    dw_gdma_ll_lli_set_trans_block_size(item, s.bytes / DMA_WORD_BYTES);
    dw_gdma_ll_lli_set_src_master_port(item, from);
    dw_gdma_ll_lli_set_dst_master_port(item, to);
    dw_gdma_ll_lli_set_src_trans_width(item, DW_GDMA_TRANS_WIDTH_64);
    dw_gdma_ll_lli_set_dst_trans_width(item, DW_GDMA_TRANS_WIDTH_64);
    dw_gdma_ll_lli_set_src_burst_items(item, DW_GDMA_BURST_ITEMS_512);
    dw_gdma_ll_lli_set_dst_burst_items(item, DW_GDMA_BURST_ITEMS_256);
    dw_gdma_ll_lli_set_src_burst_mode(item, DW_GDMA_BURST_MODE_INCREMENT);
    dw_gdma_ll_lli_set_dst_burst_mode(item, DW_GDMA_BURST_MODE_FIXED);
    dw_gdma_ll_lli_set_src_burst_len(item, DMA_BURST_LEN);
    dw_gdma_ll_lli_set_dst_burst_len(item, DMA_BURST_LEN);
    dw_gdma_ll_lli_enable_src_periph_status_write_back(item, false);
    dw_gdma_ll_lli_enable_dst_periph_status_write_back(item, false);
}

static int dma_open(void)
{
    for (unsigned i = 0; i < 2; i++) {
        if (!s.fb[i])
            continue;
        s.item[i] = osal_mem_aligned_alloc(DW_GDMA_LL_LINK_LIST_ALIGNMENT, sizeof(*s.item[i]), OSAL_MEM_DMA);
        if (!s.item[i])
            return -ENOMEM;
        memset(s.item[i], 0, sizeof(*s.item[i]));
        if (!ll_cache_forget(s.item[i], sizeof(*s.item[i])))
            return -EIO;
        item_setup(UNCACHED(s.item[i]), s.fb[i]);
    }
    LL_PERIPH_ATOMIC() {
        dw_gdma_ll_enable_bus_clock(0, true);
        dw_gdma_ll_reset_register(0);
    }
    dw_gdma_ll_reset(DMA);
    dw_gdma_ll_enable_controller(DMA, true);
    dw_gdma_ll_enable_intr_global(DMA, true);

    dw_gdma_ll_channel_set_trans_flow(DMA, DMA_CH, DW_GDMA_ROLE_MEM, DW_GDMA_ROLE_PERIPH_DSI, DW_GDMA_FLOW_CTRL_SELF);
    dw_gdma_ll_channel_set_src_multi_block_type(DMA, DMA_CH, DW_GDMA_BLOCK_TRANSFER_LIST);
    dw_gdma_ll_channel_set_dst_multi_block_type(DMA, DMA_CH, DW_GDMA_BLOCK_TRANSFER_LIST);
    dw_gdma_ll_channel_set_src_handshake_interface(DMA, DMA_CH, DW_GDMA_HANDSHAKE_HW);
    dw_gdma_ll_channel_set_dst_handshake_interface(DMA, DMA_CH, DW_GDMA_HANDSHAKE_HW);
    dw_gdma_ll_channel_set_dst_handshake_periph(DMA, DMA_CH, DW_GDMA_ROLE_PERIPH_DSI);
    dw_gdma_ll_channel_set_priority(DMA, DMA_CH, 1);
    dw_gdma_ll_channel_set_src_outstanding_limit(DMA, DMA_CH, DMA_FROM_MEMORY);
    dw_gdma_ll_channel_set_dst_outstanding_limit(DMA, DMA_CH, DMA_TO_BRIDGE);
    dw_gdma_ll_channel_set_src_periph_status_addr(DMA, DMA_CH, 0);
    dw_gdma_ll_channel_set_dst_periph_status_addr(DMA, DMA_CH, 0);
    dw_gdma_ll_channel_enable_intr_generation(DMA, DMA_CH, UINT32_MAX, true);
    dw_gdma_ll_channel_enable_intr_propagation(DMA, DMA_CH, UINT32_MAX, false);
    dw_gdma_ll_channel_clear_intr(DMA, DMA_CH, UINT32_MAX);
    dw_gdma_ll_channel_enable_intr_propagation(DMA, DMA_CH, DW_GDMA_LL_CHANNEL_EVENT_DMA_TFR_DONE, true);
    return ll_intr_alloc(ETS_DW_GDMA_INTR_SOURCE, ESP_INTR_FLAG_LOWMED | ESP_INTR_FLAG_IRAM, on_frame, NULL,
                         &s.frame_intr) == ESP_OK ? 0 : -ENOMEM;
}

static void dma_close(void)
{
    if (s.frame_intr) {
        dw_gdma_ll_channel_enable_intr_propagation(DMA, DMA_CH, UINT32_MAX, false);
        (void)ll_intr_free(s.frame_intr);
        s.frame_intr = NULL;
        dw_gdma_ll_channel_enable(DMA, DMA_CH, false);
        dw_gdma_ll_enable_intr_global(DMA, false);
        dw_gdma_ll_enable_controller(DMA, false);
    }
    LL_PERIPH_ATOMIC() {
        dw_gdma_ll_enable_bus_clock(0, false);
    }
    for (unsigned i = 0; i < 2; i++) {
        osal_mem_free(s.item[i]);
        s.item[i] = NULL;
    }
}

/* ----- the video ----- */

/* The memory was too slow for the pixels. Said once a frame: on_frame() asks for it again. */
static void on_bridge(void *arg)
{
    (void)arg;
    mipi_dsi_brg_ll_enable_interrupt(BRIDGE, MIPI_DSI_BRG_LL_EVENT_UNDERRUN, false);
    mipi_dsi_brg_ll_clear_interrupt_status(BRIDGE, MIPI_DSI_BRG_LL_EVENT_UNDERRUN);
    s_starved++;
}

static int video_open(const duneos_hal_dsi_cfg_t *cfg)
{
    const uint32_t src_hz = ll_clk_src_hz(MIPI_DSI_DPI_CLK_SRC_DEFAULT, false);
    if (!cfg->dpi_clock_hz || !src_hz)
        return -EINVAL;
    const uint32_t div = ll_dsi_pixel_div(src_hz, cfg->dpi_clock_hz);
    ll_dsi_line_t bridge = {
        .sync = cfg->hsync_pulse, .back = cfg->hsync_back, .active = cfg->panel_w, .front = cfg->hsync_front,
    };
    const ll_dsi_line_t host = ll_dsi_host_line(&bridge, &s.pll, cfg->dpi_clock_hz);
    if (div > MIPI_DSI_LL_MAX_DPI_CLK_DIV ||
        !ll_dsi_bridge_line(&bridge, src_hz, div, cfg->dpi_clock_hz, MIPI_DSI_BRG_HTOTAL_MAX))
        return -EINVAL;

    s.video = true;
    if (!ll_clk_src_enable(MIPI_DSI_DPI_CLK_SRC_DEFAULT))
        return -EIO;
    LL_PERIPH_ATOMIC() {
        mipi_dsi_ll_set_dpi_clock_source(0, MIPI_DSI_DPI_CLK_SRC_DEFAULT);
        mipi_dsi_ll_set_dpi_clock_div(0, div);
        mipi_dsi_ll_enable_dpi_clock(0, true);
    }
    if (ll_intr_alloc(ETS_DSI_BRIDGE_INTR_SOURCE, ESP_INTR_FLAG_LOWMED, on_bridge, NULL, &s.bridge_intr) != ESP_OK)
        return -ENOMEM;

    mipi_dsi_host_ll_dpi_set_vcid(HOST, CHANNEL);
    mipi_dsi_host_ll_dpi_set_color_coding(HOST, LCD_COLOR_FMT_RGB565, 0);
    mipi_dsi_host_ll_dpi_set_timing_polarity(HOST, false, false, false, false, false);
    mipi_dsi_host_ll_dpi_enable_lp_horizontal_timing(HOST, true, true);
    mipi_dsi_host_ll_dpi_enable_lp_vertical_timing(HOST, true, true, true, true);
    mipi_dsi_host_ll_dpi_enable_lp_command(HOST, true);
    mipi_dsi_host_ll_dpi_enable_frame_ack(HOST, true);
    mipi_dsi_host_ll_dpi_set_video_burst_type(HOST, MIPI_DSI_VIDEO_BURST_WITH_SYNC_PULSES);
    mipi_dsi_host_ll_dpi_set_video_packet_pixel_num(HOST, cfg->panel_w);
    mipi_dsi_host_ll_dpi_set_trunks_num(HOST, 0);
    mipi_dsi_host_ll_dpi_set_null_packet_size(HOST, 0);
    mipi_dsi_host_ll_dpi_set_horizontal_timing(HOST, host.sync, host.back, host.active, host.front);
    mipi_dsi_brg_ll_set_horizontal_timing(BRIDGE, bridge.sync, bridge.back, bridge.active, bridge.front);
    mipi_dsi_host_ll_dpi_set_vertical_timing(HOST, cfg->vsync_pulse, cfg->vsync_back, cfg->panel_h, cfg->vsync_front);
    mipi_dsi_brg_ll_set_vertical_timing(BRIDGE, cfg->vsync_pulse, cfg->vsync_back, cfg->panel_h, cfg->vsync_front);

    mipi_dsi_brg_ll_set_num_pixel_bits(BRIDGE, s.bytes * 8u);
    mipi_dsi_brg_ll_set_underrun_discard_count(BRIDGE, (uint32_t)cfg->vsync_pulse + cfg->vsync_back + cfg->panel_h +
                                                       cfg->vsync_front);
    mipi_dsi_brg_ll_set_input_color_format(BRIDGE, LCD_COLOR_FMT_RGB565);
    mipi_dsi_brg_ll_set_output_color_format(BRIDGE, LCD_COLOR_FMT_RGB565, 0);
    mipi_dsi_brg_ll_set_flow_controller(BRIDGE, MIPI_DSI_LL_FLOW_CONTROLLER_DMA);
    mipi_dsi_brg_ll_set_multi_block_number(BRIDGE, 1);
    mipi_dsi_brg_ll_set_burst_len(BRIDGE, BRIDGE_BURST);
    mipi_dsi_brg_ll_set_empty_threshold(BRIDGE, BRIDGE_EMPTY);
    mipi_dsi_brg_ll_enable(BRIDGE, true);
    mipi_dsi_brg_ll_update_dpi_config(BRIDGE);
    return 0;
}

static void video_close(void)
{
    if (!s.video)
        return;
    s.video = false;
    mipi_dsi_brg_ll_enable_interrupt(BRIDGE, MIPI_DSI_BRG_LL_EVENT_UNDERRUN, false);
    if (s.bridge_intr)
        (void)ll_intr_free(s.bridge_intr);
    s.bridge_intr = NULL;
    mipi_dsi_brg_ll_enable(BRIDGE, false);
    LL_PERIPH_ATOMIC() {
        mipi_dsi_ll_enable_dpi_clock(0, false);
    }
    ll_clk_src_disable(MIPI_DSI_DPI_CLK_SRC_DEFAULT);
}

/* ----- the contract of hal_dsi_display.h ----- */

void duneos_hal_dsi_close(void)
{
    if (s.rotator)
        ll_ppa_close();
    video_close();
    dma_close();
    link_close();
    for (unsigned i = 0; i < 2; i++)
        osal_mem_free(s.fb[i]);
    if (s.edge)
        osal_sem_destroy(s.edge);
    if (s.ldo)
        esp_ldo_release_channel(s.ldo);
    memset(&s, 0, sizeof(s));
}

int duneos_hal_dsi_open(const duneos_hal_dsi_cfg_t *cfg)
{
    if (!cfg || s.link)
        return -EINVAL;
    s.w = cfg->panel_w;
    s.h = cfg->panel_h;
    s.bytes = (size_t)s.w * s.h * RGB565_BYTES;
    if (!s.bytes || s.bytes % DMA_WORD_BYTES)
        return -EINVAL;

    const esp_ldo_channel_config_t ldo = { .chan_id = cfg->ldo_chan, .voltage_mv = cfg->ldo_mv };
    int rc = esp_ldo_acquire_channel(&ldo, &s.ldo) == ESP_OK ? 0 : -EIO;
    if (rc == 0) rc = link_open(cfg);
    if (rc == 0) commands_setup();
    for (unsigned i = 0; rc == 0 && i < (cfg->num_fbs == 2 ? 2u : 1u); i++) {
        s.fb[i] = osal_mem_aligned_alloc(LINE, ROOM(s.bytes), OSAL_MEM_EXTERNAL);
        if (!s.fb[i]) {
            rc = -ENOMEM;
            break;
        }
        memset(s.fb[i], 0, s.bytes);
        ll_cache_write_back(s.fb[i], s.bytes);
    }
    if (rc == 0 && cfg->num_fbs == 2 && !(s.edge = osal_sem_create_binary())) rc = -ENOMEM;
    if (rc == 0) rc = dma_open();
    if (rc == 0) rc = video_open(cfg);
    if (rc) {
        duneos_hal_dsi_close();
        return rc;
    }
    s.rotator = ll_ppa_open() == 0;
    return 0;
}

int duneos_hal_dsi_start(void)
{
    if (!s.video)
        return -ENODEV;
    s_frames = 0;
    s_next = 0;
    s.scanning = true;
    frame_send(0);
    mipi_dsi_host_ll_enable_video_mode(HOST, true);
    mipi_dsi_brg_ll_enable_dpi_output(BRIDGE, true);
    mipi_dsi_brg_ll_update_dpi_config(BRIDGE);
    mipi_dsi_brg_ll_enable_interrupt(BRIDGE, MIPI_DSI_BRG_LL_EVENT_UNDERRUN, true);
    return 0;
}

uint16_t *duneos_hal_dsi_framebuffer(unsigned idx, size_t *bytes)
{
    if (idx > 1 || !s.fb[idx])
        return NULL;
    if (bytes)
        *bytes = s.bytes;
    return s.fb[idx];
}

uint16_t *duneos_hal_dsi_scanout(size_t *bytes)
{
    if (bytes)
        *bytes = s.bytes;
    return s.fb[0];
}

void duneos_hal_dsi_scanout_commit_fb(unsigned idx, uint16_t y, uint16_t h)
{
    if (idx > 1 || !s.fb[idx] || y >= s.h)
        return;
    if (h > s.h - y)
        h = (uint16_t)(s.h - y);
    ll_cache_write_back(&s.fb[idx][(size_t)y * s.w], (size_t)h * s.w * RGB565_BYTES);
    if (s_starved && !s.told) {
        s.told = true;
        klog_w(TAG, "the memory is too slow for the scan-out: %u times so far", (unsigned)s_starved);
    }
}

void duneos_hal_dsi_scanout_commit(uint16_t y, uint16_t h)
{
    duneos_hal_dsi_scanout_commit_fb(0, y, h);
}

int duneos_hal_dsi_flip_begin(unsigned idx, uint16_t y, uint16_t h)
{
    if (idx > 1 || !s.fb[idx] || !s.edge || !s.scanning)
        return -ENODEV;
    if (y >= s.h || !h)
        return -EINVAL;
    duneos_hal_dsi_scanout_commit_fb(idx, y, h);
    osal_critical_enter(&s_lock);
    s_next = (uint8_t)idx;
    s.asked_at = s_frames;
    osal_critical_exit(&s_lock);
    return 0;
}

int duneos_hal_dsi_flip_wait(void)
{
    if (!s.edge)
        return -ENODEV;
    while (s_frames == s.asked_at)
        if (osal_sem_take(s.edge, FLIP_WAIT_MS) != 0)
            return s_frames == s.asked_at ? -ETIMEDOUT : 0;
    return 0;
}

uint32_t duneos_hal_dsi_frames(void)
{
    return s_frames;
}

int duneos_hal_dsi_has_rotator(void)
{
    return s.rotator;
}

int duneos_hal_dsi_rotate(const uint16_t *src, uint16_t src_w, uint16_t src_h,
                          uint16_t bx, uint16_t by, uint16_t bw, uint16_t bh,
                          uint16_t dx, uint16_t dy, unsigned ccw_degrees)
{
    if (!s.rotator || !s.fb[0])
        return -ENOTSUP;
    if (ccw_degrees % 90u || ccw_degrees >= 360u)
        return -EINVAL;
    const ll_ppa_srm_t op = {
        .in = { .pic = src, .pic_w = src_w, .pic_h = src_h, .x = bx, .y = by, .w = bw, .h = bh,
                .format = PPA_SRM_COLOR_MODE_RGB565 },
        .out = { .pic = s.fb[0], .bytes = ROOM(s.bytes), .pic_w = s.w, .pic_h = s.h, .x = dx, .y = dy,
                 .format = PPA_SRM_COLOR_MODE_RGB565 },
        .scale_x = LL_PPA_ONE, .scale_y = LL_PPA_ONE, .quarter_turns = (uint8_t)(ccw_degrees / 90u),
    };
    return ll_ppa_srm(&op);
}
