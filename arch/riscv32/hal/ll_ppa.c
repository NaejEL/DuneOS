/*
 * ll_ppa.c — the pixel accelerator of the ESP32-P4 on hal/ppa_ll.h and hal/dma2d_ll.h (ADR 085, ll_ppa.h).
 * The 2D DMA feeds the engine the squares it asks for and writes what comes out; the end of the operation is
 * the end of that write, the one interrupt here.
 */
#include "ll_ppa.h"

#include <errno.h>

#include "duneos/klog.h"
#include "duneos/osal.h"
#include "hal/cache_ll.h"
#include "hal/ppa_ll.h"
#include "ll_dma2d.h"
#include "ll_idf.h"
#include "ll_ppa_fit.h"
#include "sdkconfig.h"
#include "soc/interrupts.h"

static const char *TAG = "duneos/ppa";

#define HW             PPA_LL_GET_HW
#define LINE           CONFIG_CACHE_L2_CACHE_LINE_SIZE
#define SRM_WAIT_MS    100              /* a whole 800x480 picture takes about 10 */
#define RESET_TRIES    100000u
#define DONE_EVENTS    (DMA2D_LL_EVENT_RX_SUC_EOF | DMA2D_LL_EVENT_RX_ERR_EOF | DMA2D_LL_EVENT_RX_DESC_ERROR)
#define UNCACHED(p)    ((void *)CACHE_LL_L2MEM_NON_CACHE_ADDR(p))

/* What the DMA reads, on lines of its own; written by its uncached address. */
typedef struct {
    dma2d_descriptor_t to __attribute__((aligned(DMA2D_LL_DESC_ALIGNMENT)));
    dma2d_descriptor_t from __attribute__((aligned(DMA2D_LL_DESC_ALIGNMENT)));
} __attribute__((aligned(LINE))) descs_t;

static osal_mutex_t      s_turn;
static osal_sem_t        s_done;
static intr_handle_t     s_intr;
static descs_t          *s_descs;
static volatile uint32_t s_events;

static void on_written(void *arg)
{
    (void)arg;
    uint32_t events = dma2d_ll_rx_get_interrupt_status(LL_DMA2D, LL_DMA2D_FROM_SRM);
    dma2d_ll_rx_clear_interrupt_status(LL_DMA2D, LL_DMA2D_FROM_SRM, events);
    s_events |= events;
    if (events & DONE_EVENTS) {
        bool woken = false;
        osal_sem_give_from_isr(s_done, &woken);
        osal_yield_from_isr(woken);
    }
}

static bool channels_reset(void)
{
    ppa_ll_srm_reset(HW);
    return ll_dma2d_to_reset(LL_DMA2D_TO_SRM, RESET_TRIES) && ll_dma2d_from_reset(LL_DMA2D_FROM_SRM, RESET_TRIES);
}

static void engine_close(void)
{
    if (!s_descs)
        return;
    if (s_intr)
        (void)ll_intr_free(s_intr);
    s_intr = NULL;
    ll_dma2d_on(false);
    LL_PERIPH_ATOMIC() {
        ppa_ll_enable_bus_clock(false);
    }
    osal_mem_free(s_descs);
    s_descs = NULL;
}

/* Under s_turn. */
static int engine_open(void)
{
    if (s_intr)
        return 0;
    if (!s_done && !(s_done = osal_sem_create_binary()))
        return -ENOMEM;
    descs_t *descs = osal_mem_aligned_alloc(LINE, sizeof(*descs), OSAL_MEM_DMA);
    if (!descs || !ll_cache_forget(descs, sizeof(*descs))) {
        osal_mem_free(descs);
        return -ENOMEM;
    }
    s_descs = descs;
    LL_PERIPH_ATOMIC() {
        ppa_ll_enable_bus_clock(true);
        ppa_ll_reset_register();
    }
    ppa_ll_mem_power_by_pmu(HW);
    ppa_ll_mem_set_low_power_mode(HW, PPA_LL_MEM_LP_MODE_SHUT_DOWN);
    ll_dma2d_on(true);
    _Static_assert(LL_DMA2D_FROM_SRM == 1, "the interrupt below is that channel's");
    if (ll_intr_alloc(ETS_DMA2D_IN_CH1_INTR_SOURCE, ESP_INTR_FLAG_LOWMED, on_written, NULL, &s_intr) != ESP_OK) {
        s_intr = NULL;
        engine_close();
        return -ENOMEM;
    }
    return 0;
}

int ll_ppa_open(void)
{
    if (!s_turn)
        s_turn = osal_mutex_create();
    return s_turn ? 0 : -ENOMEM;
}

void ll_ppa_close(void)
{
    engine_close();
    if (s_done)
        osal_sem_destroy(s_done);
    s_done = NULL;
    if (s_turn)
        osal_mutex_destroy(s_turn);
    s_turn = NULL;
}

/* The rows an operation reads or writes: the cache's lines of the pixels beside the block go with it. */
static void rows_sync(const ll_ppa_srm_t *op, uint32_t out_h)
{
    const uint32_t in_row = op->in.pic_w * ll_ppa_bits(op->in.format) / 8u;
    ll_cache_write_back((const uint8_t *)op->in.pic + (size_t)op->in.y * in_row, (size_t)op->in.h * in_row);

    const uint32_t out_row = op->out.pic_w * ll_ppa_bits(op->out.format) / 8u;
    const uintptr_t first = ((uintptr_t)op->out.pic + (size_t)op->out.y * out_row) & ~(uintptr_t)(LINE - 1u);
    const uintptr_t end = (uintptr_t)op->out.pic + (size_t)(op->out.y + out_h) * out_row;
    const size_t len = (end - first + LINE - 1u) & ~(size_t)(LINE - 1u);
    /* Written back first: the lines at both ends hold pixels that are not this operation's. */
    ll_cache_write_back((const void *)first, len);
    (void)ll_cache_drop((void *)first, len);
}

