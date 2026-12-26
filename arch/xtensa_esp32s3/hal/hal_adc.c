/*
 * duneos/hal_adc.h on the RTC controller of the SAR ADC (hal/adc_ll.h), for the ESP32 and the ESP32-S3.
 * Every conversion programs the whole controller, so nothing is assumed from the previous owner.
 */
#include "duneos/hal_adc.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "hal_gpio_priv.h"
#include "ll_idf.h"

#include "esp_rom_sys.h"
#include "hal/adc_ll.h"
#include "hal/adc_periph.h"
#include "soc/soc_caps.h"
#if CONFIG_IDF_TARGET_ESP32
#include "hal/dac_ll.h"
#endif

#include <errno.h>
#include <stdlib.h>

#if !CONFIG_IDF_TARGET_ESP32 && !CONFIG_IDF_TARGET_ESP32S3
#error "This chip's one-shot conversion has another start and clock sequence: build hal_adc_idf.c"
#endif

/* Spent with interrupts off, and only when the ADC is dead: a conversion takes tens of microseconds. */
#define CONVERT_TIMEOUT_US 1000

/* Another reader keeps a unit for one conversion; on the ESP32, WiFi keeps ADC2 for as long as it runs. */
#define LOCK_WAIT_MS 10

static const char *TAG = "duneos/hal_adc";

struct duneos_hal_adc_s {
    adc_cali_handle_t cali;
    uint8_t           unit;
    uint8_t           channel;
    uint8_t           atten;
    uint8_t           bits;
};

#if CONFIG_IDF_TARGET_ESP32
/* The DAC drives the pads it shares with ADC2, and follows ADC1's conversions by default. */
static void dac_quiet(adc_unit_t unit, adc_channel_t channel)
{
    if (unit == ADC_UNIT_1)
        dac_ll_sync_by_adc(false);
    else if (channel == ADC_CHANNEL_8)
        dac_ll_pad_power_down(DAC_CHAN_0);
    else if (channel == ADC_CHANNEL_9)
        dac_ll_pad_power_down(DAC_CHAN_1);
}
#endif

static void controller_setup(const duneos_hal_adc_t *adc)
{
    const adc_unit_t unit = (adc_unit_t)adc->unit;
    const adc_channel_t channel = (adc_channel_t)adc->channel;
    const adc_atten_t atten = (adc_atten_t)adc->atten;

#if CONFIG_IDF_TARGET_ESP32
    adc_ll_hall_disable();
    adc_ll_amp_disable();
    dac_quiet(unit, channel);
#endif
    adc_ll_set_sar_clk_div(unit, ADC_LL_SAR_CLK_DIV_DEFAULT(unit));
    if (unit == ADC_UNIT_2)
        adc_ll_pwdet_set_cct(ADC_LL_PWDET_CCT_DEFAULT);
    adc_oneshot_ll_output_invert(unit, ADC_LL_DATA_INVERT_DEFAULT(unit));
    adc_oneshot_ll_set_atten(unit, channel, atten);
    adc_oneshot_ll_set_output_bits(unit, (adc_bitwidth_t)adc->bits);
    adc_oneshot_ll_set_channel(unit, channel);
#if SOC_ADC_ARBITER_SUPPORTED
    adc_ll_set_controller(unit, unit == ADC_UNIT_2 ? ADC_LL_CTRL_ARB : ADC_LL_CTRL_RTC);
    const adc_arbiter_t arb = ADC_ARBITER_CONFIG_DEFAULT();
    adc_ll_set_arbiter_work_mode(arb.mode);
    adc_ll_set_arbiter_priority(arb.rtc_pri, arb.dig_pri, arb.pwdet_pri);
#else
    adc_ll_set_controller(unit, ADC_LL_CTRL_RTC);
#endif
#if SOC_ADC_CALIBRATION_V1_SUPPORTED
    adc_ll_calibration_init(unit);
    ll_adc_init_code_apply(unit, atten);
#endif
}

static int conversion_run(adc_unit_t unit, int *raw_out)
{
    const uint32_t done = unit == ADC_UNIT_1 ? ADC_LL_EVENT_ADC1_ONESHOT_DONE
                                             : ADC_LL_EVENT_ADC2_ONESHOT_DONE;
    uint32_t left = CONVERT_TIMEOUT_US;

    /* adc_oneshot_ll_start() waits for ADC1 to be idle with no limit. */
    while (unit == ADC_UNIT_1 && HAL_FORCE_READ_U32_REG_FIELD(SENS.sar_slave_addr1, meas_status) != 0) {
        if (left-- == 0) return -ETIMEDOUT;
        esp_rom_delay_us(1);
    }
    adc_oneshot_ll_start(unit, true);
    while (!adc_oneshot_ll_get_event(done)) {
        if (left-- == 0) return -ETIMEDOUT;
        esp_rom_delay_us(1);
    }

    const uint32_t raw = adc_oneshot_ll_get_raw_result(unit);
    if (!adc_oneshot_ll_raw_check_valid(unit, raw)) return -EIO;
    *raw_out = (int)raw;
    return 0;
}

