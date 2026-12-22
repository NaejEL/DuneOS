/*
 * drv_gpiochip_pcf8574 — PCF8574 8-bit I2C quasi-bidirectional GPIO expander.
 *
 * Quasi-bidirectional means: there is NO direction register. Every pin has a
 * weak internal pull-up that's always active; writing 1 releases the
 * low-side driver and lets the pin float high (act as an input). Writing 0
 * actively pulls the pin low (act as an output). Reading the byte returns
 * the current pin states.
 *
 * Consequences for the GPIO line-request model:
 *   INPUT   → write 1 to that bit (release low-side driver)
 *   OUTPUT  → no-op (out_shadow already reflects the desired output;
 *             the value write drives the actual level)
 *   BIAS_PULL_UP → accepted; any other bias is refused (pull-ups are weak and
 *             not configurable)
 *
 * Registers one /dev/gpiochipN per declared PCF8574 instance via the same
 * container_of pattern as drv_gpiochip_sx1509.c.
 */

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/gpio_ioctl.h"
#include "duneos/klog.h"
#include "gpiochip_table.h"
#include "gpio_v2.h"
#include "../i2c_bus.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define TAG "duneos/gpiochip-pcf8574"

/* The value bspgen emits as DUNEOS_GPIO_DIR_INPUT; the macro exists only on a board with expanders. */
#define PCF8574_DIR_INPUT 0

#define container_of(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

typedef struct {
    duneos_dev_driver_t drv;
    char                name_buf[12];   /* "gpiochipN\0" */
    uint8_t             chip_id;
    uint8_t             bus;            /* I2C bus id */
    uint8_t             i2c_addr;
    uint8_t             pins;           /* always 8 */
    uint8_t             direction;      /* PCF8574_DIR_INPUT or output — per-chip policy */
    uint8_t             out_shadow;     /* current output latch */
} pcf8574_slot_t;

/* One descriptor per board-declared expander; slot pool sized to match.
 * A board with no gpio_expanders never emits DUNEOS_GPIOCHIP_LIST, so guard the
 * table: a driver enabled without instances (raw Kconfig override) then compiles
 * to a no-op register() instead of failing at the initialiser. */
#ifdef DUNEOS_GPIOCHIP_LIST
static const duneos_gpiochip_desc_t s_descs[] = {
    DUNEOS_GPIOCHIP_LIST(DUNEOS_GPIOCHIP_ROW)
};
#define PCF8574_SLOT_MAX  (sizeof(s_descs) / sizeof(s_descs[0]))

static pcf8574_slot_t    s_slots[PCF8574_SLOT_MAX];
static int               s_num_slots = 0;
#endif
static SemaphoreHandle_t s_lock = NULL;

static pcf8574_slot_t *slot_from_fd(const duneos_devfd_t *fd)
{
    return container_of(fd->drv, pcf8574_slot_t, drv);
}

static int pcf8574_write_byte(pcf8574_slot_t *s, uint8_t val)
{
    struct i2c_msg m = { .addr = s->i2c_addr, .flags = 0, .len = 1, .buf = &val };
    return i2c_transfer(&m, 1) == 1 ? 0 : -1;
}

static int pcf8574_read_byte(pcf8574_slot_t *s, uint8_t *out)
{
    /* PCF8574 returns its byte on any read — no register pointer. */
    struct i2c_msg m = { .addr = s->i2c_addr, .flags = I2C_M_RD, .len = 1, .buf = out };
    return i2c_transfer(&m, 1) == 1 ? 0 : -1;
}

static int pcf8574_op_init(pcf8574_slot_t *s)
{
    /* INPUT chips: release all pins (high-impedance). OUTPUT chips: drive all low (safe). */
    s->out_shadow = (s->direction == PCF8574_DIR_INPUT) ? 0xFF : 0x00;
    return pcf8574_write_byte(s, s->out_shadow);
}

/* ------------------------------------------------------------ chip operations */

static int pcf8574_set_dir(void *ctx, unsigned line, bool output)
{
    pcf8574_slot_t *s = ctx;
    if (output) return 0;   /* the next set() writes the actual desired level */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s->out_shadow |= (uint8_t)(1u << line);
    int rc = pcf8574_write_byte(s, s->out_shadow);
    xSemaphoreGive(s_lock);
    return rc < 0 ? -EIO : 0;
}

