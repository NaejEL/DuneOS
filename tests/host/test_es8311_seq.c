/*
 * PORT-P4-09 — the ES8311 register sequences, from the SHIPPED lib/es8311.
 *
 * The reference rows are Espressif esp_codec_dev 1.5.10, device/es8311/es8311.c
 * (Apache-2.0), the `coeff_div` rows with MCLK = 256 x rate, and the register
 * packing of its es8311_config_sample(). The driver sends MCLK = 256 x rate.
 */

#include "duneos/es8311.h"
#include "tassert.h"

#include <stddef.h>
#include <stdint.h>

struct coeff {
    uint32_t mclk, rate;
    uint8_t  pre_div, pre_multi, adc_div, dac_div, fs_mode, lrck_h, lrck_l, bclk_div,
             adc_osr, dac_osr;
};

static const struct coeff ref[] = {
    {2048000,  8000,  0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x20},
    {2822400,  11025, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x20},
    {4096000,  16000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x20},
    {5644800,  22050, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
    {8192000,  32000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
    {11289600, 44100, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
    {12288000, 48000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
};

static int find(const es8311_write_t *seq, size_t n, uint8_t reg, uint8_t *val)
{
    int found = 0;
    for (size_t i = 0; i < n; i++) {
        if (seq[i].reg == reg) { *val = seq[i].val; found = 1; }
    }
    return found;
}

static uint8_t last(const es8311_write_t *seq, size_t n, uint8_t reg)
{
    uint8_t v = 0xEE;
    CHECK(find(seq, n, reg, &v));
    return v;
}

static uint8_t multi_code(uint8_t m)
{
    return m == 1 ? 0 : m == 2 ? 1 : m == 4 ? 2 : 3;
}

static void check_clock_regs(const es8311_write_t *s, size_t n, const struct coeff *c)
{
    CHECK_INT(last(s, n, 0x02), ((c->pre_div - 1) << 5) | (multi_code(c->pre_multi) << 3));
    CHECK_INT(last(s, n, 0x05), ((c->adc_div - 1) << 4) | (c->dac_div - 1));
    CHECK_INT(last(s, n, 0x03), (c->fs_mode << 6) | c->adc_osr);
    CHECK_INT(last(s, n, 0x04), c->dac_osr);
    CHECK_INT(last(s, n, 0x07), c->lrck_h);
    CHECK_INT(last(s, n, 0x08), c->lrck_l);
    CHECK_INT(last(s, n, 0x06), c->bclk_div - 1);
}

static void test_chip_id(void)
{
    CHECK(es8311_id_ok(0x83, 0x11));
    CHECK(!es8311_id_ok(0x83, 0x00));
    CHECK(!es8311_id_ok(0x00, 0x11));
    CHECK(!es8311_id_ok(0xFF, 0xFF));
    CHECK(!es8311_id_ok(0x11, 0x83));
}

static void test_each_rate_matches_the_reference(void)
{
    for (size_t i = 0; i < sizeof(ref) / sizeof(ref[0]); i++) {
        CHECK_INT(ref[i].mclk, 256u * ref[i].rate);
        es8311_write_t p[ES8311_SEQ_MAX], c[ES8311_SEQ_MAX], r[ES8311_SEQ_MAX];
        size_t np = es8311_open_seq(ES8311_PLAYBACK, ref[i].rate, p, ES8311_SEQ_MAX);
        size_t nc = es8311_open_seq(ES8311_CAPTURE, ref[i].rate, c, ES8311_SEQ_MAX);
        size_t nr = es8311_rate_seq(ref[i].rate, r, ES8311_SEQ_MAX);
        CHECK(np > 0 && np < ES8311_SEQ_MAX);
        CHECK(nc > 0 && nc < ES8311_SEQ_MAX);
        check_clock_regs(p, np, &ref[i]);
        check_clock_regs(c, nc, &ref[i]);
        check_clock_regs(r, nr, &ref[i]);
        CHECK_INT(nr, 7);
    }
}

/* Q4 (a): the dividers do not depend on the rate except the DAC oversampling,
 * so a rate outside the table gets the row of the class it falls in. */
static void test_a_rate_outside_the_table(void)
{
    static const struct { uint32_t rate; uint8_t osr; } odd[] = {
        {12345, 0x20}, {8000, 0x20}, {16000, 0x20}, {16001, 0x10}, {24000, 0x10},
        {22050, 0x10}, {44099, 0x10}, {47999, 0x10},
    };
    for (size_t i = 0; i < sizeof(odd) / sizeof(odd[0]); i++) {
        es8311_write_t s[ES8311_SEQ_MAX];
        size_t n = es8311_rate_seq(odd[i].rate, s, ES8311_SEQ_MAX);
        CHECK_INT(last(s, n, 0x04), odd[i].osr);
        CHECK_INT(last(s, n, 0x02), 0x00);
        CHECK_INT(last(s, n, 0x05), 0x00);
        CHECK_INT(last(s, n, 0x08), 0xFF);
    }
}

static void test_framing_and_mode(void)
{
    for (int dir = ES8311_PLAYBACK; dir <= ES8311_CAPTURE; dir++) {
        es8311_write_t s[ES8311_SEQ_MAX];
        size_t n = es8311_open_seq((es8311_dir_t)dir, 16000, s, ES8311_SEQ_MAX);
        /* reg 0x00: powered on, bit 6 clear = slave */
        CHECK_INT(last(s, n, 0x00), 0x80);
        CHECK_INT(last(s, n, 0x00) & 0x40, 0);
        /* reg 0x01: internal MCLK from the MCLK pin (bit 7 clear), clocks on */
        CHECK_INT(last(s, n, 0x01), 0x3F);
        CHECK_INT(last(s, n, 0x01) & 0x80, 0);
        /* 16-bit I2S on the serial-in (0x09) and serial-out (0x0A) ports:
         * bits 1:0 = 0 (I2S), bits 4:2 = 3 (16 bit), bit 6 clear (not tri-stated) */
        CHECK_INT(last(s, n, 0x09), 0x0C);
        CHECK_INT(last(s, n, 0x0A), 0x0C);
    }
}

static void test_paths(void)
{
    es8311_write_t p[ES8311_SEQ_MAX], c[ES8311_SEQ_MAX];
    size_t np = es8311_open_seq(ES8311_PLAYBACK, 16000, p, ES8311_SEQ_MAX);
    size_t nc = es8311_open_seq(ES8311_CAPTURE, 16000, c, ES8311_SEQ_MAX);

    /* DAC powered (reg 0x12 bit 1 clear), unmuted, volume set, last in the list */
    CHECK_INT(last(p, np, 0x12) & 0x02, 0);
    CHECK_INT(last(p, np, 0x31) & 0x60, 0);
    CHECK_INT(last(p, np, 0x32), ES8311_DAC_VOL_DEFAULT);
    CHECK_INT(p[np - 1].reg, 0x31);
    CHECK(ES8311_DAC_VOL_DEFAULT < 0xBF);   /* below 0 dB */

    /* ADC and PGA powered on both, analog mic selected, gain set */
    CHECK_INT(last(p, np, 0x0E), 0x02);
    CHECK_INT(last(c, nc, 0x0E), 0x02);
    CHECK_INT(last(c, nc, 0x14), ES8311_PGA_DEFAULT);
    CHECK_INT(last(c, nc, 0x14) & 0x40, 0);          /* not the digital mic */
    CHECK_INT(last(c, nc, 0x16), ES8311_ADC_SCALE_DEFAULT);
    CHECK_INT(last(c, nc, 0x17), ES8311_ADC_VOL_DEFAULT);
    CHECK_INT(last(c, nc, 0x0D), 0x01);              /* analog circuitry on */

    /* a capture list leaves the DAC down and muted */
    CHECK_INT(last(c, nc, 0x12) & 0x02, 0x02);
    CHECK_INT(last(c, nc, 0x31) & 0x60, 0x60);
    CHECK_INT(last(c, nc, 0x32), 0x00);
}

static void test_poweroff(void)
{
    es8311_write_t s[ES8311_SEQ_MAX];
    size_t n = es8311_poweroff_seq(s, ES8311_SEQ_MAX);
    CHECK(n > 0 && n < ES8311_SEQ_MAX);
    CHECK_INT(s[0].reg, 0x31);                       /* mute before anything else */
    CHECK_INT(s[0].val & 0x60, 0x60);
    CHECK_INT(last(s, n, 0x0E), 0xFF);
    CHECK_INT(last(s, n, 0x12), 0x02);
    CHECK_INT(last(s, n, 0x0D), 0xFC);
    CHECK_INT(last(s, n, 0x01), 0x00);
}

static void test_lists_stop_at_max(void)
{
    es8311_write_t s[4];
    CHECK_INT(es8311_open_seq(ES8311_PLAYBACK, 8000, s, 4), 4);
    CHECK_INT(es8311_rate_seq(8000, s, 3), 3);
    CHECK_INT(es8311_poweroff_seq(s, 0), 0);
    es8311_write_t big[ES8311_SEQ_MAX];
    CHECK(es8311_open_seq(ES8311_PLAYBACK, 8000, big, ES8311_SEQ_MAX) < ES8311_SEQ_MAX);
}

int main(void)
{
    test_chip_id();
    test_each_rate_matches_the_reference();
    test_a_rate_outside_the_table();
    test_framing_and_mode();
    test_paths();
    test_poweroff();
    test_lists_stop_at_max();
    return t_report("test_es8311_seq");
}
