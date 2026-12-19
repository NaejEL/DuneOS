#pragma once

/*
 * ES8311 codec register sequences (Guition JC4880P443C, behind /dev/dsp).
 *
 * Pure C, no ESP-IDF and no bus: the kernel driver writes the lists below over
 * i2c_transfer(), tests/host/test_es8311_seq.c holds them to their source.
 *
 * Source: Espressif esp_codec_dev 1.5.10, device/es8311/es8311.c (Apache-2.0,
 * SPDX 2023 Espressif Systems), the open, set_fs, start and suspend paths for
 * slave mode, MCLK from the MCLK pin, 16-bit I2S, analog mic. Only the rows for
 * MCLK = 256 x rate are used: the I2S peripheral produces that MCLK for every
 * rate, and those rows share every divider but the DAC oversampling.
 */

#include <stddef.h>
#include <stdint.h>

#define ES8311_REG_ID1   0xFD
#define ES8311_REG_ID2   0xFE
#define ES8311_REG_VER   0xFF
#define ES8311_ID1       0x83
#define ES8311_ID2       0x11
#define ES8311_REG_COUNT 0x46

/* Longest list any of the functions below produces. */
#define ES8311_SEQ_MAX   64

#define ES8311_DAC_VOL_DEFAULT   0xA8   /* -11.5 dB: 0xBF is 0 dB, 0.5 dB a step */
#define ES8311_ADC_VOL_DEFAULT   0xBF   /* 0 dB */
#define ES8311_PGA_DEFAULT       0x1A   /* analog mic input, 30 dB PGA */
#define ES8311_ADC_SCALE_DEFAULT 0x24   /* 24 dB digital scale */

typedef struct {
    uint8_t reg;
    uint8_t val;
} es8311_write_t;

typedef enum {
    ES8311_PLAYBACK = 0,
    ES8311_CAPTURE  = 1,
} es8311_dir_t;

/* 1 when 0xFD and 0xFE read the ES8311's identity, else 0. */
int es8311_id_ok(uint8_t id1, uint8_t id2);

/* Everything an open() writes: reset and clocking, 16-bit I2S on both serial
 * ports, the divider set for `rate`, then the path for `dir` powered up. A
 * playback list ends with the DAC unmuted. Returns the entry count. */
size_t es8311_open_seq(es8311_dir_t dir, uint32_t rate, es8311_write_t *out, size_t max);

/* Only the dividers for a new `rate`, for a running codec. */
size_t es8311_rate_seq(uint32_t rate, es8311_write_t *out, size_t max);

/* Mute, then power everything down. */
size_t es8311_poweroff_seq(es8311_write_t *out, size_t max);

/* The bits of `reg` a readback is compared on. */
uint8_t es8311_readback_mask(uint8_t reg);
