/*
 * I2S HAL backend — duneos/hal_i2s.h (ADR 049) on the I2S and DMA register layers (hal/i2s_ll.h,
 * ll_gdma.h), not on ESP-IDF's esp_driver_i2s (ADR 085). Port 0, master, Philips framing, 16-bit
 * samples, one direction at a time.
 *
 * The DMA goes round a ring of buffers for as long as the stream runs. When it has played one, the
 * interrupt blanks it, so a late writer is heard as silence, and hands it to the task; ll_pcm_ring.h
 * keeps the count. One caller at a time, which drv_i2s guarantees.
 */
#include "duneos/hal_i2s.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "board_config.h"

#include "ll_gdma.h"
#include "ll_i2s_div.h"
#include "ll_idf.h"
#include "ll_pcm_ring.h"

#include "hal/dma_types.h"
#include "hal/i2s_ll.h"
#include "hal/i2s_periph.h"
#include "soc/soc_caps.h"

#if CONFIG_IDF_TARGET_ESP32P4
#include "hal/cache_ll.h"
#endif

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#if !SOC_AHB_GDMA_SUPPORTED
#error "hal_i2s.c moves the samples with the general DMA; the plain ESP32's I2S has a DMA of its own, and no board of it declares audio.speaker"
#endif

static const char *TAG = "duneos/hal_i2s";

#define WAIT_MS          500u
#define I2S_PORT         0
#define I2S_HW           I2S_LL_GET_HW(I2S_PORT)
#define SAMPLE_BITS      16
#define SLOTS            2u                 /* Philips: left and right, whatever the stream has */
#define CLOCKS_PER_SAMPLE  256u               /* ESP-IDF's default ratio, and the one lib/es8311 expects */
#define BCLK_DIV         (CLOCKS_PER_SAMPLE / (SLOTS * SAMPLE_BITS))
#ifdef I2S_LL_DEFAULT_CLK_SRC
#define I2S_SRC          I2S_LL_DEFAULT_CLK_SRC
#else
#define I2S_SRC          I2S_CLK_SRC_DEFAULT
#endif

/* The ESP32-P4's CPU reaches the internal RAM through a cache the DMA does not see: the buffers take
 * whole cache lines, and the CPU uses their uncached address. */
#if CONFIG_IDF_TARGET_ESP32P4
#define DMA_ALIGN        CONFIG_CACHE_L1_CACHE_LINE_SIZE
#define CPU_ADDR(p)      ((void *)CACHE_LL_L2MEM_NON_CACHE_ADDR(p))
#else
#define DMA_ALIGN        4u
#define CPU_ADDR(p)      (p)
#endif
#define DMA_ROUND(n)     (((n) + DMA_ALIGN - 1u) & ~(size_t)(DMA_ALIGN - 1u))

static struct {
    dma_descriptor_align4_t *desc;          /* the ring, as the DMA sees it; NULL when it is gone */
    osal_sem_t    ended;                    /* given at the end of each buffer; NULL: closed */
    intr_handle_t intr;
    ll_pcm_ring_t ring;
    ll_pcm_slot_t slot;                     /* the buffer the task is in, while pos > 0 */
    uint32_t      pos;
    uint32_t      out_by;                   /* the deadline of the last buffer written to */
    uint32_t      rate;
    uint16_t      frames;                   /* a buffer's */
    uint8_t       channels;
    uint8_t       descs;
    int8_t        dma;
    bool          running;
    bool          written;                  /* something real is queued: out_by means something */
    bool          capture;
} s;

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;

/* The codec drives both slots on capture and the controller delivers both, so a mono read is the
 * left slot taken out of a stereo stream. */
static uint32_t wire_channels(void)
{
    return s.capture ? SLOTS : s.channels;
}

static size_t buf_bytes(uint32_t channels)
{
    return (size_t)s.frames * channels * sizeof(int16_t);
}

static uint8_t *buf_at(uint32_t i)
{
    dma_descriptor_align4_t *d = CPU_ADDR(s.desc);
    return CPU_ADDR(d[i].buffer);
}

