/*
 * I2S HAL on ESP-IDF's i2s_std driver: the comparison backend of hal_i2s.c, never in a shipped image
 * (arch.cmake).
 * ESP-IDF types stay inside this translation unit.
 */
#include "duneos/hal_i2s.h"
#include "duneos/klog.h"

#include "driver/i2s_std.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "board_config.h"

#include <errno.h>
#include <stdbool.h>

static const char *TAG = "duneos/hal_i2s";

#define WRITE_TIMEOUT_MS 500u
#define INTERNAL_CAPS    (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#define DMA_CAPS         (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)

/* Drain feeds silence from flash: i2s_channel_write copies into the ring. */
static const uint8_t s_silence[256];

static i2s_chan_handle_t s_tx;
static bool              s_running;
static uint32_t          s_channels;
static uint32_t          s_rate;
/* A failed format change whose rollback also failed: the ring may be gone. */
static bool              s_broken;
static uint32_t          s_desc_num;
static uint32_t          s_frame_num;

#ifdef DUNEOS_AUDIO_CODEC_ES8311
/* A board with a codec behind the port: MCLK out, and a capture direction on
 * the same pins. Every line of it is compiled out of a board that has none. */
static bool              s_open_capture;
static bool              s_is_rx;
static volatile uint32_t s_overflows;

static bool on_queue_overflow(i2s_chan_handle_t h, i2s_event_data_t *ev, void *arg)
{
    (void)h; (void)ev; (void)arg;
    s_overflows++;
    return false;
}
#endif

static int errno_of(esp_err_t err)
{
    switch (err) {
    case ESP_OK:                return 0;
    case ESP_ERR_NO_MEM:        return -ENOMEM;
    case ESP_ERR_INVALID_ARG:   return -EINVAL;
    case ESP_ERR_TIMEOUT:       return -ETIMEDOUT;
    case ESP_ERR_NOT_FOUND:     return -EBUSY;
    default:                    return -EIO;
    }
}

static size_t buf_bytes(uint32_t channels)
{
    return (size_t)s_frame_num * channels * sizeof(int16_t);
}

static i2s_std_slot_config_t slot_cfg(uint32_t channels)
{
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    /* The codec drives both slots on capture and the controller delivers both, so a
     * mono read is the left slot taken out of a stereo stream. */
    if (s_is_rx) channels = 2;
#endif
    i2s_std_slot_config_t slot = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
        I2S_DATA_BIT_WIDTH_16BIT,
        channels == 1 ? I2S_SLOT_MODE_MONO : I2S_SLOT_MODE_STEREO);
    return slot;
}

static int halt(void)
{
    if (!s_running) return 0;
    int rc = errno_of(i2s_channel_disable(s_tx));
    if (rc == 0) s_running = false;
    return rc;
}

int duneos_hal_i2s_open(const duneos_hal_i2s_config_t *cfg)
{
    if (s_tx) return -EBUSY;
    if (cfg->channels < 1 || cfg->channels > 2) return -EINVAL;
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    const bool capture = s_open_capture;
    s_open_capture = false;
#endif

    s_desc_num  = cfg->dma_desc_num;
    s_frame_num = cfg->dma_frame_num;

    /* i2s_new_channel and friends allocate in a dozen steps; pre-flight the
     * whole budget so a tight heap gets -ENOMEM before any of them runs. */
    size_t before = heap_caps_get_free_size(INTERNAL_CAPS);
    if (before < cfg->budget_bytes ||
        heap_caps_get_largest_free_block(DMA_CAPS) < buf_bytes(2)) {
        klog_w(TAG, "open refused: %u B internal free, budget %u B",
               (unsigned)before, (unsigned)cfg->budget_bytes);
        return -ENOMEM;
    }

    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    chan.dma_desc_num  = cfg->dma_desc_num;
    chan.dma_frame_num = cfg->dma_frame_num;
    chan.auto_clear    = true;
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    esp_err_t err = capture ? i2s_new_channel(&chan, NULL, &s_tx)
                            : i2s_new_channel(&chan, &s_tx, NULL);
#else
    esp_err_t err = i2s_new_channel(&chan, &s_tx, NULL);
#endif
    if (err != ESP_OK) {
        s_tx = NULL;
        klog_e(TAG, "i2s_new_channel: %s", esp_err_to_name(err));
        return errno_of(err);
    }

#ifdef DUNEOS_AUDIO_CODEC_ES8311
    s_is_rx = capture;
#endif
    i2s_std_config_t std = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(cfg->rate_hz),
        .slot_cfg = slot_cfg(cfg->channels),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = (gpio_num_t)cfg->bclk_pin,
            .ws   = (gpio_num_t)cfg->ws_pin,
            .dout = (gpio_num_t)cfg->dout_pin,
            .din  = I2S_GPIO_UNUSED,
        },
    };
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    std.gpio_cfg.mclk = (gpio_num_t)DUNEOS_AUDIO_MCLK_PIN;
    if (capture) {
        std.gpio_cfg.dout = I2S_GPIO_UNUSED;
        std.gpio_cfg.din  = (gpio_num_t)DUNEOS_AUDIO_DIN_PIN;
    }
