/*
 * ll_analog.c — the one owner of what the analog side shares (ADR 085): the bus to the analog registers
 * (regi2c), the power of the SAR converter, the ADC units with their offset codes, the temperature sensor.
 * The link sends here ESP-IDF's names for them (ll_names.cmake): the clock tree, the sleep, the PHY, and
 * hal_adc.c by ll_idf.h. A name this file does not answer on a chip has no caller there: link error.
 *
 * Locks, in the order they are taken: rtc_spinlock, then the bus. The first ones to use the bus and the SAR
 * power are the clock set-up of the boot, before the scheduler runs.
 */
#include <stdbool.h>
#include <stdint.h>

#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_private/regi2c_ctrl.h"
#include "esp_rom_sys.h"
#include "hal/adc_ll.h"
#include "hal/adc_types.h"
#include "hal/regi2c_ctrl_ll.h"
#include "hal/regi2c_impl.h"
#include "hal/sar_ctrl_ll.h"
#include "ll_idf.h"
#include "sdkconfig.h"
#include "soc/soc_caps.h"

static const char *TAG = "duneos/analog";

/* ----- the bus: in internal RAM, the clocks move with the flash off ----- */

static osal_spinlock_t s_bus = OSAL_SPINLOCK_INIT;

void IRAM_ATTR __wrap_regi2c_enter_critical(void)
{
    osal_critical_enter_safe(&s_bus);
}

void IRAM_ATTR __wrap_regi2c_exit_critical(void)
{
    osal_critical_exit_safe(&s_bus);
}

/* The bus's own clock has a gate on the ESP32-P4 only: a caller of the two above opens it itself. */
static __attribute__((noinline)) void IRAM_ATTR bus_take(void)
{
    ANALOG_CLOCK_ENABLE();
    __wrap_regi2c_enter_critical();
}

static __attribute__((noinline)) void IRAM_ATTR bus_give(void)
{
    __wrap_regi2c_exit_critical();
    ANALOG_CLOCK_DISABLE();
}

uint8_t IRAM_ATTR __wrap_regi2c_ctrl_read_reg(uint8_t block, uint8_t host, uint8_t reg)
{
    bus_take();
    uint8_t value = _regi2c_impl_read(block, host, reg);
    bus_give();
    return value;
}

uint8_t IRAM_ATTR __wrap_regi2c_ctrl_read_reg_mask(uint8_t block, uint8_t host, uint8_t reg, uint8_t msb, uint8_t lsb)
{
    bus_take();
    uint8_t value = _regi2c_impl_read_mask(block, host, reg, msb, lsb);
    bus_give();
    return value;
}

void IRAM_ATTR __wrap_regi2c_ctrl_write_reg(uint8_t block, uint8_t host, uint8_t reg, uint8_t data)
{
    bus_take();
    _regi2c_impl_write(block, host, reg, data);
    bus_give();
}

void IRAM_ATTR __wrap_regi2c_ctrl_write_reg_mask(uint8_t block, uint8_t host, uint8_t reg, uint8_t msb, uint8_t lsb,
                                                 uint8_t data)
{
    bus_take();
    _regi2c_impl_write_mask(block, host, reg, msb, lsb, data);
    bus_give();
}

/* ----- the SAR converter's power ----- */

/* One count for the ADC and the PHY's power detector. */
static uint8_t s_sar_users;

/* Before the first user and after a sleep. Once used, the hardware's state machine has it on every chip. */
#if CONFIG_IDF_TARGET_ESP32
#define SAR_POWER_START SAR_CTRL_LL_POWER_ON
#else
#define SAR_POWER_START SAR_CTRL_LL_POWER_FSM
#endif

void __wrap_sar_periph_ctrl_init(void)
{
    sar_ctrl_ll_set_power_mode(SAR_POWER_START);
}

/* Around a sleep. */
void __wrap_sar_periph_ctrl_power_disable(void)
{
    osal_critical_enter_safe(&rtc_spinlock);
    sar_ctrl_ll_set_power_mode(SAR_CTRL_LL_POWER_OFF);
    osal_critical_exit_safe(&rtc_spinlock);
}

void __wrap_sar_periph_ctrl_power_enable(void)
{
    osal_critical_enter_safe(&rtc_spinlock);
    sar_ctrl_ll_set_power_mode(s_sar_users ? SAR_CTRL_LL_POWER_ON : SAR_POWER_START);
    osal_critical_exit_safe(&rtc_spinlock);
}

/* The ESP32-C3's ADC and power detector have a switch each, and its ADC's reset takes the temperature sensor's
 * registers with it: none of its boards has a user yet, and the names below are link errors there. */