static void dma_isr(void *arg)
{
    (void)arg;
    if (!(ll_gdma_intr_take(!s.capture, s.dma) & (s.capture ? GDMA_LL_EVENT_RX_SUC_EOF : GDMA_LL_EVENT_TX_EOF)))
        return;
    uint32_t at = ll_gdma_eof_desc(!s.capture, s.dma) - (uint32_t)(uintptr_t)s.desc;
    if (at >= s.descs * sizeof(*s.desc))
        return;
    uint8_t first;
    osal_critical_enter_isr(&s_lock);
    uint32_t late = s.ring.late;
    uint8_t count = ll_pcm_ring_ended(&s.ring, (uint8_t)(at / sizeof(*s.desc)), &first);
    if (!s.capture && !s.written)
        s.ring.late = late;                 /* nothing to play: nobody is late */
    if (!s.capture)
        for (uint8_t i = 0; i < count; i++)
            memset(buf_at((first + i) % s.descs), 0, buf_bytes(s.channels));
    osal_critical_exit_isr(&s_lock);
    bool woken = false;
    osal_sem_give_from_isr(s.ended, &woken);
    osal_yield_from_isr(woken);
}

/* ----- the ring ----- */

static void *dma_block(size_t len)
{
    void *p = osal_mem_aligned_alloc(DMA_ALIGN, DMA_ROUND(len), OSAL_MEM_DMA);
#if CONFIG_IDF_TARGET_ESP32P4
    if (p && !ll_cache_forget(p, DMA_ROUND(len))) {
        osal_mem_free(p);
        p = NULL;
    }
#endif
    if (p)
        memset(CPU_ADDR(p), 0, len);
    return p;
}

static void ring_free(void)
{
    if (!s.desc)
        return;
    dma_descriptor_align4_t *d = CPU_ADDR(s.desc);
    for (uint32_t i = 0; i < s.descs; i++)
        osal_mem_free(d[i].buffer);
    osal_mem_free(s.desc);
    s.desc = NULL;
}

/* One allocation per buffer: a heap in pieces has room for them where it has none for the ring. */
static int ring_alloc(void)
{
    size_t len = buf_bytes(wire_channels());
    s.desc = dma_block(s.descs * sizeof(*s.desc));
    if (!s.desc)
        return -ENOMEM;
    dma_descriptor_align4_t *d = CPU_ADDR(s.desc);
    for (uint32_t i = 0; i < s.descs; i++) {
        d[i].buffer = dma_block(len);
        if (!d[i].buffer) {
            ring_free();
            return -ENOMEM;
        }
        d[i].dw0.size = len;
        d[i].dw0.length = len;
        d[i].dw0.suc_eof = 1;
        d[i].dw0.owner = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
        d[i].next = &s.desc[(i + 1u) % s.descs];
    }
    return 0;
}

/* ----- the port ----- */

static int clock_set(uint32_t rate_hz)
{
    ll_i2s_div_t div;
    if (ll_i2s_divider(ll_clk_src_hz(I2S_SRC, false), rate_hz * CLOCKS_PER_SAMPLE, I2S_LL_CLK_FRAC_DIV_N_MAX,
                       I2S_LL_CLK_FRAC_DIV_AB_MAX, &div) != 0)
        return -EINVAL;
    const hal_utils_clk_div_t mclk = { .integer = div.integer, .numerator = div.numerator, .denominator = div.denominator };
    LL_PERIPH_ATOMIC() {
        if (s.capture) {
            i2s_ll_rx_enable_clock(I2S_HW);
            i2s_ll_mclk_bind_to_rx_clk(I2S_HW);
            i2s_ll_rx_clk_set_src(I2S_HW, I2S_SRC);
            i2s_ll_rx_set_mclk(I2S_HW, &mclk);
        } else {
            i2s_ll_tx_enable_clock(I2S_HW);
            i2s_ll_mclk_bind_to_tx_clk(I2S_HW);
            i2s_ll_tx_clk_set_src(I2S_HW, I2S_SRC);
            i2s_ll_tx_set_mclk(I2S_HW, &mclk);
        }
    }
    if (s.capture)
        i2s_ll_rx_set_bck_div_num(I2S_HW, BCLK_DIV);
    else
        i2s_ll_tx_set_bck_div_num(I2S_HW, BCLK_DIV);
    return 0;
}