#endif
#ifdef DUNEOS_HAL_I2S_NO_PADS
    std.gpio_cfg.bclk = std.gpio_cfg.ws = std.gpio_cfg.dout = I2S_GPIO_UNUSED;
#endif
    err = i2s_channel_init_std_mode(s_tx, &std);
    if (err != ESP_OK) {
        klog_e(TAG, "i2s_channel_init_std_mode: %s", esp_err_to_name(err));
        i2s_del_channel(s_tx);
        s_tx = NULL;
        return errno_of(err);
    }
    s_channels = cfg->channels;
    s_rate     = cfg->rate_hz;
    s_running  = false;
    s_broken   = false;
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    s_is_rx     = capture;
    s_overflows = 0;
    const i2s_event_callbacks_t cbs = {
        .on_send_q_ovf = on_queue_overflow,
        .on_recv_q_ovf = on_queue_overflow,
    };
    if (i2s_channel_register_event_callback(s_tx, &cbs, NULL) != ESP_OK)
        klog_w(TAG, "no overflow counter");
#endif

    size_t after = heap_caps_get_free_size(INTERNAL_CAPS);
    klog_i(TAG, "open: %u B internal held (budget %u B)",
           (unsigned)(before > after ? before - after : 0),
           (unsigned)cfg->budget_bytes);
    return 0;
}

static int reconfig(uint32_t rate_hz, uint32_t channels, bool slot_too)
{
    esp_err_t err;
    if (slot_too) {
        i2s_std_slot_config_t slot = slot_cfg(channels);
        err = i2s_channel_reconfig_std_slot(s_tx, &slot);
        if (err != ESP_OK) return errno_of(err);
        s_channels = channels;
    }
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(rate_hz);
    err = i2s_channel_reconfig_std_clock(s_tx, &clk);
    if (err != ESP_OK) return errno_of(err);
    s_rate = rate_hz;
    return 0;
}

int duneos_hal_i2s_set_format(uint32_t rate_hz, uint32_t channels)
{
    if (!s_tx) return -EBADF;
    if (s_broken) return -EIO;
    if (channels < 1 || channels > 2) return -EINVAL;
    int rc = halt();
    if (rc < 0) return rc;

    if (channels > s_channels &&
        heap_caps_get_largest_free_block(DMA_CAPS) < buf_bytes(channels))
        return -ENOMEM;

    uint32_t old_rate = s_rate, old_channels = s_channels;
    rc = reconfig(rate_hz, channels, channels != s_channels);
    if (rc == 0) return 0;

    /* A failed slot change may already have freed the old ring, so the
     * rollback rebuilds it unconditionally. */
    if (reconfig(old_rate, old_channels, true) < 0) {
        s_broken = true;
        klog_e(TAG, "format rollback failed, channel unusable until close");
    }
    return rc;
}

