/* The FT6x36 driver, from the shipped source, on a fake chip: what it emits and how often it reads. */
#include <stdbool.h>
#include <stdint.h>

#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "duneos/hal_i2c.h"
#include "duneos/input_ioctl.h"
#include "tassert.h"

static struct { bool powered; uint8_t fingers; int x, y; uint8_t int_mode; } chip;
static int  s_line = 1;
static char s_log[128];
static uint32_t (*s_work)(void);

void _duneos_driver_record(int p, duneos_driver_init_fn f, const char *n) { (void)p; (void)f; (void)n; }
void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
int  duneos_hal_gpio_get_level(int pin) { (void)pin; return s_line; }
int  input_work_add(uint32_t (*fn)(void), int pin) { (void)pin; s_work = fn; return 0; }

duneos_hal_i2c_t *duneos_hal_i2c_init(const duneos_hal_i2c_config_t *c)
{
    CHECK_INT(c->port, 1);
    return (duneos_hal_i2c_t *)&chip;
}

int duneos_hal_i2c_write_read(duneos_hal_i2c_t *h, uint16_t addr, const uint8_t *tx, uint16_t txn,
                              uint8_t *rx, uint16_t rxn)
{
    (void)h;
    if (!chip.powered || addr != 0x38) return -1;
    if (txn == 2 && tx[0] == 0xA4) chip.int_mode = tx[1];
    if (rxn == 1) rx[0] = tx[0] == 0xA8 ? 0x11 : 0x64;
    if (rxn == 5) {
        rx[0] = chip.fingers;
        rx[1] = (uint8_t)(0x80 | chip.x >> 8); rx[2] = (uint8_t)chip.x;
        rx[3] = (uint8_t)(chip.y >> 8);        rx[4] = (uint8_t)chip.y;
    }
    return 0;
}

void drv_input_push_event(const input_event_t *ev)
{
    size_t n = strlen(s_log);
    if (ev->type == INPUT_EV_KEY) {
        CHECK_INT(ev->code, BTN_TOUCH);
        snprintf(s_log + n, sizeof(s_log) - n, "%s ", ev->value ? "down" : "up");
    } else {
        snprintf(s_log + n, sizeof(s_log) - n, "%c%d ", ev->code == ABS_X ? 'x' : 'y', (int)ev->value);
    }
}

#include "input/touch_ft6236.c"

static uint32_t step(const char *want)
{
    s_log[0] = '\0';
    uint32_t next = s_work();
    CHECK_STR(s_log, want);
    return next;
}

int main(void)
{
    drv_touch_register();
    CHECK_INT(step(""), TOUCH_START_MS);              /* the chip is still starting */
    chip.powered = true;
    chip.int_mode = 1;
    CHECK_INT(step(""), 0);
    CHECK_INT(chip.int_mode, FT_INT_WHILE_DOWN);
    CHECK(step("") == INPUT_WORK_IDLE);

    chip.fingers = 1; chip.x = 10; chip.y = 20; s_line = 0;      /* turned by half a turn */
    CHECK_INT(step("down x229 y219 "), TOUCH_READ_MS);
    CHECK_INT(step(""), TOUCH_READ_MS);
    chip.x = 12;
    CHECK_INT(step("x227 "), TOUCH_READ_MS);
    chip.powered = false;                                        /* one lost read changes nothing */
    CHECK_INT(step(""), TOUCH_READ_MS);
    chip.powered = true;
    chip.fingers = 0;
    CHECK_INT(step("up "), TOUCH_SETTLE_MS);
    s_line = 1;
    CHECK(step("") == INPUT_WORK_IDLE);

    chip.fingers = 1; s_line = 0;
    step("down x227 y219 ");
    chip.powered = false;                                        /* the supply cut under a finger */
    for (int i = 1; i < TOUCH_MAX_ERRORS; i++) step("");
    CHECK_INT(step("up "), TOUCH_SILENT_MS);
    CHECK_INT(step(""), TOUCH_SILENT_MS);
    return t_report("test_touch_ft6236");
}