/* Philips: the word select is low on the left slot and moves one bit before the data. */
static void slots_set(void)
{
    i2s_ll_share_bck_ws(I2S_HW, false);
    if (s.capture) {
        i2s_ll_rx_reset(I2S_HW);
        i2s_ll_rx_set_slave_mod(I2S_HW, false);
        i2s_ll_rx_set_sample_bit(I2S_HW, SAMPLE_BITS, SAMPLE_BITS);
        i2s_ll_rx_enable_mono_mode(I2S_HW, false);
        i2s_ll_rx_enable_msb_shift(I2S_HW, true);
        i2s_ll_rx_set_ws_width(I2S_HW, SAMPLE_BITS);
        i2s_ll_rx_select_std_slot(I2S_HW, I2S_STD_SLOT_BOTH);
        i2s_ll_rx_set_half_sample_bit(I2S_HW, SAMPLE_BITS);
        i2s_ll_rx_set_ws_idle_pol(I2S_HW, false);
        i2s_ll_rx_set_bit_order(I2S_HW, false);
        i2s_ll_rx_enable_left_align(I2S_HW, true);
        i2s_ll_rx_enable_big_endian(I2S_HW, false);
        i2s_ll_rx_set_eof_num(I2S_HW, (int)buf_bytes(wire_channels()));
        i2s_ll_rx_enable_std(I2S_HW);
    } else {
        /* One channel is sent on both slots. */
        bool mono = s.channels == 1;
        i2s_ll_tx_reset(I2S_HW);
        i2s_ll_tx_set_slave_mod(I2S_HW, false);
        i2s_ll_tx_set_sample_bit(I2S_HW, SAMPLE_BITS, SAMPLE_BITS);
        i2s_ll_tx_enable_msb_shift(I2S_HW, true);
        i2s_ll_tx_set_ws_width(I2S_HW, SAMPLE_BITS);
        i2s_ll_tx_enable_mono_mode(I2S_HW, mono);
        i2s_ll_tx_select_std_slot(I2S_HW, mono ? I2S_STD_SLOT_LEFT : I2S_STD_SLOT_BOTH);
        i2s_ll_tx_set_skip_mask(I2S_HW, false);
        i2s_ll_tx_set_half_sample_bit(I2S_HW, SAMPLE_BITS);
        i2s_ll_tx_set_ws_idle_pol(I2S_HW, false);
        i2s_ll_tx_set_bit_order(I2S_HW, false);
        i2s_ll_tx_enable_left_align(I2S_HW, true);
        i2s_ll_tx_enable_big_endian(I2S_HW, false);
        i2s_ll_tx_enable_std(I2S_HW);
    }
}

/* HAL_I2S_NO_PADS: the probe build of a board whose amplifier has no switch. The port and the
 * DMA run, and no signal of theirs reaches a pad. */
