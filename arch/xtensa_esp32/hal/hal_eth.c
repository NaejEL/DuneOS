/*
 * Ethernet HAL backend for the ESP32's own MAC over RMII — duneos/hal_eth.h on the EMAC's
 * low-level layer (hal/emac_ll.h), not on ESP-IDF's esp_eth (ADR 085). The PHY behind MDIO is
 * duneos/eth_phy.h, the descriptor rings ll_emac_ring.h.
 *
 * One task owns the controller: it takes the received frames, reads the link twice a second,
 * and applies a start or a stop asked by duneos_hal_eth_start/_stop. A transmit runs on
 * lwIP's thread; s.tx_lock keeps it off a ring the task is about to reset.
 *
 * Pins from board_config.h: DUNEOS_ETH_MDC_PIN, _MDIO_PIN, _PHY_ADDR, _PHY_TYPE, _CLK_OUT and
 * _CLK_GPIO. The six RMII data pads are fixed by the chip.
 */

#include "duneos/hal_eth.h"
#include "duneos/eth_phy.h"
#include "duneos/hal_gpio.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/netdev.h"
#include "duneos/osal.h"
#include "board_config.h"

#include "../../xtensa_esp32s3/hal/ll_idf.h"
#include "ll_emac_ring.h"

#include "esp_mac.h"
#include "hal/emac_ll.h"
#include "soc/gpio_sig_map.h"
#include "soc/interrupts.h"
#include "soc/io_mux_reg.h"

#include <errno.h>
#include <string.h>

#define TAG "duneos/hal_eth"

/* Small buffers: a short frame takes one, a full one FRAME_BUFS. Handing a full frame to the stack
 * takes 0.3 ms on average, the wire brings one every 0.12 ms: the receive ring takes the burst of a
 * TCP window of four full frames whole, with a fifth and two short ones for the rest of the network.
 * The transmit ring holds two full frames. */
#define FRAME_BYTES      1518u    /* the longest, checksum included (IEEE 802.3, maxFrameSize) */
#define BUF_SIZE         256u     /* bytes; a multiple of 4 (RDES1[12:0]) */
#define FRAME_BUFS       ((FRAME_BYTES + BUF_SIZE - 1u) / BUF_SIZE)
#define RECV_BUFS        (5u * FRAME_BUFS + 2u)
#define SEND_BUFS        (2u * FRAME_BUFS)

#define TASK_STACK       3072u    /* bytes */
#define LINK_POLL_MS     500u
#define BURST_FRAMES     64u      /* read in a row before the other tasks get a tick */
#define YIELD_MS         1u
#define REQUEST_MS       3000u    /* a start or a stop: a PHY reset (0.5 s) and a MAC reset, with room */
#define RESET_MS         100u     /* DMABUSMODE_REG SW_RST clears in microseconds once the clock runs */

/* MDIO: a transfer is 64 bits, 34 us at the MDC chosen. */
#define SMI_CLOCK_DIV_42 0u       /* EMACGMIIADDR_REG MIICSRCLK: APB / 42, 1.9 MHz of the 2.5 allowed (24.6.3) */
#define SMI_TIMEOUT_US   1000u
#define SMI_STEP_US      10u

/* A stop waits for the frame on the wire: 2048 bytes at most (24.2.2.1), 1.7 ms at 10 Mbit/s. */
#define DRAIN_US         2500u
#define DRAIN_STEP_US    25u

#define RMII_HZ          50000000u          /* 24.6.2.1 */
#define RMII_PPM         50u                /* the PHY's tolerance (LAN8720A data sheet, 5.5.4.3) */
#define RMII_ERROR_HZ    (RMII_HZ / 1000000u * RMII_PPM)

/* The pads the clock can use (IO_MUX, function 5). */
#define RMII_PAD_OUT     16
#define RMII_PAD_OUT_180 17                 /* inverted */
#define RMII_PAD_IN      0

#define RX_INTR          (EMAC_LL_INTR_RECEIVE_ENABLE | EMAC_LL_INTR_NORMAL_SUMMARY_ENABLE)
#define ALL_MAC_INTR     UINT32_MAX

/* Destination addresses: the first bit on the wire marks a group, and IPv4 groups have a prefix
 * of their own (RFC 1112, 6.4). */
#define MAC_LEN          6u
#define MAC_GROUP_BIT    0x01u
#define MAC_BROADCAST    0xffu

