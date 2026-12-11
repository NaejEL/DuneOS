#pragma once

/*
 * DuneOS Hardware Interface — I2S playback (ADR 049).
 *
 * Pure-C API: no esp_err_t, no SDK types. One TX channel at a time, master
 * role, Philips framing, 16-bit samples. Mono data reaches both slots. The
 * ESP-IDF implementation lives in arch/<arch>/hal/hal_i2s.c.
 *
 * Every call returns 0 (or a count) on success and -errno on failure (ADR 001).
 */

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int      bclk_pin;
    int      ws_pin;
    int      dout_pin;
    uint32_t rate_hz;
    uint32_t channels;        /* 1 or 2 */
    uint32_t dma_desc_num;
    uint32_t dma_frame_num;
    uint32_t budget_bytes;    /* internal DRAM the open may take, at most */
} duneos_hal_i2s_config_t;

/* Allocate the channel and its DMA ring. -ENOMEM before anything is taken
 * when internal DRAM is below cfg->budget_bytes; -EBUSY when already open. */
int duneos_hal_i2s_open(const duneos_hal_i2s_config_t *cfg);

/* Change rate and slot count. Stops the stream first; the next write
 * restarts it. On any failure the previous format is re-applied and left in
 * force; -ENOMEM when the larger ring a new slot count needs does not fit.
 * When that rollback fails too, every later call but stop and close returns
 * -EIO. */
int duneos_hal_i2s_set_format(uint32_t rate_hz, uint32_t channels);

/* Queue up to len bytes, blocking until DMA buffers free up. Returns the
 * bytes queued; never more than duneos_hal_i2s_ring_bytes(). */
int duneos_hal_i2s_write(const void *buf, size_t len);

/* Block until everything queued has been clocked out. */
int duneos_hal_i2s_drain(void);

/* Stop now; what is queued is not played. */
int duneos_hal_i2s_stop(void);

/* Release the channel and its DMA ring. On failure the channel is kept and
 * -errno returned. */
int duneos_hal_i2s_close(void);

/* Bytes the DMA ring holds at the current format, 0 when closed or unusable. */
size_t duneos_hal_i2s_ring_bytes(void);