int duneos_hal_i2s_write(const void *buf, size_t len)
{
    if (!s_tx) return -EBADF;
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    if (s_is_rx) return -EBADF;
#endif
    if (s_broken) return -EIO;
    size_t ring = duneos_hal_i2s_ring_bytes();
    if (len > ring) len = ring;
    if (!s_running) {
        esp_err_t err = i2s_channel_enable(s_tx);
        if (err != ESP_OK) return errno_of(err);
        s_running = true;
    }
    size_t done = 0;
    esp_err_t err = i2s_channel_write(s_tx, buf, len, &done, WRITE_TIMEOUT_MS);
    if (done > 0) return (int)done;
    return errno_of(err);
}

int duneos_hal_i2s_drain(void)
{
    if (!s_tx || !s_running) return 0;
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    if (s_is_rx) return 0;
#endif
    if (s_broken) return -EIO;
    /* ESP-IDF has no "played out" event a writer can wait on. A ring of
     * silence plus one buffer cannot be queued until every buffer holding
     * real samples has been clocked out and handed back. */
    size_t left = duneos_hal_i2s_ring_bytes() + buf_bytes(s_channels);
    while (left > 0) {
        size_t chunk = left < sizeof(s_silence) ? left : sizeof(s_silence);
        size_t done = 0;
        esp_err_t err = i2s_channel_write(s_tx, s_silence, chunk, &done,
                                          WRITE_TIMEOUT_MS);
        if (err != ESP_OK && done == 0) return errno_of(err);
        left -= done;
    }
    return 0;
}

int duneos_hal_i2s_stop(void)
{
    if (!s_tx) return -EBADF;
    return halt();
}

int duneos_hal_i2s_close(void)
{
    if (!s_tx) return 0;
    halt();
    esp_err_t err = i2s_del_channel(s_tx);
    if (err != ESP_OK) {
        klog_e(TAG, "i2s_del_channel: %s", esp_err_to_name(err));
        return errno_of(err);
    }
    s_tx       = NULL;
    s_channels = 0;
    s_broken   = false;
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    klog_i(TAG, "close: %u %s", (unsigned)s_overflows,
           s_is_rx ? "RX overflows" : "TX starvation events");
    s_is_rx = false;
#endif
    return 0;
}

size_t duneos_hal_i2s_ring_bytes(void)
{
    return s_tx && !s_broken ? (size_t)s_desc_num * buf_bytes(s_channels) : 0;
}

#ifdef DUNEOS_AUDIO_CODEC_ES8311
int duneos_hal_i2s_open_capture(const duneos_hal_i2s_config_t *cfg)
{
    s_open_capture = true;
    int rc = duneos_hal_i2s_open(cfg);
    s_open_capture = false;
    return rc;
}

int duneos_hal_i2s_start(void)
{
    if (!s_tx) return -EBADF;
    if (s_broken) return -EIO;
    if (s_running) return 0;
    esp_err_t err = i2s_channel_enable(s_tx);
    if (err != ESP_OK) return errno_of(err);
    s_running = true;
    return 0;
}

int duneos_hal_i2s_read(void *buf, size_t len)
{
    if (!s_tx || !s_is_rx) return -EBADF;
    if (s_broken) return -EIO;
    size_t ring = duneos_hal_i2s_ring_bytes();
    if (len > ring) len = ring;
    int rc = duneos_hal_i2s_start();
    if (rc < 0) return rc;
    if (s_channels == 2) {
        size_t done = 0;
        esp_err_t err = i2s_channel_read(s_tx, buf, len & ~(size_t)3, &done, WRITE_TIMEOUT_MS);
        if (done > 0) return (int)done;
        return errno_of(err);
    }
    int16_t pair[256];
    int16_t *out = buf;
    size_t frames = len / sizeof(int16_t);
    if (frames > 128) frames = 128;
    size_t done = 0;
    esp_err_t err = i2s_channel_read(s_tx, pair, frames * 2 * sizeof(int16_t), &done,
                                     WRITE_TIMEOUT_MS);
    size_t got = done / (2 * sizeof(int16_t));
    for (size_t i = 0; i < got; i++) out[i] = pair[2 * i];
    if (got > 0) return (int)(got * sizeof(int16_t));
    return errno_of(err);
}
#endif

/* Tells the probe which backend is linked. */
__attribute__((weak)) const char duneos_hal_periph_idf_marker = 1;
