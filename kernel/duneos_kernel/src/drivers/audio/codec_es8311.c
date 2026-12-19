#include "codec_es8311.h"

#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "board_config.h"
#include "sdkconfig.h"
#include "../i2c_bus.h"

#include <errno.h>
#include <stddef.h>

static const char *TAG = "duneos/es8311";

static bool s_present;

static int reg_write(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    const struct i2c_msg m = { .addr = DUNEOS_AUDIO_CODEC_ADDR, .flags = 0,
                               .len = 2, .buf = buf };
    return i2c_transfer(&m, 1) == 1 ? 0 : -EIO;
}

static int reg_read(uint8_t reg, uint8_t *val)
{
    struct i2c_msg m[2] = {
        { .addr = DUNEOS_AUDIO_CODEC_ADDR, .flags = 0,        .len = 1, .buf = &reg },
        { .addr = DUNEOS_AUDIO_CODEC_ADDR, .flags = I2C_M_RD, .len = 1, .buf = val },
    };
    return i2c_transfer(m, 2) == 2 ? 0 : -EIO;
}

int codec_es8311_probe(void)
{
    uint8_t id1 = 0, id2 = 0, ver = 0;
    if (reg_read(ES8311_REG_ID1, &id1) < 0 || reg_read(ES8311_REG_ID2, &id2) < 0 ||
        reg_read(ES8311_REG_VER, &ver) < 0) {
        klog_e(TAG, "es8311 on i2c-%d 0x%02x: no answer", DUNEOS_AUDIO_CODEC_I2C_ID,
               DUNEOS_AUDIO_CODEC_ADDR);
        return -ENODEV;
    }
    if (!es8311_id_ok(id1, id2)) {
        klog_e(TAG, "es8311 on i2c-%d 0x%02x: wrong id %02x %02x", DUNEOS_AUDIO_CODEC_I2C_ID,
               DUNEOS_AUDIO_CODEC_ADDR, id1, id2);
        return -ENODEV;
    }
    klog_i(TAG, "es8311 on i2c-%d 0x%02x: id %02x %02x, rev %02x", DUNEOS_AUDIO_CODEC_I2C_ID,
           DUNEOS_AUDIO_CODEC_ADDR, id1, id2, ver);
    s_present = true;
    return 0;
}

bool codec_es8311_present(void)
{
    return s_present;
}

static int run(const es8311_write_t *seq, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int rc = reg_write(seq[i].reg, seq[i].val);
        if (rc < 0) {
            klog_e(TAG, "write of reg 0x%02x failed", seq[i].reg);
            return rc;
        }
    }
    return 0;
}

/* The value in force for each register is the last one the list wrote. */
static int verify(const es8311_write_t *seq, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        bool later = false;
        for (size_t j = i + 1; j < n; j++) {
            if (seq[j].reg == seq[i].reg) { later = true; break; }
        }
        if (later) continue;
        uint8_t got = 0;
        if (reg_read(seq[i].reg, &got) < 0) {
            klog_e(TAG, "read of reg 0x%02x failed", seq[i].reg);
            return -EIO;
        }
        uint8_t mask = es8311_readback_mask(seq[i].reg);
        if ((got & mask) != (seq[i].val & mask)) {
            klog_e(TAG, "reg 0x%02x reads %02x, wrote %02x", seq[i].reg, got, seq[i].val);
            return -EIO;
        }
    }
    return 0;
}

int codec_es8311_open(es8311_dir_t dir, uint32_t rate)
{
    if (!s_present) return -ENODEV;
    es8311_write_t seq[ES8311_SEQ_MAX];
    size_t n = es8311_open_seq(dir, rate, seq, ES8311_SEQ_MAX);
    int rc = run(seq, n);
    if (rc == 0) rc = verify(seq, n);
    if (rc < 0) {
        codec_es8311_close();
        return -EIO;
    }
    return 0;
}

int codec_es8311_set_rate(uint32_t rate)
{
    if (!s_present) return -ENODEV;
    es8311_write_t seq[ES8311_SEQ_MAX];
    size_t n = es8311_rate_seq(rate, seq, ES8311_SEQ_MAX);
    int rc = run(seq, n);
    if (rc == 0) rc = verify(seq, n);
    return rc < 0 ? -EIO : 0;
}

void codec_es8311_close(void)
{
    es8311_write_t seq[ES8311_SEQ_MAX];
    size_t n = es8311_poweroff_seq(seq, ES8311_SEQ_MAX);
    for (size_t i = 0; i < n; i++) {
        if (reg_write(seq[i].reg, seq[i].val) < 0) {
            klog_w(TAG, "power-down write of reg 0x%02x failed", seq[i].reg);
            return;
        }
    }
}

void codec_pa_init(void)
{
#ifdef DUNEOS_AUDIO_PA_PIN
    duneos_hal_gpio_set_dir(DUNEOS_AUDIO_PA_PIN, DUNEOS_GPIO_DIR_OUTPUT);
    duneos_hal_gpio_set_level(DUNEOS_AUDIO_PA_PIN, DUNEOS_AUDIO_PA_ACTIVE_HIGH ? 0 : 1);
#endif
}

void codec_pa_set(bool high)
{
#ifdef DUNEOS_AUDIO_PA_PIN
    const int level = (high ? 1 : 0) ^ (DUNEOS_AUDIO_PA_ACTIVE_HIGH ? 0 : 1);
#if CONFIG_DUNEOS_AUDIO_PA_HOLD_OFF
    klog_i(TAG, "pa: would %s (GPIO%d)", high ? "raise" : "drop", DUNEOS_AUDIO_PA_PIN);
    (void)level;
#else
    klog_d(TAG, "pa: %s (GPIO%d)", high ? "raise" : "drop", DUNEOS_AUDIO_PA_PIN);
    duneos_hal_gpio_set_level(DUNEOS_AUDIO_PA_PIN, level);
#endif
#else
    (void)high;
#endif
}
