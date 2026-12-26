/*
 * /sys/bus/iio/devices/iio:deviceN: the ADC channels the board gives to the user (DUNEOS_IIO_CHANNEL_LIST).
 */
#include "duneos/driver_init.h"
#include "duneos/hal_adc.h"
#include "board_config.h"
#include "../battery/battery_adc.h"
#include "../pinmux.h"
#include "../../vfs/vfs_sysfs.h"

#include <errno.h>
#include <stddef.h>

typedef struct {
    uint8_t unit;
    uint8_t channel;
    int8_t  group;
} iio_chan_t;

#define ROW(dev, unit, ch, group) { (unit), (ch), (group) },
static const iio_chan_t k_chan[] = { DUNEOS_IIO_CHANNEL_LIST(ROW) };

static int sample(duneos_hal_adc_t *adc, bool mv, int *out)
{
    return mv ? duneos_hal_adc_read_mv(adc, out) : duneos_hal_adc_read(adc, out);
}

#ifdef DUNEOS_IIO_SHARED_LIST
static int  port_init(void)   { return 0; }
static void port_deinit(void) { }

/* One function per port: two readers of its channels share it, a UART or an I2C bus excludes them. */
#define PORT(g, ...)                                   \
    [g] = {                                            \
        .node      = "iio",                            \
        .group     = (g),                              \
        .npins     = sizeof((const int8_t[]){ __VA_ARGS__ }), \
        .pins      = (const int8_t[]){ __VA_ARGS__ },  \
        .hw_init   = port_init,                        \
        .hw_deinit = port_deinit,                      \
    },
static const pinmux_fn_t k_port[DUNEOS_SHARED_COUNT] = { DUNEOS_IIO_SHARED_LIST(PORT) };

static int port_read(const iio_chan_t *c, bool mv, int *out)
{
    const pinmux_fn_t *port = &k_port[c->group];
    int rc = pinmux_open(port);
    if (rc != 0) return rc;

    const duneos_hal_adc_config_t cfg = {
        .unit_id = c->unit,
        .channel = c->channel,
        .atten   = DUNEOS_ADC_ATTEN_12DB,
    };
    duneos_hal_adc_t *adc = duneos_hal_adc_init(&cfg);
    rc = adc ? sample(adc, mv, out) : -EIO;
    duneos_hal_adc_deinit(adc);
    pinmux_close(port);
    return rc;
}
#endif

static int battery_read(bool mv, int *out)
{
#ifdef DUNEOS_BATTERY_TYPE_ADC_SIMPLE
    duneos_hal_adc_t *adc = drv_battery_adc_handle();
    return adc ? sample(adc, mv, out) : -ENODEV;
#else
    (void)mv; (void)out;
    return -ENODEV;
#endif
}

static int iio_read(unsigned index, bool mv, int *out)
{
    const iio_chan_t *c = &k_chan[index];
#ifdef DUNEOS_IIO_SHARED_LIST
    if (c->group >= 0) return port_read(c, mv, out);
#else
    (void)c;
#endif
    return battery_read(mv, out);
}

static const duneos_iio_ops_t s_ops = { .read = iio_read };

void drv_iio_adc_register(void)
{
    duneos_sysfs_iio_register(&s_ops);
}

DUNEOS_DRIVER_REGISTER(8, drv_iio_adc_register);
