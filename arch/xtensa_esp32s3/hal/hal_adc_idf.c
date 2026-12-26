/*
 * duneos/hal_adc.h on ESP-IDF's one-shot driver: the comparison backend of hal_adc.c, and the backend of
 * the RISC-V chips. unit_id is 1-based (1 = ADC1), ESP-IDF's adc_unit_t 0-based.
 */
#include "duneos/hal_adc.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

#include <errno.h>
#include <stdlib.h>
#include <sys/lock.h>

static const char *TAG = "duneos/hal_adc";

struct duneos_hal_adc_s {
    adc_oneshot_unit_handle_t handle;
    adc_unit_t                unit;
    adc_channel_t             channel;
    adc_cali_handle_t         cali;
};

/* ESP-IDF gives a unit to one owner; every handle on it shares that one. */
static struct {
    adc_oneshot_unit_handle_t handle;
    unsigned                  users;
} s_unit[SOC_ADC_PERIPH_NUM];
static _lock_t s_unit_lock;

static esp_err_t unit_get(adc_unit_t unit, adc_oneshot_unit_handle_t *out)
{
    esp_err_t err = ESP_OK;
    if ((unsigned)unit >= SOC_ADC_PERIPH_NUM) return ESP_ERR_INVALID_ARG;
    _lock_acquire(&s_unit_lock);
    if (s_unit[unit].users == 0) {
        const adc_oneshot_unit_init_cfg_t cfg = { .unit_id = unit };
        err = adc_oneshot_new_unit(&cfg, &s_unit[unit].handle);
    }
    if (err == ESP_OK) {
        s_unit[unit].users++;
        *out = s_unit[unit].handle;
    }
    _lock_release(&s_unit_lock);
    return err;
}

static void unit_put(adc_unit_t unit)
{
    _lock_acquire(&s_unit_lock);
    if (--s_unit[unit].users == 0) adc_oneshot_del_unit(s_unit[unit].handle);
    _lock_release(&s_unit_lock);
}

static esp_err_t cali_create(adc_unit_t unit, adc_channel_t ch, adc_atten_t atten,
                             adc_bitwidth_t bits, adc_cali_handle_t *out)
{
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cc = {
        .unit_id  = unit,
        .chan     = ch,
        .atten    = atten,
        .bitwidth = bits,
    };
    return adc_cali_create_scheme_curve_fitting(&cc, out);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    (void)ch;
    adc_cali_line_fitting_config_t lc = {
        .unit_id  = unit,
        .atten    = atten,
        .bitwidth = bits,
    };
    return adc_cali_create_scheme_line_fitting(&lc, out);
#else
    (void)unit; (void)ch; (void)atten; (void)bits; (void)out;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

static void cali_delete(adc_cali_handle_t cali)
{
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_delete_scheme_curve_fitting(cali);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_delete_scheme_line_fitting(cali);
#else
    (void)cali;
#endif
}

duneos_hal_adc_t *duneos_hal_adc_init(const duneos_hal_adc_config_t *cfg)
{
    if (!cfg || cfg->unit_id < 1) return NULL;

    duneos_hal_adc_t *adc = calloc(1, sizeof(*adc));
    if (!adc) return NULL;

    adc->channel = (adc_channel_t)cfg->channel;

    adc->unit = (adc_unit_t)(cfg->unit_id - 1);
    if (unit_get(adc->unit, &adc->handle) != ESP_OK) {
        klog_e(TAG, "adc_oneshot_new_unit(unit=%u) failed", (unsigned)cfg->unit_id);
        free(adc);
        return NULL;
    }

    static const adc_atten_t atten_map[] = {
        [DUNEOS_ADC_ATTEN_0DB]  = ADC_ATTEN_DB_0,
        [DUNEOS_ADC_ATTEN_2DB5] = ADC_ATTEN_DB_2_5,
        [DUNEOS_ADC_ATTEN_6DB]  = ADC_ATTEN_DB_6,
        [DUNEOS_ADC_ATTEN_12DB] = ADC_ATTEN_DB_12,
    };
    adc_oneshot_chan_cfg_t ch_cfg = {
        .atten    = atten_map[cfg->atten & 3],
        .bitwidth = cfg->bitwidth ? (adc_bitwidth_t)cfg->bitwidth : ADC_BITWIDTH_DEFAULT,
    };
    if (adc_oneshot_config_channel(adc->handle, adc->channel, &ch_cfg) != ESP_OK) {
        klog_e(TAG, "adc_oneshot_config_channel(ch=%u) failed", (unsigned)cfg->channel);
        unit_put(adc->unit);
        free(adc);
        return NULL;
    }

    esp_err_t cerr = cali_create(adc->unit, adc->channel, ch_cfg.atten,
                                 ch_cfg.bitwidth, &adc->cali);
    if (cerr != ESP_OK) {
        adc->cali = NULL;
        klog_w(TAG, "adc calibration unavailable (%s): millivolt reads will fail",
               esp_err_to_name(cerr));
    }

    klog_i(TAG, "backend=idf");
    return adc;
}

void duneos_hal_adc_deinit(duneos_hal_adc_t *adc)
{
    if (!adc) return;
    if (adc->cali) cali_delete(adc->cali);
    unit_put(adc->unit);
    free(adc);
}

/* ESP-IDF refuses a unit another reader holds, with the code it also gives a sample the arbiter took away. */
static int read_raw(duneos_hal_adc_t *adc, int *raw)
{
    for (int ms = 0; ; ms++) {
        esp_err_t err = adc_oneshot_read(adc->handle, adc->channel, raw);
        if (err == ESP_OK) return 0;
        if (err != ESP_ERR_TIMEOUT || ms == 10) return -EIO;
        osal_delay_ms(1);
    }
}

int duneos_hal_adc_read(duneos_hal_adc_t *adc, int *raw_out)
{
    if (!adc || !raw_out) return -1;
    return read_raw(adc, raw_out) == 0 ? 0 : -1;
}

int duneos_hal_adc_read_mv(duneos_hal_adc_t *adc, int *pin_mv_out)
{
    if (!adc || !pin_mv_out) return -EINVAL;
    if (!adc->cali) return -ENOTSUP;

    int raw = 0;
    if (read_raw(adc, &raw) != 0) return -EIO;
    return adc_cali_raw_to_voltage(adc->cali, raw, pin_mv_out) == ESP_OK ? 0 : -EIO;
}