static bool unit_lock(adc_unit_t unit)
{
    for (int ms = 0; !ll_adc_try_lock(unit); ms++) {
        if (ms == LOCK_WAIT_MS) return false;
        osal_delay_ms(1);
    }
    return true;
}

static int convert(const duneos_hal_adc_t *adc, int *raw_out)
{
    const adc_unit_t unit = (adc_unit_t)adc->unit;

    if (!unit_lock(unit)) return -EIO;
    LL_RTC_ENTER();
    ll_adc_analog_clock(true);
    controller_setup(adc);
    int rc = conversion_run(unit, raw_out);
    ll_adc_analog_clock(false);
    LL_RTC_EXIT();
    ll_adc_unlock(unit);
    return rc;
}

duneos_hal_adc_t *duneos_hal_adc_init(const duneos_hal_adc_config_t *cfg)
{
    if (!cfg || cfg->unit_id < 1 || cfg->unit_id > SOC_ADC_PERIPH_NUM) return NULL;

    const uint32_t unit = cfg->unit_id - 1;
    const uint32_t bits = cfg->bitwidth ? cfg->bitwidth : SOC_ADC_RTC_MAX_BITWIDTH;
    if (cfg->channel >= (uint32_t)SOC_ADC_CHANNEL_NUM(unit) ||
        bits < SOC_ADC_RTC_MIN_BITWIDTH || bits > SOC_ADC_RTC_MAX_BITWIDTH) {
        klog_e(TAG, "ADC%u has no channel %u of %u bits", (unsigned)cfg->unit_id,
               (unsigned)cfg->channel, (unsigned)bits);
        return NULL;
    }

    static const uint8_t atten_map[] = {
        [DUNEOS_ADC_ATTEN_0DB]  = ADC_ATTEN_DB_0,
        [DUNEOS_ADC_ATTEN_2DB5] = ADC_ATTEN_DB_2_5,
        [DUNEOS_ADC_ATTEN_6DB]  = ADC_ATTEN_DB_6,
        [DUNEOS_ADC_ATTEN_12DB] = ADC_ATTEN_DB_12,
    };
    duneos_hal_adc_t *adc = calloc(1, sizeof(*adc));
    if (!adc) return NULL;
    adc->unit    = (uint8_t)unit;
    adc->channel = (uint8_t)cfg->channel;
    adc->atten   = atten_map[cfg->atten & 3];
    adc->bits    = (uint8_t)bits;

    if (hal_gpio_analog(adc_channel_io_map[unit][cfg->channel]) != 0) {
        free(adc);
        return NULL;
    }
    ll_adc_power(true);

    /* On a chip with no calibration in efuse, loading the init code runs conversions with no limit. */
    int raw;
    if (convert(adc, &raw) == -ETIMEDOUT) {
        klog_e(TAG, "ADC%u does not convert", (unsigned)cfg->unit_id);
        ll_adc_power(false);
        free(adc);
        return NULL;
    }
    ll_adc_init_code_load((adc_unit_t)unit, (adc_atten_t)adc->atten);

    esp_err_t err = ll_adc_cali_create((adc_unit_t)unit, (adc_channel_t)adc->channel,
                                       (adc_atten_t)adc->atten, (adc_bitwidth_t)bits, &adc->cali);
    if (err != ESP_OK) {
        adc->cali = NULL;
        klog_w(TAG, "adc calibration unavailable (%s): millivolt reads will fail",
               esp_err_to_name(err));
    }
    return adc;
}

void duneos_hal_adc_deinit(duneos_hal_adc_t *adc)
{
    if (!adc) return;
    if (adc->cali) ll_adc_cali_delete(adc->cali);
    ll_adc_power(false);
    free(adc);
}

int duneos_hal_adc_read(duneos_hal_adc_t *adc, int *raw_out)
{
    if (!adc || !raw_out) return -1;
    return convert(adc, raw_out) == 0 ? 0 : -1;
}

int duneos_hal_adc_read_mv(duneos_hal_adc_t *adc, int *pin_mv_out)
{
    if (!adc || !pin_mv_out) return -EINVAL;
    if (!adc->cali) return -ENOTSUP;

    int raw = 0;
    int rc = convert(adc, &raw);
    if (rc != 0) return rc;
    return adc_cali_raw_to_voltage(adc->cali, raw, pin_mv_out) == ESP_OK ? 0 : -EIO;
}
