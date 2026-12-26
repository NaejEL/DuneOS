#include "duneos/driver_init.h"
#include "duneos/klog.h"
#include "duneos/hal_adc.h"
#include "duneos/hal_gpio.h"
#include "board_config.h"
#include "battery_adc.h"
#include "battery_math.h"
#include "../../vfs/vfs_sysfs.h"

static const char *TAG = "duneos/drv_battery_adc";

static duneos_hal_adc_t *s_adc;

duneos_hal_adc_t *drv_battery_adc_handle(void) { return s_adc; }

static int battery_init(void)
{
    duneos_hal_adc_config_t cfg = {
        .unit_id  = DUNEOS_BATTERY_ADC_UNIT,
        .channel  = DUNEOS_BATTERY_ADC_CHANNEL,
        .atten    = DUNEOS_ADC_ATTEN_12DB,
        .bitwidth = 0,
    };
    s_adc = duneos_hal_adc_init(&cfg);
    if (!s_adc) {
        klog_e(TAG, "adc init failed");
        return -1;
    }
    klog_i(TAG, "adc_simple battery: unit=%u ch=%u vdiv=%d full=%dmV empty=%dmV",
           (unsigned)DUNEOS_BATTERY_ADC_UNIT, (unsigned)DUNEOS_BATTERY_ADC_CHANNEL,
           DUNEOS_BATTERY_VDIV_FACTOR,
           DUNEOS_BATTERY_FULL_MV, DUNEOS_BATTERY_EMPTY_MV);
    return 0;
}

static int battery_get(duneos_power_supply_t *ps)
{
    int pin_mv = 0;
    int rc = duneos_hal_adc_read_mv(s_adc, &pin_mv);
    if (rc < 0) return rc;

    uint16_t mv = battery_cell_mv((uint32_t)pin_mv, DUNEOS_BATTERY_VDIV_FACTOR);
    ps->present    = 1;
    ps->voltage_uv = (uint32_t)mv * 1000u;
    ps->capacity   = battery_percent(mv, DUNEOS_BATTERY_EMPTY_MV, DUNEOS_BATTERY_FULL_MV);

#if DUNEOS_BATTERY_CHRG_GPIO >= 0
    /* CHRG output of TP4057: low = charging, high/float = not charging */
    ps->status = duneos_hal_gpio_get_level(DUNEOS_BATTERY_CHRG_GPIO)
                 ? DUNEOS_PS_DISCHARGING : DUNEOS_PS_CHARGING;
#else
    ps->status = DUNEOS_PS_DISCHARGING;
#endif
    return 0;
}

static const duneos_power_supply_ops_t s_ops = { .get = battery_get };

void drv_battery_adc_simple_register(void)
{
    if (battery_init() == 0) duneos_sysfs_power_supply_register(&s_ops);
}

DUNEOS_DRIVER_REGISTER(5, drv_battery_adc_simple_register);
