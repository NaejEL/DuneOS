#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/battery_ioctl.h"
#include "duneos/klog.h"
#include "duneos/hal_adc.h"
#include "duneos/hal_gpio.h"
#include "board_config.h"
#include "battery_math.h"

#include <errno.h>
#include <string.h>

static const char *TAG = "duneos/drv_battery_adc";

static duneos_hal_adc_t *s_adc;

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

static int battery_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd;
    if (cmd != BATTERY_GET_INFO) { errno = ENOTTY; return -1; }

    battery_info_t *info = arg;
    memset(info, 0, sizeof(*info));

    int pin_mv = 0;
    int rc = duneos_hal_adc_read_mv(s_adc, &pin_mv);
    if (rc < 0) {
        errno = -rc;
        return -1;
    }

    info->voltage_mv = battery_cell_mv((uint32_t)pin_mv, DUNEOS_BATTERY_VDIV_FACTOR);
    info->percent = battery_percent(info->voltage_mv, DUNEOS_BATTERY_EMPTY_MV,
                                    DUNEOS_BATTERY_FULL_MV);

#if DUNEOS_BATTERY_CHRG_GPIO >= 0
    /* CHRG output of TP4057: low = charging, high/float = not charging */
    info->status = duneos_hal_gpio_get_level(DUNEOS_BATTERY_CHRG_GPIO)
                   ? BATTERY_DISCHARGING : BATTERY_CHARGING;
#else
    info->status = BATTERY_DISCHARGING;
#endif

    return 0;
}

static const duneos_dev_driver_t s_drv_battery_adc = {
    .name  = "battery0",
    .init  = battery_init,
    .ioctl = battery_ioctl,
};

void drv_battery_adc_simple_register(void)
{
    duneos_dev_register(&s_drv_battery_adc);
}

DUNEOS_DRIVER_REGISTER(5, drv_battery_adc_simple_register);
