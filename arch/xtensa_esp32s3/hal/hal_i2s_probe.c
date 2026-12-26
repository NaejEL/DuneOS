/*
 * Comparison probe of the I2S HAL (chosen at configure time, see arch.cmake): never in a shipped
 * image, and never heard. On the ESP32-S3 boards, whose amplifiers have no switch, the build connects
 * no pad (HAL_I2S_NO_PADS); on a board with a codec the amplifier's switch is held off
 * for the whole boot. It reads the registers back and times the DMA: a ring that is kept full
 * takes data at the sample rate and at no other. The same file measures hal_i2s.c and hal_i2s_idf.c.
 */
#include "board_config.h"
#include "sdkconfig.h"

#include "duneos/driver_init.h"
#include "duneos/hal_i2s.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "ll_idf.h"

#include "hal/i2s_ll.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "soc/hp_sys_clkrst_struct.h"
#endif

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#if !defined(HAL_I2S_NO_PADS) && !defined(CONFIG_DUNEOS_AUDIO_PA_HOLD_OFF)
#error "this probe plays a ramp: build it with the amplifier held off (arch/riscv32/arch.cmake says how)"
#endif

static const char *TAG = "duneos/i2s_probe";

extern const char duneos_hal_periph_idf_marker __attribute__((weak));

#define PROBE_DESCS       4u
#define PROBE_FRAMES      240u
#define PROBE_BUDGET      6144u
#define PROBE_REOPENS     2
#define PROBE_TOL_PERMIL  15u       /* one buffer in the half second measured, and the tick */
#define PROBE_SHOWN_RATE  44100u
#define MICROS_PER_SECOND          1000000ull

/* The registers are for the comparison of the backends, which has the log to itself (arch.cmake). */
static void registers(const char *step)
{
#ifndef HAL_PROBE_ALONE
    (void)step;
#else
    i2s_dev_t *hw = I2S_LL_GET_HW(0);
    klog_i(TAG, "%s: tx conf=0x%08x conf1=0x%08x tdm=0x%08x rx conf=0x%08x conf1=0x%08x tdm=0x%08x", step,
           (unsigned)hw->tx_conf.val, (unsigned)hw->tx_conf1.val, (unsigned)hw->tx_tdm_ctrl.val,
           (unsigned)hw->rx_conf.val, (unsigned)hw->rx_conf1.val, (unsigned)hw->rx_tdm_ctrl.val);
#if CONFIG_IDF_TARGET_ESP32P4
    klog_i(TAG, "%s: clk 11=0x%08x 12=0x%08x 13=0x%08x 14=0x%08x", step, (unsigned)HP_SYS_CLKRST.peri_clk_ctrl11.val,
           (unsigned)HP_SYS_CLKRST.peri_clk_ctrl12.val, (unsigned)HP_SYS_CLKRST.peri_clk_ctrl13.val,
           (unsigned)HP_SYS_CLKRST.peri_clk_ctrl14.val);
#else
    klog_i(TAG, "%s: clk tx=0x%08x div=0x%08x", step, (unsigned)hw->tx_clkm_conf.val, (unsigned)hw->tx_clkm_div_conf.val);
#endif
#endif
}

static size_t internal_free(void)
{
    osal_mem_info_t m;
    osal_mem_info(OSAL_MEM_INTERNAL, &m);
    return m.total_free;
}

static duneos_hal_i2s_config_t config(uint32_t rate, uint32_t channels)
{
    return (duneos_hal_i2s_config_t){
        .bclk_pin = DUNEOS_AUDIO_BCLK_PIN, .ws_pin = DUNEOS_AUDIO_WS_PIN, .dout_pin = DUNEOS_AUDIO_DOUT_PIN,
        .rate_hz = rate, .channels = channels, .dma_desc_num = PROBE_DESCS, .dma_frame_num = PROBE_FRAMES,
        .budget_bytes = PROBE_BUDGET,
    };
}

typedef int (*move_t)(void *buf, size_t len);
static int play(void *buf, size_t len) { return duneos_hal_i2s_write(buf, len); }

/* Half a second of data through a ring that is already full: what the DMA really takes. */
static bool rate_check(const char *what, move_t move, uint32_t rate, uint32_t channels, int16_t *buf, size_t len)
{
    size_t frame = channels * sizeof(int16_t);
    size_t want = rate / 2u * frame;
    int rc = 0;
    for (size_t got = 0; got < duneos_hal_i2s_ring_bytes() * 2u && rc >= 0; got += (size_t)rc)
        rc = move(buf, len);
    size_t moved = 0;
    uint64_t t0 = duneos_hal_monotonic_us();
    while (moved < want && rc >= 0) {
        rc = move(buf, len);
        moved += rc > 0 ? (size_t)rc : 0;
    }
    uint64_t us = duneos_hal_monotonic_us() - t0;
    uint32_t hz = us ? (uint32_t)((uint64_t)(moved / frame) * MICROS_PER_SECOND / us) : 0;
    uint32_t off = hz > rate ? hz - rate : rate - hz;
    uint32_t slack = rate * PROBE_TOL_PERMIL / 1000u + PROBE_FRAMES * 2u;
    bool ok = rc >= 0 && off <= slack;
#ifndef HAL_PROBE_ALONE
    if (!ok)
#endif
        klog_i(TAG, "%s %u Hz x%u: rc=%d, %u bytes in %u us = %u Hz %s", what, (unsigned)rate, (unsigned)channels,
               rc < 0 ? rc : 0, (unsigned)moved, (unsigned)us, (unsigned)hz, ok ? "ok" : "FAIL");
    return ok;
}