static void srm_start(const ll_ppa_srm_t *op)
{
    descs_t *d = UNCACHED(s_descs);
    ll_dma2d_rect(&d->to, op->in.pic, op->in.pic_w, op->in.pic_h, op->in.x, op->in.y, op->in.w, op->in.h,
                  dma2d_desc_pixel_format_to_pbyte_value((esp_color_fourcc_t)op->in.format));
    /* The engine says how large each piece is: any size but 0. */
    enum { ANY = 2 };
    ll_dma2d_rect(&d->from, op->out.pic, op->out.pic_w, op->out.pic_h, op->out.x, op->out.y, ANY, ANY,
                  dma2d_desc_pixel_format_to_pbyte_value((esp_color_fourcc_t)op->out.format));

    ll_dma2d_to_setup(LL_DMA2D_TO_SRM, DMA2D_TRIG_PERIPH_PPA_SRM, SOC_DMA2D_TRIG_PERIPH_PPA_SRM_TX, true);
    ll_dma2d_from_setup(LL_DMA2D_FROM_SRM, DMA2D_TRIG_PERIPH_PPA_SRM, SOC_DMA2D_TRIG_PERIPH_PPA_SRM_RX, true);
#if !CONFIG_ESP32P4_SELECTS_REV_LESS_V3
    ppa_ll_srm_set_mb_size(HW, PPA_LL_SRM_MB_SIZE_16_16);
#endif
    uint32_t square_w = 0, square_h = 0;
    ppa_ll_srm_get_dma_dscr_port_mode_block_size(HW, op->in.format, PPA_LL_SRM_MB_SIZE_16_16, &square_w, &square_h);
    dma2d_ll_tx_set_dscr_port_block_size(LL_DMA2D, LL_DMA2D_TO_SRM, square_w, square_h);

    dma2d_ll_rx_enable_interrupt(LL_DMA2D, LL_DMA2D_FROM_SRM, DONE_EVENTS, true);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    dma2d_ll_tx_set_desc_addr(LL_DMA2D, LL_DMA2D_TO_SRM, (uint32_t)(uintptr_t)&s_descs->to);
    dma2d_ll_rx_set_desc_addr(LL_DMA2D, LL_DMA2D_FROM_SRM, (uint32_t)(uintptr_t)&s_descs->from);
    dma2d_ll_tx_start(LL_DMA2D, LL_DMA2D_TO_SRM);
    dma2d_ll_rx_start(LL_DMA2D, LL_DMA2D_FROM_SRM);

    ppa_ll_srm_set_rx_color_mode(HW, op->in.format);
    ppa_ll_srm_set_tx_color_mode(HW, op->out.format);
    ppa_ll_srm_enable_rx_byte_swap(HW, false);
    ppa_ll_srm_enable_rx_rgb_swap(HW, false);
    ppa_ll_srm_configure_rx_alpha(HW, PPA_ALPHA_NO_CHANGE, 0);
    ppa_ll_srm_set_rotation_angle(HW, (ppa_srm_rotation_angle_t)op->quarter_turns);
    ppa_ll_srm_set_scaling_x(HW, op->scale_x / LL_PPA_ONE, op->scale_x % LL_PPA_ONE);
    ppa_ll_srm_set_scaling_y(HW, op->scale_y / LL_PPA_ONE, op->scale_y % LL_PPA_ONE);
    ppa_ll_srm_enable_mirror_x(HW, op->mirror_x);
    ppa_ll_srm_enable_mirror_y(HW, op->mirror_y);
    ppa_ll_srm_bypass_mb_order(HW, ll_ppa_last_piece_is_lost(op));
    ppa_ll_srm_start(HW);
}

int ll_ppa_srm(const ll_ppa_srm_t *op)
{
    uint32_t w, h;
    int rc = ll_ppa_fit(op, LINE, &w, &h);
    if (rc)
        return rc;
    if (!s_turn)
        return -ENODEV;
    osal_mutex_lock(s_turn);
    rc = engine_open();
    if (rc == 0 && !channels_reset())
        rc = -EIO;
    if (rc == 0) {
        while (osal_sem_take(s_done, 0) == 0) {
        }
        s_events = 0;
        rows_sync(op, h);
        srm_start(op);
        if (osal_sem_take(s_done, SRM_WAIT_MS) != 0)
            rc = -ETIMEDOUT;
        else if (s_events & (DMA2D_LL_EVENT_RX_ERR_EOF | DMA2D_LL_EVENT_RX_DESC_ERROR))
            rc = -EIO;
        dma2d_ll_rx_enable_interrupt(LL_DMA2D, LL_DMA2D_FROM_SRM, UINT32_MAX, false);
        if (rc) {
            klog_w(TAG, "operation %ux%u to %ux%u: %d, events 0x%x", op->in.w, op->in.h, (unsigned)w, (unsigned)h, rc,
                   (unsigned)s_events);
            (void)channels_reset();
        }
    }
    osal_mutex_unlock(s_turn);
    return rc;
}
