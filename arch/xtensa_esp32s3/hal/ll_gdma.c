/*
 * The one allocator of the general DMA's channels (ll_gdma.h), and on the ESP32-S3 the gdma_*() names
 * of ESP-IDF over it, so that the image never holds esp_driver_dma's own table: two allocators over
 * one controller would give a channel twice, and the first user of either resets the block under the
 * other. Those names go when their last caller does (project/hal-ll-ledger.md).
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

#if CONFIG_IDF_TARGET_ESP32S3

#include "esp_private/gdma.h"

#if CONFIG_SECURE_FLASH_ENC_ENABLED
#error "gdma_get_channel_alignment_constraints below leaves out the alignment of encrypted flash"
#endif

/* A handle is the channel's number and half, never an object: 1 + 2 * pair + (transmit). */
#define HANDLE(tx, ch)  ((gdma_channel_handle_t)(uintptr_t)(1u + 2u * (unsigned)(ch) + ((tx) ? 1u : 0u)))
#define HANDLE_CH(h)    ((int)(((uintptr_t)(h) - 1u) >> 1))
#define HANDLE_TX(h)    ((bool)(((uintptr_t)(h) - 1u) & 1u))
#define NOT_THIS_MEMORY (1u << 31)          /* what ESP-IDF answers for a memory the channel may not reach */
#define WORD_BYTES      4u                  /* a receive burst into internal RAM is made of words */

static uint8_t s_ext[2];                    /* channels allowed in the external memory, as s_used */

esp_err_t __wrap_gdma_new_ahb_channel(const gdma_channel_alloc_config_t *config,
                                      gdma_channel_handle_t *ret_tx_chan, gdma_channel_handle_t *ret_rx_chan)
{
    if (!config || (!ret_tx_chan && !ret_rx_chan))
        return ESP_ERR_INVALID_ARG;
    int ch = pair_take((ret_tx_chan ? 2u : 0u) | (ret_rx_chan ? 1u : 0u));
    if (ch < 0)
        return ESP_ERR_NOT_FOUND;
    if (ret_tx_chan) {
        channel_defaults(true, ch);
        *ret_tx_chan = HANDLE(true, ch);
    }
    if (ret_rx_chan) {
        channel_defaults(false, ch);
        *ret_rx_chan = HANDLE(false, ch);
    }
    return ESP_OK;
}

esp_err_t __wrap_gdma_del_channel(gdma_channel_handle_t chan)
{
    if (!chan)
        return ESP_ERR_INVALID_ARG;
    ll_gdma_give(HANDLE_TX(chan), HANDLE_CH(chan));
    return ESP_OK;
}

esp_err_t __wrap_gdma_get_group_channel_id(gdma_channel_handle_t chan, int *group_id, int *channel_id)
{
    if (!chan)
        return ESP_ERR_INVALID_ARG;
    if (group_id)
        *group_id = GDMA_GROUP;
    if (channel_id)
        *channel_id = HANDLE_CH(chan);
    return ESP_OK;
}

esp_err_t __wrap_gdma_connect(gdma_channel_handle_t chan, gdma_trigger_t trig)
{
    if (!chan)
        return ESP_ERR_INVALID_ARG;
    if (trig.bus_id != SOC_GDMA_BUS_AHB)     /* a copy from memory to memory: nothing here makes one */
        return ESP_ERR_NOT_SUPPORTED;
    ll_gdma_connect(HANDLE_TX(chan), HANDLE_CH(chan), trig.instance_id);
    return ESP_OK;
}

esp_err_t __wrap_gdma_disconnect(gdma_channel_handle_t chan)
{
    if (!chan)
        return ESP_ERR_INVALID_ARG;
    ll_gdma_disconnect(HANDLE_TX(chan), HANDLE_CH(chan));
    return ESP_OK;
}

esp_err_t __wrap_gdma_config_transfer(gdma_channel_handle_t chan, const gdma_transfer_config_t *config)
{
    if (!chan || !config)
        return ESP_ERR_INVALID_ARG;
    uint32_t burst = config->max_data_burst_size;
    if (burst & (burst - 1u))
        return ESP_ERR_INVALID_ARG;
    bool tx = HANDLE_TX(chan);
    int  ch = HANDLE_CH(chan);
    ll_gdma_bursts(tx, ch, burst != 0, true);
    if (burst && tx)
        gdma_ll_tx_set_burst_size(LL_GDMA_HW, (uint32_t)ch, burst);
    else if (burst)
        gdma_ll_rx_set_burst_size(LL_GDMA_HW, (uint32_t)ch, burst);
    osal_critical_enter(&s_lock);
    s_ext[tx] = (uint8_t)((s_ext[tx] & ~(1u << ch)) | (config->access_ext_mem ? 1u << ch : 0u));
    osal_critical_exit(&s_lock);
    return ESP_OK;
}

esp_err_t __wrap_gdma_get_channel_alignment_constraints(gdma_channel_handle_t chan, gdma_channel_alignment_info_t *info)
{
    if (!chan || !info)
        return ESP_ERR_INVALID_ARG;
    bool tx = HANDLE_TX(chan);
    int  ch = HANDLE_CH(chan);
    bool rx_burst = !tx && LL_GDMA_HW->channel[ch].in.conf0.in_data_burst_en;
    size_t ext = rx_burst ? 16u << LL_GDMA_HW->channel[ch].in.conf1.in_ext_mem_bk_size : 1u;
    if (!(s_ext[tx] & (1u << ch)))
        ext = NOT_THIS_MEMORY;
    info->int_mem_alignment = rx_burst ? WORD_BYTES : 1u;
    info->ext_enc_mem_alignment = ext;
    info->ext_no_enc_mem_alignment = ext;
    return ESP_OK;
}

esp_err_t __wrap_gdma_reset(gdma_channel_handle_t chan)
{
    if (!chan)
        return ESP_ERR_INVALID_ARG;
    ll_gdma_reset(HANDLE_TX(chan), HANDLE_CH(chan));
    return ESP_OK;
}

esp_err_t __wrap_gdma_start(gdma_channel_handle_t chan, intptr_t desc)
{
    if (!chan)
        return ESP_ERR_INVALID_ARG;
    ll_gdma_start(HANDLE_TX(chan), HANDLE_CH(chan), (uint32_t)desc);
    return ESP_OK;
}

#endif