/* The pull-up is weak, always on and not configurable: asking to disable it
 * or to pull down is refused so the app knows; asking for it succeeds. */
static int pcf8574_set_bias(void *ctx, unsigned line, int bias)
{
    (void)ctx; (void)line;
    return bias == GPIO_V2_BIAS_UP ? 0 : -EINVAL;
}

static int pcf8574_get(void *ctx, unsigned line)
{
    pcf8574_slot_t *s = ctx;
    uint8_t v;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int rc = pcf8574_read_byte(s, &v);
    xSemaphoreGive(s_lock);
    return rc < 0 ? -EIO : (int)((v >> line) & 1u);
}

static int pcf8574_set(void *ctx, unsigned line, int value)
{
    pcf8574_slot_t *s = ctx;
    if (s->direction == PCF8574_DIR_INPUT) return -EPERM;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (value) s->out_shadow |=  (uint8_t)(1u << line);
    else       s->out_shadow &= ~(uint8_t)(1u << line);
    int rc = pcf8574_write_byte(s, s->out_shadow);
    xSemaphoreGive(s_lock);
    return rc < 0 ? -EIO : 0;
}

static const gpio_v2_chip_ops_t s_ops = {
    .set_dir  = pcf8574_set_dir,
    .set_bias = pcf8574_set_bias,
    .get      = pcf8574_get,
    .set      = pcf8574_set,
};

static int pcf8574_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    pcf8574_slot_t *s = slot_from_fd(fd);
    gpio_v2_chip_t chip = { .ops = &s_ops, .ctx = s, .name = s->name_buf, .lines = s->pins };
    int rc = gpio_v2_chip_ioctl(&chip, (unsigned)cmd, arg);
    if (rc < 0) { errno = -rc; return -1; }
    return rc;
}

/* ------------------------------------------------------------- registration */

#ifdef DUNEOS_GPIOCHIP_LIST
static int register_instance(const duneos_gpiochip_desc_t *d)
{
    if (s_num_slots >= (int)PCF8574_SLOT_MAX) return -1;  /* unreachable: pool == table */

    pcf8574_slot_t *s = &s_slots[s_num_slots];
    snprintf(s->name_buf, sizeof(s->name_buf), "gpiochip%u", (unsigned)d->id);
    s->drv.name   = s->name_buf;
    s->drv.ioctl  = pcf8574_ioctl;
    s->chip_id    = d->id;
    s->bus        = d->bus;
    s->i2c_addr   = d->addr;
    s->pins       = d->pins > 8 ? 8 : d->pins;
    s->direction  = d->direction;

    if (pcf8574_op_init(s) < 0) {
        klog_e(TAG, "%s: chip init failed (bus=%u addr=0x%02x)",
               s->name_buf, d->bus, d->addr);
        return -1;
    }
    if (duneos_dev_register(&s->drv) < 0) {
        klog_e(TAG, "%s: duneos_dev_register failed", s->name_buf);
        return -1;
    }
    klog_i(TAG, "%s: PCF8574 i2c-%u@0x%02x, %u lines (%s)",
           s->name_buf, d->bus, d->addr, (unsigned)s->pins,
           d->direction == PCF8574_DIR_INPUT ? "in" : "out");
    s_num_slots++;
    return 0;
}
#endif /* DUNEOS_GPIOCHIP_LIST */

void drv_gpiochip_pcf8574_register(void)
{
#ifdef DUNEOS_GPIOCHIP_LIST
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_lock) { klog_e(TAG, "mutex alloc failed"); return; }

    for (size_t i = 0; i < PCF8574_SLOT_MAX; i++) {
        if (strcmp(s_descs[i].type, "pcf8574") == 0)
            register_instance(&s_descs[i]);
    }
#else
    klog_w(TAG, "PCF8574 driver enabled but board declares no gpio_expanders");
#endif
}

DUNEOS_DRIVER_REGISTER(8, drv_gpiochip_pcf8574_register);
