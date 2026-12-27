/*
 * The shipped ll_analog.c over a model of the analog side: who powers it, who shuts it, under which lock
 * and with which clock. fake_analog/ stands for ESP-IDF's headers. One program for each chip.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

#include "ll_analog.c"

osal_spinlock_t rtc_spinlock;
int g_gates, g_bus_clock;

static int     g_rtc, g_bus, g_errors, g_slept;
static uint8_t g_reg[256][8];
static bool    g_sar_bus, g_adc_bus, g_tsens_clock, g_tsens_on;
static int     g_adc_resets, g_tsens_resets, g_sar_moves;
static sar_ctrl_ll_power_t g_power = SAR_CTRL_LL_POWER_OFF;
static int     g_efuse_version, g_measured, g_cct;
static uint32_t g_code[2];
static uint64_t g_now_us;
static uint32_t g_waited_us;

void klog_write(char level, const char *tag, const char *fmt, ...) { (void)tag; (void)fmt; g_errors += level == 'E'; CHECK(!g_rtc && !g_bus); }
static void lock(osal_spinlock_t *l, int by)
{
    if (l == &rtc_spinlock) { CHECK(by < 0 || !g_bus); g_rtc += by; }
    else { CHECK(l == &s_bus); g_bus += by; }
    CHECK(g_rtc >= 0 && g_bus >= 0);
}
void osal_critical_enter(osal_spinlock_t *l)      { lock(l, 1); }
void osal_critical_exit(osal_spinlock_t *l)       { lock(l, -1); }
void osal_critical_enter_safe(osal_spinlock_t *l) { lock(l, 1); }
void osal_critical_exit_safe(osal_spinlock_t *l)  { lock(l, -1); }
void osal_delay_ms(uint32_t ms) { CHECK(ms > 0 && !g_rtc && !g_bus); if (++g_slept == 3) (void)__wrap_adc_lock_release(ADC_UNIT_2); }
uint64_t duneos_hal_monotonic_us(void) { return g_now_us; }
void esp_rom_delay_us(uint32_t us) { g_waited_us += us; g_now_us += us; }

static void on_the_bus(void) { CHECK(g_bus == 1 && g_bus_clock == 1); }
uint8_t _regi2c_impl_read(uint8_t b, uint8_t h, uint8_t r) { on_the_bus(); CHECK_INT(h, 1); return g_reg[b][r]; }
void _regi2c_impl_write(uint8_t b, uint8_t h, uint8_t r, uint8_t d) { on_the_bus(); CHECK_INT(h, 1); g_reg[b][r] = d; }
static uint8_t mask_of(uint8_t msb, uint8_t lsb) { return (uint8_t)(((2u << (msb - lsb)) - 1u) << lsb); }
uint8_t _regi2c_impl_read_mask(uint8_t b, uint8_t h, uint8_t r, uint8_t msb, uint8_t lsb)
{
    return (uint8_t)((_regi2c_impl_read(b, h, r) & mask_of(msb, lsb)) >> lsb);
}
void _regi2c_impl_write_mask(uint8_t b, uint8_t h, uint8_t r, uint8_t msb, uint8_t lsb, uint8_t d)
{
    uint8_t old = _regi2c_impl_read(b, h, r);
    _regi2c_impl_write(b, h, r, (uint8_t)((old & ~mask_of(msb, lsb)) | (d << lsb)));
}
void regi2c_ctrl_ll_i2c_sar_periph_enable(void)  { CHECK_INT(g_bus, 1); g_sar_bus = true; }
void regi2c_ctrl_ll_i2c_sar_periph_disable(void) { CHECK_INT(g_bus, 1); g_sar_bus = false; }
void sar_ctrl_ll_set_power_mode(sar_ctrl_ll_power_t m) { g_power = m; g_sar_moves++; }
void adc_ll_pwdet_set_cct(uint32_t cct) { CHECK_INT(g_rtc, 1); g_cct = (int)cct; }
void adc_ll_set_calibration_param(adc_unit_t u, uint32_t code) { g_code[u] = code; }
void fake_adc_bus_clock(bool on)  { CHECK_INT(g_gates, 1); g_adc_bus = on; }
void fake_adc_reset(void)         { CHECK(g_gates == 1 && g_adc_bus); g_adc_resets++; }
void fake_tsens_clock(bool on)    { CHECK_INT(g_gates, 1); g_tsens_clock = on; }
void fake_tsens_reset(void)       { CHECK(g_gates == 1 && g_tsens_clock); g_tsens_resets++; }
void temperature_sensor_ll_enable(bool on) { CHECK_INT(g_rtc, 1); g_tsens_on = on; }
void temperature_sensor_hal_init(void)
{
    CHECK(g_sar_bus && g_adc_bus && g_tsens_clock && g_tsens_on);
    __wrap_regi2c_ctrl_write_reg_mask(0x69, 1, 6, 3, 0, 0xF);
}
int16_t temperature_sensor_hal_get_degree(bool *changed)
{
    CHECK(g_rtc == 1 && g_tsens_on);
    if (changed) *changed = true;
    return -7;
}
int esp_efuse_rtc_calib_get_ver(void) { return g_efuse_version; }
uint32_t esp_efuse_rtc_calib_get_init_code(int v, uint32_t u, int a) { CHECK_INT(v, 1); return 2000 + 10 * u + (uint32_t)a; }
int esp_efuse_rtc_calib_get_chan_compens(int v, uint32_t u, uint32_t c, int a) { CHECK_INT(v, 1); return -(int)(100 * u + 10 * c) - a; }
uint32_t adc_hal_self_calibration(adc_unit_t u, adc_atten_t a, bool gnd)
{
    CHECK(gnd && g_rtc == 1 && g_power == SAR_CTRL_LL_POWER_ON && g_sar_bus && g_cct == ADC_LL_PWDET_CCT_DEFAULT);
    g_measured++;
    return 1500u + 10u * u + a;
}
static void nothing_held(void) { CHECK(!g_rtc && !g_bus && !g_gates && !g_bus_clock); }

static void test_the_bus(void)
{
    __wrap_regi2c_ctrl_write_reg(0x66, 1, 2, 0xA5);
    CHECK_INT(__wrap_regi2c_ctrl_read_reg(0x66, 1, 2), 0xA5);
    __wrap_regi2c_ctrl_write_reg_mask(0x66, 1, 2, 6, 4, 0x5);
    CHECK_INT(g_reg[0x66][2], 0xD5);
    CHECK_INT(__wrap_regi2c_ctrl_read_reg_mask(0x66, 1, 2, 6, 4), 0x5);
    CHECK_INT(__wrap_regi2c_ctrl_read_reg_mask(0x66, 1, 2, 7, 0), 0xD5);
    /* A caller that keeps the bus for several transfers brings its own clock. */
    __wrap_regi2c_enter_critical();
    CHECK(g_bus == 1 && g_bus_clock == 0);
    __wrap_regi2c_exit_critical();
    nothing_held();
}