static void i2s_probe_run(void)
{
    static const struct { uint32_t rate, channels; } formats[] = {
        { 8000, 1 }, { 16000, 1 }, { 22050, 2 }, { 44100, 2 }, { 48000, 1 },
    };
    klog_i(TAG, "backend=%s, esp-idf 6.1.1", &duneos_hal_periph_idf_marker ? "idf" : "ll");
    size_t len = PROBE_FRAMES * 2u * sizeof(int16_t);
    int16_t *buf = malloc(len);
    if (!buf)
        return;
    for (unsigned i = 0; i < len / sizeof(*buf); i++)
        buf[i] = (int16_t)(i * 64u);

    size_t before = internal_free();
    duneos_hal_i2s_config_t cfg = config(formats[0].rate, formats[0].channels);
    int rc = duneos_hal_i2s_open(&cfg);
    klog_i(TAG, "open: %d, %d B of internal RAM held, again: %d", rc, (int)(before - internal_free()),
           duneos_hal_i2s_open(&cfg));
    if (rc != 0)
        goto out;
    registers("8000x1");
    unsigned right = 0;
    for (unsigned i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
        rc = duneos_hal_i2s_set_format(formats[i].rate, formats[i].channels);
        if (rc != 0) {
            klog_e(TAG, "format %u: %d", i, rc);
            continue;
        }
        right += rate_check("play", play, formats[i].rate, formats[i].channels, buf, len);
        if (formats[i].rate == PROBE_SHOWN_RATE)       /* the log keeps the boot's first lines only so long */
            registers("playing");
    }
    klog_i(TAG, "play: %u rates of %u right %s", right, (unsigned)(sizeof(formats) / sizeof(formats[0])),
           right == sizeof(formats) / sizeof(formats[0]) ? "ok" : "FAIL");
    rc = duneos_hal_i2s_set_format(8000, 1);
    size_t bytes = 1000;
    uint64_t t0 = duneos_hal_monotonic_us();
    int put = duneos_hal_i2s_write(buf, bytes);
    int drained = duneos_hal_i2s_drain();
    uint32_t us = (uint32_t)(duneos_hal_monotonic_us() - t0);
    uint32_t least = (uint32_t)(bytes / sizeof(int16_t) * MICROS_PER_SECOND / 8000u);
    klog_i(TAG, "drain: format %d, wrote %d, drained %d in %u us (the samples last %u) %s", rc, put, drained, (unsigned)us,
           (unsigned)least, put == (int)bytes && drained == 0 && us >= least ? "ok" : "FAIL");
    klog_i(TAG, "bad format: %d, stop: %d, stop again: %d, close: %d, close again: %d",
           duneos_hal_i2s_set_format(8000, 3), duneos_hal_i2s_stop(), duneos_hal_i2s_stop(), duneos_hal_i2s_close(),
           duneos_hal_i2s_close());

#ifdef DUNEOS_AUDIO_CODEC_ES8311
    cfg = config(16000, 1);
    rc = duneos_hal_i2s_open_capture(&cfg);
    if (rc == 0) {
        right = rate_check("record", duneos_hal_i2s_read, 16000, 1, buf, len);
        registers("recording");
        rc = duneos_hal_i2s_set_format(48000, 2);
        right += rate_check("record", duneos_hal_i2s_read, 48000, 2, buf, len);
        klog_i(TAG, "record: %u rates of 2 right %s", right, right == 2 ? "ok" : "FAIL");
    }
    klog_i(TAG, "record: %d, close: %d", rc, duneos_hal_i2s_close());
#endif

    size_t start = internal_free();
    for (int i = 0; i < PROBE_REOPENS && rc == 0; i++) {
        cfg = config(16000, 1u + (unsigned)(i & 1));
        rc = duneos_hal_i2s_open(&cfg);
        if (rc == 0 && duneos_hal_i2s_write(buf, len) < 0)
            rc = -EIO;
        (void)duneos_hal_i2s_close();
    }
    klog_i(TAG, "%d opens: %d, %d B of internal RAM not returned %s", PROBE_REOPENS, rc, (int)(start - internal_free()),
           rc == 0 && internal_free() == start ? "ok" : "look");
out:
    free(buf);
}

/* After the drivers: /dev/dsp opens nothing at boot, and the lines above stay in the log's ring. */
DUNEOS_DRIVER_REGISTER(9, i2s_probe_run);