static void pads_connect(const duneos_hal_i2s_config_t *cfg, bool connect)
{
#ifndef HAL_I2S_NO_PADS
    __auto_type sig = &i2s_periph_signal[I2S_PORT];
    const struct { int pin; uint32_t signal; } out[] = {
#ifdef DUNEOS_AUDIO_CODEC_ES8311
        { DUNEOS_AUDIO_MCLK_PIN, sig->mck_out_sig },
#endif
        { cfg ? cfg->bclk_pin : DUNEOS_AUDIO_BCLK_PIN, s.capture ? sig->m_rx_bck_sig : sig->m_tx_bck_sig },
        { cfg ? cfg->ws_pin : DUNEOS_AUDIO_WS_PIN, s.capture ? sig->m_rx_ws_sig : sig->m_tx_ws_sig },
        { s.capture ? -1 : cfg ? cfg->dout_pin : DUNEOS_AUDIO_DOUT_PIN, sig->data_out_sig },
    };
    for (unsigned i = 0; i < sizeof(out) / sizeof(out[0]); i++) {
        if (out[i].pin < 0)
            continue;
        if (connect)
            ll_gpio_route_out(out[i].pin, out[i].signal);
        else
            ll_gpio_release(out[i].pin);
    }
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    if (s.capture && connect) {
        gpio_dev_t *g = GPIO_LL_GET_HW(0);
        ll_pad_func_sel(g, DUNEOS_AUDIO_DIN_PIN, PIN_FUNC_GPIO);
        gpio_ll_input_enable(g, DUNEOS_AUDIO_DIN_PIN);
        ll_pad_matrix_in(DUNEOS_AUDIO_DIN_PIN, sig->data_in_sig);
    }
#endif
#else
    (void)cfg;
    (void)connect;
#endif
}

static void port_down(void)
{
    LL_PERIPH_ATOMIC() {
        if (s.capture)
            i2s_ll_rx_disable_clock(I2S_HW);
        else
            i2s_ll_tx_disable_clock(I2S_HW);
        i2s_ll_enable_core_clock(I2S_HW, false);
        i2s_ll_enable_bus_clock(I2S_PORT, false);
    }
    ll_clk_src_disable(I2S_SRC);
}

static void go(void)
{
    bool tx = !s.capture;
    if (tx)
        for (uint32_t i = 0; i < s.descs; i++)
            memset(buf_at(i), 0, buf_bytes(s.channels));
    s.pos = 0;
    s.written = false;
    ll_pcm_ring_start(&s.ring, s.descs, tx);
    (void)osal_sem_take(s.ended, 0);

    if (tx) i2s_ll_tx_reset(I2S_HW); else i2s_ll_rx_reset(I2S_HW);
    ll_gdma_reset(tx, s.dma);
    if (tx) i2s_ll_tx_reset_fifo(I2S_HW); else i2s_ll_rx_reset_fifo(I2S_HW);
    (void)ll_gdma_intr_take(tx, s.dma);
    ll_gdma_intr(tx, s.dma, tx ? GDMA_LL_EVENT_TX_EOF : GDMA_LL_EVENT_RX_SUC_EOF, true);
    ll_gdma_start(tx, s.dma, (uint32_t)(uintptr_t)s.desc);
    if (tx) i2s_ll_tx_start(I2S_HW); else i2s_ll_rx_start(I2S_HW);
    s.running = true;
}

static void halt(void)
{
    if (!s.running)
        return;
    bool tx = !s.capture;
    if (tx) i2s_ll_tx_stop(I2S_HW); else i2s_ll_rx_stop(I2S_HW);
    ll_gdma_stop(tx, s.dma);
    ll_gdma_intr(tx, s.dma, UINT32_MAX, false);
    s.running = false;
}

/* ----- the API ----- */