typedef struct {
    emac_desc_t desc[RECV_BUFS];
    uint8_t     buf[RECV_BUFS * BUF_SIZE];
} rx_mem_t;

typedef struct {
    emac_desc_t desc[SEND_BUFS];
    uint8_t     buf[SEND_BUFS * BUF_SIZE];
} tx_mem_t;

static struct {
    osal_task_t              task;
    osal_sem_t               wake, done;
    osal_mutex_t             request, tx_lock;
    volatile bool            asked, want;
    int                      result;
    bool                     on;          /* started: the task's */
    bool                     running;     /* the MAC moves frames: under tx_lock */
    bool                     dirty;       /* the MAC has run since its last reset */
    bool                     stuck;       /* its reset failed: said once */
    bool                     clock_told;
    uint8_t                  mac[MAC_LEN];
    rx_mem_t                *rx_mem;
    tx_mem_t                *tx_mem;
    emac_ring_t              rx, tx;
    eth_phy_t                phy;
    duneos_hal_eth_rx_cb_t   rx_cb;
    duneos_hal_eth_link_cb_t link_cb;
} s;

static osal_spinlock_t s_link_mux = OSAL_SPINLOCK_INIT;
static eth_phy_link_t  s_link;

/* --- MDIO ------------------------------------------------------------------------------- */

static int mdio_wait(void)
{
    for (uint32_t us = 0; emac_ll_is_mii_busy(&EMAC_MAC); us += SMI_STEP_US) {
        if (us >= SMI_TIMEOUT_US) return -ETIMEDOUT;
        duneos_hal_delay_us(SMI_STEP_US);
    }
    return 0;
}

static int mdio_run(uint8_t phy, uint8_t reg, bool write)
{
    emac_ll_set_phy_addr(&EMAC_MAC, phy);
    emac_ll_set_phy_reg(&EMAC_MAC, reg);
    emac_ll_write_enable(&EMAC_MAC, write);
    emac_ll_set_busy(&EMAC_MAC, true);
    return mdio_wait();
}

static int mdio_read(uint8_t phy, uint8_t reg, uint16_t *val)
{
    int rc = mdio_wait();
    if (rc == 0) rc = mdio_run(phy, reg, false);
    if (rc == 0) *val = (uint16_t)emac_ll_get_phy_data(&EMAC_MAC);
    return rc;
}

static int mdio_write(uint8_t phy, uint8_t reg, uint16_t val)
{
    int rc = mdio_wait();
    if (rc != 0) return rc;
    emac_ll_set_phy_data(&EMAC_MAC, val);
    return mdio_run(phy, reg, true);
}

static const eth_mdio_t s_mdio = { .read = mdio_read, .write = mdio_write, .delay_ms = osal_delay_ms };

/* --- pads and the 50 MHz clock ---------------------------------------------------------- */

/* The chip has one pad per RMII signal (reference manual, IO_MUX pad summary). */
static const struct {
    uint8_t gpio, func;
    bool    input;
} s_rmii[] = {
    { 19, FUNC_GPIO19_EMAC_TXD0, false },  { 22, FUNC_GPIO22_EMAC_TXD1, false },
    { 21, FUNC_GPIO21_EMAC_TX_EN, false }, { 25, FUNC_GPIO25_EMAC_RXD0, true },
    { 26, FUNC_GPIO26_EMAC_RXD1, true },   { 27, FUNC_GPIO27_EMAC_RX_DV, true },
};

/* Every pad starts as a digital input without pulls, which also takes the RTC pads back. */
static void pad_take(int gpio, bool reserve)
{
    (void)duneos_hal_gpio_set_dir(gpio, DUNEOS_GPIO_DIR_INPUT);
    if (reserve && esp_gpio_reserve(BIT64(gpio)) & BIT64(gpio))
        klog_w(TAG, "GPIO%d was already reserved by another driver", gpio);
}

static void pads_init(void)
{
    for (unsigned i = 0; i < sizeof(s_rmii) / sizeof(s_rmii[0]); i++) {
        pad_take(s_rmii[i].gpio, true);
        ll_pad_iomux_out(s_rmii[i].gpio, s_rmii[i].func);
        if (!s_rmii[i].input) gpio_ll_input_disable(GPIO_LL_GET_HW(0), s_rmii[i].gpio);
    }
    pad_take(DUNEOS_ETH_MDC_PIN, false);
    ll_gpio_route_out(DUNEOS_ETH_MDC_PIN, EMAC_MDC_O_IDX);
    pad_take(DUNEOS_ETH_MDIO_PIN, false);
    ll_gpio_route_out(DUNEOS_ETH_MDIO_PIN, EMAC_MDO_O_IDX);
    gpio_matrix_input((gpio_num_t)DUNEOS_ETH_MDIO_PIN, EMAC_MDI_I_IDX, false);
}