#if CONFIG_IDF_TARGET_ESP32
#define POWER_START SAR_CTRL_LL_POWER_ON
#define HAS_BUS     false
#else
#define POWER_START SAR_CTRL_LL_POWER_FSM
#define HAS_BUS     true
#endif

static void test_the_power(void)
{
    __wrap_sar_periph_ctrl_init();
    CHECK(g_power == POWER_START);
    __wrap_sar_periph_ctrl_pwdet_power_acquire();
    CHECK(g_power == SAR_CTRL_LL_POWER_ON && g_sar_bus == HAS_BUS);
    int moves = g_sar_moves;
    __wrap_sar_periph_ctrl_adc_oneshot_power_acquire();     /* the ADC and the detector: one count */
    __wrap_sar_periph_ctrl_pwdet_power_release();
    CHECK(g_power == SAR_CTRL_LL_POWER_ON && g_sar_bus == HAS_BUS && g_sar_moves == moves);
    /* A sleep takes the power whoever has it, and gives it back to who had it. */
    __wrap_sar_periph_ctrl_power_disable();
    CHECK(g_power == SAR_CTRL_LL_POWER_OFF);
    __wrap_sar_periph_ctrl_power_enable();
    CHECK(g_power == SAR_CTRL_LL_POWER_ON);
    __wrap_sar_periph_ctrl_adc_oneshot_power_release();
    CHECK(g_power == SAR_CTRL_LL_POWER_FSM && !g_sar_bus);
    __wrap_sar_periph_ctrl_power_disable();
    __wrap_sar_periph_ctrl_power_enable();
    CHECK(g_power == POWER_START);
    /* Once too often: said, and the next user still gets the power. */
    int errors = g_errors;
    __wrap_sar_periph_ctrl_adc_oneshot_power_release();
    CHECK_INT(g_errors, errors + 1);
    __wrap_sar_periph_ctrl_adc_oneshot_power_acquire();
    CHECK(g_power == SAR_CTRL_LL_POWER_ON && g_sar_bus == HAS_BUS);
    __wrap_sar_periph_ctrl_adc_oneshot_power_release();
    CHECK(g_power == SAR_CTRL_LL_POWER_FSM && !g_sar_bus);
#if !CONFIG_IDF_TARGET_ESP32
    __wrap_regi2c_saradc_disable();
    CHECK_INT(g_errors, errors + 2);
    __wrap_regi2c_saradc_enable();
    CHECK(g_sar_bus);
    __wrap_regi2c_saradc_disable();
    CHECK(!g_sar_bus);
#endif
    nothing_held();
}