#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32P4

/* The plain ESP32 has no switch between its converter and the bus. */
#if !CONFIG_IDF_TARGET_ESP32
static uint8_t s_sar_bus_users;

void __wrap_regi2c_saradc_enable(void)
{
    osal_critical_enter_safe(&s_bus);
    if (s_sar_bus_users++ == 0)
        regi2c_ctrl_ll_i2c_sar_periph_enable();
    osal_critical_exit_safe(&s_bus);
}

void __wrap_regi2c_saradc_disable(void)
{
    osal_critical_enter_safe(&s_bus);
    bool held = s_sar_bus_users > 0;
    if (held && --s_sar_bus_users == 0)
        regi2c_ctrl_ll_i2c_sar_periph_disable();
    osal_critical_exit_safe(&s_bus);
    if (!held)
        klog_e(TAG, "the SAR's bus was given back once too often");
}
#endif

void __wrap_sar_periph_ctrl_pwdet_power_acquire(void)
{
    osal_critical_enter_safe(&rtc_spinlock);
#if !CONFIG_IDF_TARGET_ESP32
    __wrap_regi2c_saradc_enable();
#endif
    if (s_sar_users++ == 0)
        sar_ctrl_ll_set_power_mode(SAR_CTRL_LL_POWER_ON);
    osal_critical_exit_safe(&rtc_spinlock);
}

void __wrap_sar_periph_ctrl_pwdet_power_release(void)
{
    osal_critical_enter_safe(&rtc_spinlock);
    bool held = s_sar_users > 0;
    if (held) {
        if (--s_sar_users == 0)
            sar_ctrl_ll_set_power_mode(SAR_CTRL_LL_POWER_FSM);
#if !CONFIG_IDF_TARGET_ESP32
        __wrap_regi2c_saradc_disable();
#endif
    }
    osal_critical_exit_safe(&rtc_spinlock);
    if (!held)
        klog_e(TAG, "the SAR's power was given back once too often");
}

void __wrap_sar_periph_ctrl_adc_oneshot_power_acquire(void)
    __attribute__((alias("__wrap_sar_periph_ctrl_pwdet_power_acquire")));
void __wrap_sar_periph_ctrl_adc_oneshot_power_release(void)
    __attribute__((alias("__wrap_sar_periph_ctrl_pwdet_power_release")));

/* ----- the ADC units ----- */

#define UNIT_WAIT_MS 1

static volatile uint8_t s_unit_taken[SOC_ADC_PERIPH_NUM];

esp_err_t __wrap_adc_lock_try_acquire(adc_unit_t unit)
{
    return __atomic_test_and_set(&s_unit_taken[unit], __ATOMIC_ACQUIRE) ? ESP_ERR_TIMEOUT : ESP_OK;
}

esp_err_t __wrap_adc_lock_release(adc_unit_t unit)
{
    bool held = s_unit_taken[unit];
    __atomic_clear(&s_unit_taken[unit], __ATOMIC_RELEASE);
    return held ? ESP_OK : ESP_ERR_INVALID_STATE;
}

#if SOC_WIFI_SUPPORTED
/* The WiFi library has its own two, weak and empty, in the file that calls them: only a strong definition of
 * the exact name replaces them, a --wrap would not. The plain ESP32's radio takes ADC2 for as long as the
 * WiFi runs; the ESP32-S3's has an arbiter in the hardware. */
esp_err_t adc2_wifi_acquire(void)
{
#if CONFIG_IDF_TARGET_ESP32
    while (__wrap_adc_lock_try_acquire(ADC_UNIT_2) != ESP_OK)
        osal_delay_ms(UNIT_WAIT_MS);
#endif
    return ESP_OK;
}

esp_err_t adc2_wifi_release(void)
{
#if CONFIG_IDF_TARGET_ESP32
    return __wrap_adc_lock_release(ADC_UNIT_2);
#else
    return ESP_OK;
#endif
}
#endif

#if !CONFIG_IDF_TARGET_ESP32
/* The clock of the ADC's digital half. */
static uint8_t s_apb_users;

void __wrap_adc_apb_periph_claim(void)
{
    LL_PERIPH_ATOMIC() {
        if (s_apb_users++ == 0) {
            adc_ll_enable_bus_clock(true);
            adc_ll_reset_register();
        }
    }
}

void __wrap_adc_apb_periph_free(void)
{
    LL_PERIPH_ATOMIC() {
        if (s_apb_users > 0 && --s_apb_users == 0) {
            adc_ll_enable_bus_clock(false);
        }
    }
}
#endif

/* ----- the offset codes ----- */

#if SOC_ADC_CALIBRATION_V1_SUPPORTED