_Static_assert(DUNEOS_ETH_CLK_OUT ? DUNEOS_ETH_CLK_GPIO == RMII_PAD_OUT || DUNEOS_ETH_CLK_GPIO == RMII_PAD_OUT_180
                                  : DUNEOS_ETH_CLK_GPIO == RMII_PAD_IN,
               "the 50 MHz clock leaves on GPIO16 or, inverted, GPIO17, and enters on GPIO0 only");

static int clock_init(void)
{
    if (!DUNEOS_ETH_CLK_OUT) {
        pad_take(RMII_PAD_IN, true);
        ll_pad_iomux_out(RMII_PAD_IN, FUNC_GPIO0_EMAC_TX_CLK);
        LL_PERIPH_ATOMIC() {
            emac_ll_clock_enable_rmii_input(&EMAC_EXT);
        }
        return 0;
    }
    /* The audio PLL is the only one the EMAC can divide (reference manual, table 7.2-3). */
    if (!ll_clk_src_enable(SOC_MOD_CLK_APLL)) return -EIO;
    const uint32_t hz = ll_clk_src_set_hz(SOC_MOD_CLK_APLL, RMII_HZ);
    if (hz < RMII_HZ - RMII_ERROR_HZ || hz > RMII_HZ + RMII_ERROR_HZ) {
        klog_e(TAG, "the audio PLL gives %lu Hz, not %lu", (unsigned long)hz, (unsigned long)RMII_HZ);
        ll_clk_src_disable(SOC_MOD_CLK_APLL);
        return -EIO;
    }
    emac_ll_ref_clock_div(&EMAC_EXT, 0);        /* the PLL's frequency as it is */
    pad_take(DUNEOS_ETH_CLK_GPIO, true);
    ll_pad_iomux_out(DUNEOS_ETH_CLK_GPIO, DUNEOS_ETH_CLK_GPIO == RMII_PAD_OUT ? FUNC_GPIO16_EMAC_CLK_OUT
                                                                             : FUNC_GPIO17_EMAC_CLK_OUT_180);
    LL_PERIPH_ATOMIC() {
        emac_ll_clock_enable_rmii_output(&EMAC_EXT);
    }
    return 0;
}

/* --- the controller --------------------------------------------------------------------- */

/* The DMA's software reset: every register of the MAC and the DMA back to its reset value, and
 * no access to memory left. What follows sets the ones DuneOS wants different. */
static int mac_reset(void)
{
    emac_ll_reset(&EMAC_DMA);
    for (uint32_t ms = 0; !emac_ll_is_reset_done(&EMAC_DMA); ms++) {
        if (ms >= RESET_MS) return -ETIMEDOUT;
        osal_delay_ms(1);
    }

    emac_ll_set_csr_clock_division(&EMAC_MAC, SMI_CLOCK_DIV_42);
    emac_ll_disable_corresponding_emac_intr(&EMAC_MAC, ALL_MAC_INTR);
    /* lwIP is built without the IP, TCP and UDP checks: a frame with a bad sum is dropped here. */
    emac_ll_checksum_offload_mode(&EMAC_MAC, ETH_CHECKSUM_HW);
    emac_ll_drop_tcp_err_frame_enable(&EMAC_DMA, true);
    emac_ll_pass_all_multicast_enable(&EMAC_MAC, true);
    LL_PLAIN_REG(emac_ll_set_addr(&EMAC_MAC, s.mac));

    emac_ll_recv_store_forward_enable(&EMAC_DMA, true);
    emac_ll_opt_second_frame_enable(&EMAC_DMA, true);
    emac_ll_mixed_burst_enable(&EMAC_DMA, true);
    emac_ll_addr_align_enable(&EMAC_DMA, true);
    emac_ll_set_prog_burst_len(&EMAC_DMA, ETH_DMA_BURST_LEN_32);
    emac_ll_enhance_desc_enable(&EMAC_DMA, true);
    return 0;
}