static int stream_open(const duneos_hal_i2s_config_t *cfg, bool capture)
{
    if (s.ended) return -EBUSY;
    if (cfg->channels < 1 || cfg->channels > SLOTS || cfg->dma_desc_num < 2 || cfg->dma_desc_num > UINT8_MAX)
        return -EINVAL;

    s.descs = (uint8_t)cfg->dma_desc_num;
    s.frames = (uint16_t)cfg->dma_frame_num;
    s.channels = (uint8_t)cfg->channels;
    s.capture = capture;
    s.running = false;

    /* The ring is several blocks: refused as a whole, before any is taken. */
    osal_mem_info_t before, dma;
    osal_mem_info(OSAL_MEM_INTERNAL, &before);
    osal_mem_info(OSAL_MEM_DMA, &dma);
    if (before.total_free < cfg->budget_bytes || dma.largest_free < buf_bytes(SLOTS)) {
        klog_w(TAG, "open refused: %u B internal free, budget %u B",
               (unsigned)before.total_free, (unsigned)cfg->budget_bytes);
        return -ENOMEM;
    }

    int rc = ring_alloc();
    if (rc != 0)
        return rc;
    s.ended = osal_sem_create_binary();
    if (!s.ended) {
        rc = -ENOMEM;
        goto fail_ring;
    }
    s.dma = (int8_t)ll_gdma_take(!capture);
    if (s.dma < 0) {
        klog_e(TAG, "no DMA channel free");
        rc = -EBUSY;
        goto fail_sem;
    }
    if (!ll_clk_src_enable(I2S_SRC)) {
        rc = -EIO;
        goto fail_dma;
    }
    LL_PERIPH_ATOMIC() {
        i2s_ll_enable_bus_clock(I2S_PORT, true);
        i2s_ll_reset_register(I2S_PORT);
        i2s_ll_enable_core_clock(I2S_HW, true);
    }
    slots_set();
    rc = clock_set(cfg->rate_hz);
    if (rc != 0)
        goto fail_port;
    ll_gdma_connect(!capture, s.dma, SOC_GDMA_TRIG_PERIPH_I2S0);
    if (ll_intr_alloc((capture ? LL_GDMA_RX_IRQ0 : LL_GDMA_TX_IRQ0) + s.dma, ESP_INTR_FLAG_LOWMED, dma_isr, NULL,
                      &s.intr) != ESP_OK) {
        rc = -ENOMEM;
        goto fail_port;
    }
    pads_connect(cfg, true);
    s.rate = cfg->rate_hz;

    osal_mem_info_t after;
    osal_mem_info(OSAL_MEM_INTERNAL, &after);
    klog_i(TAG, "open: %u B internal held (budget %u B)",
           (unsigned)(before.total_free > after.total_free ? before.total_free - after.total_free : 0),
           (unsigned)cfg->budget_bytes);
    return 0;

fail_port:
    port_down();
fail_dma:
    ll_gdma_give(!capture, s.dma);
fail_sem:
    osal_sem_destroy(s.ended);
    s.ended = NULL;
fail_ring:
    ring_free();
    return rc;
}

int duneos_hal_i2s_open(const duneos_hal_i2s_config_t *cfg)
{
    return stream_open(cfg, false);
}

int duneos_hal_i2s_set_format(uint32_t rate_hz, uint32_t channels)
{
    if (!s.ended) return -EBADF;
    if (!s.desc) return -EIO;
    if (channels < 1 || channels > SLOTS) return -EINVAL;
    halt();

    uint32_t old_wire = wire_channels();
    uint8_t  old_channels = s.channels;
    int rc = clock_set(rate_hz);
    if (rc != 0) {
        (void)clock_set(s.rate);
        return rc;
    }
    s.channels = (uint8_t)channels;
    if (wire_channels() != old_wire) {
        /* The two rings never exist together: the old one is given back first, and made again when the
         * new one does not fit. */
        ring_free();
        rc = ring_alloc();
        if (rc != 0) {
            s.channels = old_channels;
            (void)clock_set(s.rate);
            if (ring_alloc() != 0)
                klog_e(TAG, "format rollback failed, channel unusable until close");
            return rc;
        }
    }
    slots_set();
    s.rate = rate_hz;
    return 0;
}

/* Bytes the task may move in the buffer it is in, taking the next one when it is done with that or
 * the DMA has caught up with it. 0 with none: at once, or after WAIT_MS. */
static size_t slot_room(size_t size, bool wait)
{
    for (;;) {
        osal_critical_enter(&s_lock);
        if (s.pos == size || (s.pos > 0 && !ll_pcm_ring_holds(&s.ring, &s.slot)))
            s.pos = 0;
        bool have = s.pos > 0 || ll_pcm_ring_take(&s.ring, &s.slot);
        osal_critical_exit(&s_lock);
        if (have)
            return size - s.pos;
        if (!wait || osal_sem_take(s.ended, WAIT_MS) != 0)
            return 0;
    }
}

