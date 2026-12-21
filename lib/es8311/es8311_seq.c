#include "duneos/es8311.h"

#define R_RESET   0x00
#define R_CLK1    0x01
#define R_CLK2    0x02
#define R_CLK3    0x03
#define R_CLK4    0x04
#define R_CLK5    0x05
#define R_CLK6    0x06
#define R_CLK7    0x07
#define R_CLK8    0x08
#define R_SDPIN   0x09
#define R_SDPOUT  0x0A
#define R_SYS0D   0x0D
#define R_SYS0E   0x0E
#define R_SYS12   0x12
#define R_SYS14   0x14
#define R_ADC15   0x15
#define R_ADC16   0x16
#define R_ADC17   0x17
#define R_DAC31   0x31
#define R_DAC32   0x32
#define R_DAC37   0x37
#define R_GPIO44  0x44
#define R_GP45    0x45

#define DAC_MUTED 0x60

typedef struct {
    es8311_write_t *out;
    size_t          max;
    size_t          n;
} list_t;

static void put(list_t *l, uint8_t reg, uint8_t val)
{
    if (l->n < l->max) {
        l->out[l->n].reg = reg;
        l->out[l->n].val = val;
        l->n++;
    }
}

/* The rows {256 x rate, rate, ...} of esp_codec_dev's coeff_div: pre_div 1,
 * multiplier x1, ADC and DAC divider 1, single speed, LRCK divider 256 and
 * ADC OSR 0x10 for every rate. The DAC OSR is 0x20 up to 16 kHz and 0x10
 * above, which is the whole difference between the seven rates of the table. */
static uint8_t dac_osr(uint32_t rate)
{
    return rate <= 16000u ? 0x20 : 0x10;
}

static void clocks(list_t *l, uint32_t rate)
{
    put(l, R_CLK2, 0x00);
    put(l, R_CLK5, 0x00);
    put(l, R_CLK3, 0x10);
    put(l, R_CLK4, dac_osr(rate));
    put(l, R_CLK7, 0x00);
    put(l, R_CLK8, 0xFF);
    put(l, R_CLK6, 0x03);
}

int es8311_id_ok(uint8_t id1, uint8_t id2)
{
    return id1 == ES8311_ID1 && id2 == ES8311_ID2;
}

size_t es8311_open_seq(es8311_dir_t dir, uint32_t rate, es8311_write_t *out, size_t max)
{
    list_t l = { out, max, 0 };

    put(&l, R_SYS0D, 0xFA);
    put(&l, R_GPIO44, 0x08);
    put(&l, R_GPIO44, 0x08);
    put(&l, R_CLK1, 0x30);
    put(&l, R_CLK2, 0x00);
    put(&l, R_CLK3, 0x10);
    put(&l, R_ADC16, ES8311_ADC_SCALE_DEFAULT);
    put(&l, R_CLK4, 0x10);
    put(&l, R_CLK5, 0x00);
    put(&l, 0x0B, 0x00);
    put(&l, 0x0C, 0x00);
    put(&l, 0x10, 0x1F);
    put(&l, 0x11, 0x7F);
    put(&l, R_RESET, 0x80);          /* power on, slave mode (bit 6 clear) */
    put(&l, R_CLK1, 0x3F);           /* internal MCLK from the MCLK pin */
    put(&l, 0x13, 0x10);
    put(&l, 0x1B, 0x0A);
    put(&l, 0x1C, 0x6A);
    put(&l, R_GPIO44, 0x58);
    put(&l, R_SDPIN, 0x0C);          /* 16-bit I2S, serial-in port */
    put(&l, R_SDPOUT, 0x0C);         /* 16-bit I2S, serial-out port */
    clocks(&l, rate);

    put(&l, R_ADC17, ES8311_ADC_VOL_DEFAULT);
    put(&l, R_SYS0E, 0x02);
    put(&l, R_SYS12, dir == ES8311_PLAYBACK ? 0x00 : 0x02);
    put(&l, R_SYS14, ES8311_PGA_DEFAULT);
    put(&l, R_SYS0D, 0x01);
    put(&l, R_ADC15, 0x40);
    put(&l, R_DAC37, 0x08);
    put(&l, R_GP45, 0x00);
    if (dir == ES8311_PLAYBACK) {
        put(&l, R_DAC32, ES8311_DAC_VOL_DEFAULT);
        put(&l, R_DAC31, 0x00);
    } else {
        put(&l, R_DAC32, 0x00);
        put(&l, R_DAC31, DAC_MUTED);
    }
    return l.n;
}

size_t es8311_rate_seq(uint32_t rate, es8311_write_t *out, size_t max)
{
    list_t l = { out, max, 0 };
    clocks(&l, rate);
    return l.n;
}

size_t es8311_poweroff_seq(es8311_write_t *out, size_t max)
{
    list_t l = { out, max, 0 };
    put(&l, R_DAC31, DAC_MUTED);
    put(&l, R_DAC32, 0x00);
    put(&l, R_ADC17, 0x00);
    put(&l, R_SYS0E, 0xFF);
    put(&l, R_SYS12, 0x02);
    put(&l, R_SYS14, 0x00);
    put(&l, R_SYS0D, 0xFA);
    put(&l, R_ADC15, 0x00);
    put(&l, R_CLK2, 0x10);
    put(&l, R_RESET, 0x00);
    put(&l, R_RESET, 0x1F);
    put(&l, R_CLK1, 0x30);
    put(&l, R_CLK1, 0x00);
    put(&l, R_GP45, 0x00);
    put(&l, R_SYS0D, 0xFC);
    put(&l, R_CLK2, 0x00);
    return l.n;
}

uint8_t es8311_readback_mask(uint8_t reg)
{
    (void)reg;
    return 0xFF;
}