static void mac_run(const eth_phy_link_t *l)
{
    emac_ring_reset(&s.rx, true);
    emac_ring_reset(&s.tx, false);
    LL_PLAIN_REG(emac_ll_set_rx_desc_addr(&EMAC_DMA, emac_dma_addr(s.rx.desc)));
    LL_PLAIN_REG(emac_ll_set_tx_desc_addr(&EMAC_DMA, emac_dma_addr(s.tx.desc)));
    emac_ll_set_port_speed(&EMAC_MAC, l->mbps == 100 ? ETH_SPEED_100M : ETH_SPEED_10M);
    emac_ll_set_duplex(&EMAC_MAC, l->full_duplex ? ETH_DUPLEX_FULL : ETH_DUPLEX_HALF);

    emac_ll_clear_all_pending_intr(&EMAC_DMA);
    emac_ll_enable_corresponding_intr(&EMAC_DMA, RX_INTR);
    /* The MAC's transmitter before the DMA's: ESP-IDF saw the other order hang (emac_hal_start). */
    emac_ll_transmit_enable(&EMAC_MAC, true);
    emac_ll_start_stop_dma_transmit(&EMAC_DMA, true);
    emac_ll_start_stop_dma_receive(&EMAC_DMA, true);
    emac_ll_receive_enable(&EMAC_MAC, true);
}

/* Let the frame on the wire end, then reset: after it no DMA access can reach the rings. */
static int mac_halt(void)
{
    emac_ll_disable_all_intr(&EMAC_DMA);
    emac_ll_start_stop_dma_transmit(&EMAC_DMA, false);
    emac_ll_receive_enable(&EMAC_MAC, false);
    for (uint32_t us = 0; us < DRAIN_US && (emac_ll_transmit_frame_ctrl_status(&EMAC_MAC) != 0 ||
                                            emac_ll_receive_read_ctrl_state(&EMAC_MAC) != 0); us += DRAIN_STEP_US)
        duneos_hal_delay_us(DRAIN_STEP_US);
    emac_ll_transmit_enable(&EMAC_MAC, false);
    emac_ll_start_stop_dma_receive(&EMAC_DMA, false);
    return mac_reset();
}

/* Not in IRAM: it waits while a flash write has the cache off, and the frames wait in the ring. */
static void emac_isr(void *arg)
{
    (void)arg;
    const uint32_t st = emac_ll_get_intr_status(&EMAC_DMA);
    emac_ll_clear_corresponding_intr(&EMAC_DMA, st);
    if (!(st & EMAC_LL_DMA_RECEIVE_FINISH_INTR)) return;
    emac_ll_disable_all_intr(&EMAC_DMA);      /* until the task has emptied the ring */
    bool woken = false;
    osal_sem_give_from_isr(s.wake, &woken);
    osal_yield_from_isr(woken);
}

/* --- receive ---------------------------------------------------------------------------- */

/* The MAC passes every multicast frame. The stack has IPv4 only, and the rest of a network's
 * chatter (IPv6, spanning tree, LLDP) would cost it a buffer and a wake-up each. */
static bool wanted(const uint8_t *dst)
{
    static const uint8_t ipv4_groups[] = { 0x01, 0x00, 0x5e };
    return !(dst[0] & MAC_GROUP_BIT) || dst[0] == MAC_BROADCAST ||
           memcmp(dst, ipv4_groups, sizeof(ipv4_groups)) == 0;
}

static void receive(void)
{
    unsigned left = BURST_FRAMES;
    emac_frame_t f;
    int got;
    while (left > 0 && (got = emac_rx_frame(&s.rx, &f)) != 0) {
        left--;
        if (got > 0) {
            if (s.rx_cb && f.head_len >= MAC_LEN && wanted(f.head))
                s.rx_cb(f.head, f.head_len, f.tail, f.tail_len);
            emac_rx_release(&s.rx, f.descs);
        }
        LL_PLAIN_REG(emac_ll_receive_poll_demand(&EMAC_DMA, 0));   /* it sleeps once it has met a full ring */
    }

    /* A frame the ring had no room for is counted here, the ones it cut short included: the FIFO
     * itself drops a frame with a bad checksum (store and forward), so no other damage gets this far. */
    const typeof(EMAC_DMA.dmamissedfr) missed = { .val = EMAC_DMA.dmamissedfr.val };   /* cleared by the read */
    const size_t lost = missed.missed_fc + missed.overflow_fc;
    if (lost && s.rx_cb) s.rx_cb(NULL, lost, NULL, 0);

    if (left == 0) {
        osal_delay_ms(YIELD_MS);
        osal_sem_give(s.wake);
        return;
    }
    emac_ll_enable_corresponding_intr(&EMAC_DMA, RX_INTR);
    if (!(s.rx.desc[s.rx.at].status & DES0_OWN)) osal_sem_give(s.wake);
}