#include "esp_efuse_rtc_calib.h"
#include "hal/adc_hal_common.h"

static uint16_t s_offset[SOC_ADC_PERIPH_NUM][SOC_ADC_ATTEN_NUM];     /* 0: not known yet */

static bool efuse_has_codes(int *version)
{
    *version = esp_efuse_rtc_calib_get_ver();
    return *version >= ESP_EFUSE_ADC_CALIB_VER_MIN && *version <= ESP_EFUSE_ADC_CALIB_VER_MAX;
}

/* A chip with no code in efuse measures it, on the converter's own ground. */
void __wrap_adc_calc_hw_calibration_code(adc_unit_t unit, adc_atten_t atten)
{
    int version;
    if (s_offset[unit][atten])
        return;
    if (efuse_has_codes(&version)) {
        s_offset[unit][atten] = (uint16_t)esp_efuse_rtc_calib_get_init_code(version, unit, atten);
        return;
    }
    __wrap_sar_periph_ctrl_pwdet_power_acquire();
    osal_critical_enter(&rtc_spinlock);
    adc_ll_pwdet_set_cct(ADC_LL_PWDET_CCT_DEFAULT);
    s_offset[unit][atten] = (uint16_t)adc_hal_self_calibration(unit, atten, true);
    osal_critical_exit(&rtc_spinlock);
    __wrap_sar_periph_ctrl_pwdet_power_release();
}

void __wrap_adc_set_hw_calibration_code(adc_unit_t unit, adc_atten_t atten)
{
    adc_ll_set_calibration_param(unit, s_offset[unit][atten]);
}

#if SOC_ADC_CALIB_CHAN_COMPENS_SUPPORTED
static int16_t s_channel_offset[SOC_ADC_PERIPH_NUM][SOC_ADC_MAX_CHANNEL_NUM][SOC_ADC_ATTEN_NUM];

void __wrap_adc_load_hw_calibration_chan_compens(adc_unit_t unit, adc_channel_t channel, adc_atten_t atten)
{
    int version;
    if (efuse_has_codes(&version))
        s_channel_offset[unit][channel][atten] =
            (int16_t)esp_efuse_rtc_calib_get_chan_compens(version, unit, channel, atten);
}

int __wrap_adc_get_hw_calibration_chan_compens(adc_unit_t unit, adc_channel_t channel, adc_atten_t atten)
{
    return s_channel_offset[unit][channel][atten];
}
#endif

#endif

/* ----- the temperature sensor, for the PHY's calibration ----- */

#if CONFIG_IDF_TARGET_ESP32S3

#include "hal/temperature_sensor_hal.h"
#include "hal/temperature_sensor_ll.h"

#define TSENS_SETTLE_US 200

static uint8_t s_tsens_users;
static uint64_t s_tsens_on_us;

void __wrap_temperature_sensor_power_acquire(void)
{
    osal_critical_enter_safe(&rtc_spinlock);
    if (s_tsens_users++ == 0) {
        __wrap_regi2c_saradc_enable();
        __wrap_adc_apb_periph_claim();
        LL_PERIPH_ATOMIC() {
            temperature_sensor_ll_bus_clk_enable(true);
            temperature_sensor_ll_reset_module();
        }
        temperature_sensor_ll_enable(true);
        temperature_sensor_hal_init();
        s_tsens_on_us = duneos_hal_monotonic_us();
    }
    osal_critical_exit_safe(&rtc_spinlock);
}

void __wrap_temperature_sensor_power_release(void)
{
    osal_critical_enter_safe(&rtc_spinlock);
    bool held = s_tsens_users > 0;
    if (held && --s_tsens_users == 0) {
        temperature_sensor_ll_enable(false);
        LL_PERIPH_ATOMIC() {
            temperature_sensor_ll_bus_clk_enable(false);
        }
        __wrap_adc_apb_periph_free();
        __wrap_regi2c_saradc_disable();
    }
    osal_critical_exit_safe(&rtc_spinlock);
    if (!held)
        klog_e(TAG, "the temperature sensor was given back once too often");
}

int16_t __wrap_temp_sensor_get_raw_value(bool *range_changed)
{
    osal_critical_enter_safe(&rtc_spinlock);
    uint64_t on_us = duneos_hal_monotonic_us() - s_tsens_on_us;
    if (on_us < TSENS_SETTLE_US)
        esp_rom_delay_us((uint32_t)(TSENS_SETTLE_US - on_us));
    int16_t degrees = temperature_sensor_hal_get_degree(range_changed);
    osal_critical_exit_safe(&rtc_spinlock);
    return degrees;
}

#endif

#endif
