/*
 * The one allocator of the general DMA's channels (ll_gdma.h). On the ESP32-S3 the link refuses
 * esp_driver_dma's own table (arch.cmake): two allocators over one controller would give a channel
 * twice, and the first user of either resets the block under the other.
 */
#include "ll_gdma.h"

#include "duneos/osal.h"

#include "ll_idf.h"

#define GDMA_GROUP  0
#define GDMA_PAIRS  GDMA_LL_AHB_PAIRS_PER_GROUP

_Static_assert(GDMA_PAIRS <= 8, "one bit a pair in s_used");
#if CONFIG_IDF_TARGET_ESP32P4
_Static_assert(ETS_AHB_PDMA_OUT_CH2_INTR_SOURCE == LL_GDMA_TX_IRQ0 + 2 && ETS_AHB_PDMA_IN_CH2_INTR_SOURCE == LL_GDMA_RX_IRQ0 + 2,
               "the channels' interrupt sources follow each other");
#else
_Static_assert(ETS_DMA_OUT_CH4_INTR_SOURCE == LL_GDMA_TX_IRQ0 + 4 && ETS_DMA_IN_CH4_INTR_SOURCE == LL_GDMA_RX_IRQ0 + 4,
               "the channels' interrupt sources follow each other");
#endif

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;
static uint8_t         s_used[2];       /* bit n for pair n: [0] receive, [1] transmit */

static void channel_quiet(bool tx, int ch)
{
    ll_gdma_intr(tx, ch, UINT32_MAX, false);
    ll_gdma_stop(tx, ch);
    ll_gdma_disconnect(tx, ch);
    (void)ll_gdma_intr_take(tx, ch);
}

static void channel_defaults(bool tx, int ch)
{
    channel_quiet(tx, ch);
    ll_gdma_reset(tx, ch);
    ll_gdma_bursts(tx, ch, false, false);
#if CONFIG_IDF_TARGET_ESP32P4
    if (tx) {
        ahb_dma_ll_tx_enable_owner_check(LL_GDMA_HW, (uint32_t)ch, false);
        ahb_dma_ll_tx_enable_auto_write_back(LL_GDMA_HW, (uint32_t)ch, false);
        ahb_dma_ll_tx_set_eof_mode(LL_GDMA_HW, (uint32_t)ch, 1);
        ahb_dma_ll_tx_clear_interrupt_status(LL_GDMA_HW, (uint32_t)ch, UINT32_MAX);
    } else {
        ahb_dma_ll_rx_enable_owner_check(LL_GDMA_HW, (uint32_t)ch, false);
        ahb_dma_ll_rx_clear_interrupt_status(LL_GDMA_HW, (uint32_t)ch, UINT32_MAX);
    }
#else
    if (tx) {
        gdma_ll_tx_enable_owner_check(LL_GDMA_HW, (uint32_t)ch, false);
        gdma_ll_tx_enable_auto_write_back(LL_GDMA_HW, (uint32_t)ch, false);
        gdma_ll_tx_set_eof_mode(LL_GDMA_HW, (uint32_t)ch, 1);
        gdma_ll_tx_clear_interrupt_status(LL_GDMA_HW, (uint32_t)ch, UINT32_MAX);
    } else {
        gdma_ll_rx_enable_owner_check(LL_GDMA_HW, (uint32_t)ch, false);
        gdma_ll_rx_clear_interrupt_status(LL_GDMA_HW, (uint32_t)ch, UINT32_MAX);
    }
#endif
}

/* Marks the lowest pair free in every half of `want` (bit 0 receive, bit 1 transmit). */
static int pair_take(unsigned want)
{
    int ch = -1;
    osal_critical_enter(&s_lock);
    unsigned busy = (want & 1u ? s_used[0] : 0u) | (want & 2u ? s_used[1] : 0u);
    for (int i = 0; i < GDMA_PAIRS && ch < 0; i++)
        if (!(busy & (1u << i)))
            ch = i;
    if (ch >= 0) {
        if (!s_used[0] && !s_used[1]) {
            LL_PERIPH_ATOMIC() {
                gdma_ll_enable_bus_clock(GDMA_GROUP, true);
                gdma_ll_reset_register(GDMA_GROUP);
            }
#if CONFIG_IDF_TARGET_ESP32P4
            ahb_dma_ll_set_default_memory_range(LL_GDMA_HW);
#endif
        }
        for (unsigned half = 0; half < 2; half++)
            if (want & (1u << half))
                s_used[half] |= (uint8_t)(1u << ch);
    }
    osal_critical_exit(&s_lock);
    return ch;
}

int ll_gdma_take(bool tx)
{
    int ch = pair_take(tx ? 2u : 1u);
    if (ch >= 0)
        channel_defaults(tx, ch);
    return ch;
}

void ll_gdma_give(bool tx, int ch)
{
    if (ch < 0 || ch >= GDMA_PAIRS || !(s_used[tx] & (1u << ch)))
        return;
    channel_quiet(tx, ch);
    osal_critical_enter(&s_lock);
    s_used[tx] &= (uint8_t)~(1u << ch);
    if (!s_used[0] && !s_used[1]) {
        LL_PERIPH_ATOMIC() {
            gdma_ll_enable_bus_clock(GDMA_GROUP, false);
        }
    }
    osal_critical_exit(&s_lock);
}