/* --- link, start, stop ------------------------------------------------------------------ */

static void link_report(const eth_phy_link_t *l)
{
    osal_critical_enter(&s_link_mux);
    const bool same = !l->up && !s_link.up;
    s_link = *l;
    osal_critical_exit(&s_link_mux);
    if (!same && s.link_cb) s.link_cb(l->up, l->mbps, l->full_duplex);
}

static int running_set(const eth_phy_link_t *l)
{
    int rc = 0;
    osal_mutex_lock(s.tx_lock);
    s.running = false;
    if (s.dirty) {
        rc = mac_halt();
        s.dirty = rc != 0;
    }
    if (rc == 0 && l->up) {
        mac_run(l);
        s.running = s.dirty = true;
    }
    osal_mutex_unlock(s.tx_lock);
    if (rc != 0 && !s.stuck) klog_e(TAG, "the MAC does not reset (%d)", rc);
    s.stuck = rc != 0;
    return rc;
}

static void clock_warn(void)
{
    if (!DUNEOS_ETH_CLK_OUT || s.clock_told || !s.phy.link.up) return;
    netdev_info_t in;
    for (int h = 0; netdev_info(h, &in) == 0; h++) {
        if ((in.type != NETDEV_WIFI_STA && in.type != NETDEV_WIFI_AP) || !(in.flags & DUNEOS_IFF_UP)) continue;
        s.clock_told = true;
        klog_w(TAG, "WiFi runs: this chip's 50 MHz Ethernet clock is unstable beside it (erratum CLK-3.22)");
        return;
    }
}

static void link_check(void)
{
    if (eth_phy_poll(&s.phy)) {
        /* A MAC that did not reset has no link: the next poll tries again. */
        if (running_set(&s.phy.link) != 0) s.phy.link = (eth_phy_link_t){ 0 };
        link_report(&s.phy.link);
    }
    clock_warn();
}

static void memory_free(void)
{
    osal_mem_free(s.rx_mem);
    osal_mem_free(s.tx_mem);
    s.rx_mem = NULL;
    s.tx_mem = NULL;
}

static int bring_up(void)
{
    if (!s.rx_mem) s.rx_mem = osal_mem_alloc(sizeof(rx_mem_t), OSAL_MEM_DMA);
    if (!s.tx_mem) s.tx_mem = osal_mem_alloc(sizeof(tx_mem_t), OSAL_MEM_DMA);
    if (!s.rx_mem || !s.tx_mem) {
        klog_e(TAG, "alloc failed: %u B of frame buffers", (unsigned)(sizeof(rx_mem_t) + sizeof(tx_mem_t)));
        memory_free();
        return -ENOMEM;
    }
    s.rx = (emac_ring_t){ .desc = s.rx_mem->desc, .buf = s.rx_mem->buf, .count = RECV_BUFS, .size = BUF_SIZE };
    s.tx = (emac_ring_t){ .desc = s.tx_mem->desc, .buf = s.tx_mem->buf, .count = SEND_BUFS, .size = BUF_SIZE };
    int rc = eth_phy_start(&s.phy);
    if (rc != 0) memory_free();
    return rc;
}

static int bring_down(void)
{
    const eth_phy_link_t none = { 0 };
    int rc = running_set(&none);
    (void)eth_phy_stop(&s.phy);
    link_report(&none);
    /* A MAC that did not reset may still write to the rings: they stay. */
    if (rc == 0) memory_free();
    return rc;
}

static void eth_task(void *unused)
{
    (void)unused;
    uint32_t polled = 0;
    for (;;) {
        const uint32_t since = osal_uptime_ms() - polled;
        (void)osal_sem_take(s.wake, !s.on ? OSAL_WAIT_FOREVER : since < LINK_POLL_MS ? LINK_POLL_MS - since : 0);
        if (s.asked) {
            s.asked = false;
            int rc = 0;
            if (s.want != s.on) {
                rc = s.want ? bring_up() : bring_down();
                if (rc == 0 || !s.want) s.on = s.want;
            }
            s.result = rc;
            osal_sem_give(s.done);
        }
        if (!s.on) continue;
        if (s.running) receive();
        if (osal_uptime_ms() - polled >= LINK_POLL_MS) {
            polled = osal_uptime_ms();
            link_check();
        }
    }
}