static atomic_int g_inside, g_most, g_turns;
static void *unit_user(void *arg)
{
    (void)arg;
    for (int i = 0; i < 20000; i++) {
        if (__wrap_adc_lock_try_acquire(ADC_UNIT_1) != ESP_OK) continue;
        if (atomic_fetch_add(&g_inside, 1)) atomic_store(&g_most, 2);
        atomic_fetch_add(&g_turns, 1);
        atomic_fetch_sub(&g_inside, 1);
        (void)__wrap_adc_lock_release(ADC_UNIT_1);
    }
    return NULL;
}

static void test_the_units(void)
{
    CHECK_INT(__wrap_adc_lock_release(ADC_UNIT_1), ESP_ERR_INVALID_STATE);
    CHECK_INT(__wrap_adc_lock_try_acquire(ADC_UNIT_1), ESP_OK);
    CHECK_INT(__wrap_adc_lock_try_acquire(ADC_UNIT_1), ESP_ERR_TIMEOUT);
    CHECK_INT(__wrap_adc_lock_try_acquire(ADC_UNIT_2), ESP_OK);     /* the other one is free */
    CHECK_INT(__wrap_adc_lock_release(ADC_UNIT_1), ESP_OK);
    CHECK_INT(__wrap_adc_lock_try_acquire(ADC_UNIT_1), ESP_OK);
    CHECK_INT(__wrap_adc_lock_release(ADC_UNIT_1), ESP_OK);
#if SOC_WIFI_SUPPORTED
    CHECK_INT(adc2_wifi_acquire(), ESP_OK);                         /* a reader has ADC2 */
#if CONFIG_IDF_TARGET_ESP32
    CHECK_INT(g_slept, 3);                                          /* the radio waited for it */
    CHECK_INT(__wrap_adc_lock_try_acquire(ADC_UNIT_2), ESP_ERR_TIMEOUT);
    CHECK_INT(adc2_wifi_release(), ESP_OK);
    CHECK_INT(__wrap_adc_lock_try_acquire(ADC_UNIT_2), ESP_OK);
#else
    CHECK_INT(g_slept, 0);
    CHECK_INT(adc2_wifi_release(), ESP_OK);
    CHECK_INT(__wrap_adc_lock_try_acquire(ADC_UNIT_2), ESP_ERR_TIMEOUT);
#endif
#endif
    CHECK_INT(__wrap_adc_lock_release(ADC_UNIT_2), ESP_OK);
    pthread_t th[2];
    for (int i = 0; i < 2; i++) pthread_create(&th[i], NULL, unit_user, NULL);
    for (int i = 0; i < 2; i++) pthread_join(th[i], NULL);
    CHECK(atomic_load(&g_most) == 0 && atomic_load(&g_turns) > 0);
}

#if !CONFIG_IDF_TARGET_ESP32
static void test_the_digital_half(void)
{
    __wrap_adc_apb_periph_claim();
    __wrap_adc_apb_periph_claim();
    CHECK(g_adc_bus && g_adc_resets == 1);
    __wrap_adc_apb_periph_free();
    CHECK(g_adc_bus);
    __wrap_adc_apb_periph_free();
    __wrap_adc_apb_periph_free();
    CHECK(!g_adc_bus);
    __wrap_adc_apb_periph_claim();
    CHECK(g_adc_bus);
    __wrap_adc_apb_periph_free();
    nothing_held();
}