int duneos_hal_i2s_write(const void *buf, size_t len)
{
    if (!s.ended || s.capture) return -EBADF;
    if (!s.desc) return -EIO;
    size_t ring = duneos_hal_i2s_ring_bytes(), size = buf_bytes(s.channels), done = 0;
    if (len > ring) len = ring;
    if (!s.running) go();
    while (done < len) {
        size_t n = slot_room(size, true);
        if (n == 0)
            return done ? (int)done : -ETIMEDOUT;
        if (n > len - done) n = len - done;
        memcpy(buf_at(s.slot.index) + s.pos, (const uint8_t *)buf + done, n);
        s.pos += n;
        s.out_by = s.slot.deadline;
        s.written = true;
        done += n;
    }
    return (int)done;
}

/* The last buffer written has left the DMA, then one more: the samples still in the port's own
 * FIFO are fewer than a buffer. */
int duneos_hal_i2s_drain(void)
{
    if (!s.ended || !s.running || s.capture) return 0;
    if (!s.desc) return -EIO;
    uint32_t late = s.ring.late;
    while (s.written) {
        osal_critical_enter(&s_lock);
        bool out = ll_pcm_ring_passed(&s.ring, s.out_by + 1u);
        osal_critical_exit(&s_lock);
        if (out) {
            s.written = false;
            s.pos = 0;
            s.ring.late = late;             /* the end of a stream is not a late writer */
        } else if (osal_sem_take(s.ended, WAIT_MS) != 0) {
            return -ETIMEDOUT;
        }
    }
    return 0;
}

int duneos_hal_i2s_stop(void)
{
    if (!s.ended) return -EBADF;
    halt();
    return 0;
}

int duneos_hal_i2s_close(void)
{
    if (!s.ended) return 0;
    halt();
    (void)ll_intr_free(s.intr);
    ll_gdma_give(!s.capture, s.dma);
    pads_connect(NULL, false);
    port_down();
    ring_free();
    osal_sem_destroy(s.ended);
    s.ended = NULL;
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    klog_i(TAG, "close: %u %s", (unsigned)s.ring.late, s.capture ? "RX overflows" : "TX starvation events");
#endif
    return 0;
}

size_t duneos_hal_i2s_ring_bytes(void)
{
    return s.ended && s.desc ? (size_t)s.descs * buf_bytes(s.channels) : 0;
}

#ifdef DUNEOS_AUDIO_CODEC_ES8311
int duneos_hal_i2s_open_capture(const duneos_hal_i2s_config_t *cfg)
{
    return stream_open(cfg, true);
}

int duneos_hal_i2s_start(void)
{
    if (!s.ended) return -EBADF;
    if (!s.desc) return -EIO;
    if (!s.running) go();
    return 0;
}

int duneos_hal_i2s_read(void *buf, size_t len)
{
    if (!s.ended || !s.capture) return -EBADF;
    if (!s.desc) return -EIO;
    size_t ring = duneos_hal_i2s_ring_bytes(), frame = s.channels * sizeof(int16_t);
    size_t size = buf_bytes(SLOTS), done = 0;
    if (len > ring) len = ring;
    if (!s.running) go();
    while (len - done >= frame) {
        size_t n = slot_room(size, done == 0) / (SLOTS * sizeof(int16_t));  /* frames */
        if (n == 0)
            return done ? (int)done : -ETIMEDOUT;
        if (n > (len - done) / frame) n = (len - done) / frame;
        const int16_t *from = (const int16_t *)(buf_at(s.slot.index) + s.pos);
        if (s.channels == SLOTS) {
            memcpy((uint8_t *)buf + done, from, n * frame);
        } else {
            uint8_t *to = (uint8_t *)buf + done;            /* an app's buffer need not be aligned */
            for (size_t i = 0; i < n; i++)
                memcpy(to + i * frame, &from[SLOTS * i], frame);
        }
        s.pos += n * SLOTS * sizeof(int16_t);
        done += n * frame;
    }
    return (int)done;
}
#endif