static int request(bool want)
{
    if (!s.task) return -ENODEV;
    osal_mutex_lock(s.request);
    (void)osal_sem_take(s.done, 0);
    s.want  = want;
    s.asked = true;
    osal_sem_give(s.wake);
    const int rc = osal_sem_take(s.done, REQUEST_MS) == 0 ? s.result : -ETIMEDOUT;
    osal_mutex_unlock(s.request);
    return rc;
}

/* --- duneos/hal_eth.h ------------------------------------------------------------------- */

int duneos_hal_eth_init(void)
{
    if (esp_read_mac(s.mac, ESP_MAC_ETH) != ESP_OK) return -EIO;

    LL_PERIPH_ATOMIC() {
        emac_ll_enable_bus_clock(0, true);
        emac_ll_reset_register(0);
    }
    pads_init();
    int rc = clock_init();
    if (rc == 0) rc = mac_reset();
    if (rc == 0) rc = eth_phy_init(&s.phy, &s_mdio, DUNEOS_ETH_PHY_TYPE, DUNEOS_ETH_PHY_ADDR);
    if (rc != 0) goto fail;

    rc = -ENOMEM;
    s.wake    = osal_sem_create_binary();
    s.done    = osal_sem_create_binary();
    s.request = osal_mutex_create();
    s.tx_lock = osal_mutex_create();
    if (!s.wake || !s.done || !s.request || !s.tx_lock) goto fail;

    intr_handle_t intr;
    if (ll_intr_alloc(ETS_ETH_MAC_INTR_SOURCE, ESP_INTR_FLAG_LEVEL1, emac_isr, NULL, &intr) != ESP_OK) {
        klog_e(TAG, "no interrupt line for the MAC");
        goto fail;
    }
    const osal_task_config_t cfg = {
        .name = "eth", .func = eth_task, .stack_size = TASK_STACK,
        /* Above lwIP's thread, so the stack does not run between two frames of a burst. lwIP's
         * mailbox bounds what piles up behind it, BURST_FRAMES how long the others wait. */
        .priority = (uint8_t)(osal_max_priority() - 4u), .core_id = OSAL_CORE_ANY,
    };
    if (osal_task_create(&cfg, &s.task) != 0) {
        s.task = NULL;
        ll_intr_free(intr);
        goto fail;
    }
    return 0;

fail:
    if (s.wake) osal_sem_destroy(s.wake);
    if (s.done) osal_sem_destroy(s.done);
    if (s.request) osal_mutex_destroy(s.request);
    if (s.tx_lock) osal_mutex_destroy(s.tx_lock);
    LL_PERIPH_ATOMIC() {
        emac_ll_enable_bus_clock(0, false);
    }
    return rc;
}

int duneos_hal_eth_start(void)
{
    return request(true);
}

int duneos_hal_eth_stop(void)
{
    return request(false);
}

int duneos_hal_eth_get_mac(uint8_t mac[6])
{
    memcpy(mac, s.mac, sizeof(s.mac));
    return 0;
}

int duneos_hal_eth_get_link(bool *up, uint32_t *speed_mbps, bool *full_duplex)
{
    osal_critical_enter(&s_link_mux);
    const eth_phy_link_t l = s_link;
    osal_critical_exit(&s_link_mux);
    if (up)          *up          = l.up;
    if (speed_mbps)  *speed_mbps  = l.mbps;
    if (full_duplex) *full_duplex = l.full_duplex;
    return 0;
}

int duneos_hal_eth_set_link_callback(duneos_hal_eth_link_cb_t cb)
{
    s.link_cb = cb;
    return 0;
}

int duneos_hal_eth_set_rx_callback(duneos_hal_eth_rx_cb_t cb)
{
    s.rx_cb = cb;
    return 0;
}

int duneos_hal_eth_tx(const uint8_t *frame, size_t len)
{
    if (osal_mutex_trylock(s.tx_lock) != 0) return -ENETDOWN;   /* the link is changing */
    int rc = -ENETDOWN;
    if (s.running) {
        rc = emac_tx_frame(&s.tx, frame, len) ? 0 : -ENOBUFS;
        LL_PLAIN_REG(emac_ll_transmit_poll_demand(&EMAC_DMA, 0));
    }
    osal_mutex_unlock(s.tx_lock);
    return rc;
}