static void test_the_offset_codes(void)
{
    g_efuse_version = 1;
    __wrap_adc_calc_hw_calibration_code(ADC_UNIT_1, ADC_ATTEN_DB_6);
    __wrap_adc_set_hw_calibration_code(ADC_UNIT_1, ADC_ATTEN_DB_6);
    CHECK_INT(g_code[0], 2002);
    CHECK_INT(g_measured, 0);
    g_efuse_version = 0;                                            /* a chip nobody calibrated */
    __wrap_adc_calc_hw_calibration_code(ADC_UNIT_1, ADC_ATTEN_DB_6);
    __wrap_adc_calc_hw_calibration_code(ADC_UNIT_2, ADC_ATTEN_DB_12);
    __wrap_adc_calc_hw_calibration_code(ADC_UNIT_2, ADC_ATTEN_DB_12);
    CHECK_INT(g_measured, 1);
    __wrap_adc_set_hw_calibration_code(ADC_UNIT_2, ADC_ATTEN_DB_12);
    __wrap_adc_set_hw_calibration_code(ADC_UNIT_1, ADC_ATTEN_DB_6);
    CHECK(g_code[1] == 1513 && g_code[0] == 2002);
    CHECK(g_power == SAR_CTRL_LL_POWER_FSM && !g_sar_bus);
#if SOC_ADC_CALIB_CHAN_COMPENS_SUPPORTED
    __wrap_adc_load_hw_calibration_chan_compens(ADC_UNIT_1, 3, ADC_ATTEN_DB_12);
    CHECK_INT(__wrap_adc_get_hw_calibration_chan_compens(ADC_UNIT_1, 3, ADC_ATTEN_DB_12), 0);
    g_efuse_version = 1;
    __wrap_adc_load_hw_calibration_chan_compens(ADC_UNIT_1, 3, ADC_ATTEN_DB_12);
    __wrap_adc_load_hw_calibration_chan_compens(ADC_UNIT_2, 3, ADC_ATTEN_DB_12);
    CHECK_INT(__wrap_adc_get_hw_calibration_chan_compens(ADC_UNIT_1, 3, ADC_ATTEN_DB_12), -33);
    CHECK_INT(__wrap_adc_get_hw_calibration_chan_compens(ADC_UNIT_2, 3, ADC_ATTEN_DB_12), -133);
#endif
    nothing_held();
}
#endif

#if CONFIG_IDF_TARGET_ESP32S3
static void test_the_temperature(void)
{
    bool changed = false;
    g_now_us = 5000;
    __wrap_temperature_sensor_power_acquire();
    __wrap_temperature_sensor_power_acquire();
    CHECK(g_tsens_on && g_tsens_resets == 1 && g_reg[0x69][6] == 0xF);
    g_now_us += 50;
    CHECK_INT(__wrap_temp_sensor_get_raw_value(&changed), -7);
    CHECK(changed && g_waited_us == 150);
    CHECK_INT(__wrap_temp_sensor_get_raw_value(NULL), -7);
    CHECK_INT(g_waited_us, 150);                                    /* it has settled */
    __wrap_temperature_sensor_power_release();
    CHECK(g_tsens_on && g_sar_bus);
    __wrap_temperature_sensor_power_release();
    CHECK(!g_tsens_on && !g_tsens_clock && !g_sar_bus && !g_adc_bus);
    int errors = g_errors;
    __wrap_temperature_sensor_power_release();
    CHECK(g_errors == errors + 1 && !g_sar_bus);
    __wrap_temperature_sensor_power_acquire();
    CHECK(g_tsens_on && g_sar_bus && g_adc_bus);
    __wrap_temperature_sensor_power_release();
    nothing_held();
}
#endif

int main(void)
{
    test_the_bus();
    test_the_power();
    test_the_units();
#if !CONFIG_IDF_TARGET_ESP32
    test_the_digital_half();
    test_the_offset_codes();
#endif
#if CONFIG_IDF_TARGET_ESP32S3
    test_the_temperature();
#endif
    return t_report("test_hal_ll_analog");
}
