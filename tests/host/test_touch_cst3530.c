/* The CST3530 driver, from the shipped source, on a fake chip: its start, what it emits, and when a finger is gone. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "duneos/hal_i2c.h"
#include "duneos/input_ioctl.h"
#include "tassert.h"

#define DUNEOS_TOUCH_RST_PIN 17

static struct { int addr; int fingers, event, x, y; int acknowledged; } chip;
static int      s_rst = -1;
static uint64_t s_us;
static char     s_log[128];
static uint32_t (*s_work)(void);

void _duneos_driver_record(int p, duneos_driver_init_fn f, const char *n) { (void)p; (void)f; (void)n; }
void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
int  duneos_hal_gpio_set_level(int pin, int v) { if (pin == DUNEOS_TOUCH_RST_PIN) s_rst = v; return 0; }
int  duneos_hal_gpio_set_dir(int pin, duneos_gpio_dir_t d) { (void)pin; (void)d; return 0; }
int  duneos_hal_gpio_set_pull(int pin, duneos_gpio_pull_t p) { (void)pin; (void)p; return 0; }
uint64_t duneos_hal_monotonic_us(void) { return s_us; }
int  input_work_add(uint32_t (*fn)(void), int pin) { (void)pin; s_work = fn; return 0; }

duneos_hal_i2c_t *duneos_hal_i2c_init(const duneos_hal_i2c_config_t *c)
{
    (void)c;
    return (duneos_hal_i2c_t *)&chip;
}

int duneos_hal_i2c_write_read(duneos_hal_i2c_t *h, uint16_t addr, const uint8_t *tx, uint16_t txn,
                              uint8_t *rx, uint16_t rxn)
{
    (void)h;
    if (addr != chip.addr || s_rst != 1) return -1;
    if (txn == 4 && rxn == 0 && !memcmp(tx, "\xD0\x00\x02\xAB", 4)) chip.acknowledged++;
    if (txn == 4 && rxn == 9 && !memcmp(tx, "\xD0\x07\x00\x00", 4)) {
        const uint8_t r[9] = { 0, 0, 0, (uint8_t)chip.fingers, (uint8_t)chip.x, (uint8_t)chip.y, 30,
                               (uint8_t)(chip.x >> 8 | (chip.y >> 8) << 4), (uint8_t)(chip.event << 4) };
        memcpy(rx, r, 9);
    }
    return 0;
}

void drv_input_push_event(const input_event_t *ev)
{
    size_t n = strlen(s_log);
    if (ev->type == INPUT_EV_KEY)
        snprintf(s_log + n, sizeof(s_log) - n, "%s ", ev->value ? "down" : "up");
    else
        snprintf(s_log + n, sizeof(s_log) - n, "%c%d ", ev->code == ABS_X ? 'x' : 'y', (int)ev->value);
}

#include "input/touch_cst3530.c"

static uint32_t step(uint32_t after_ms, const char *want)
{
    s_us += after_ms * 1000u;
    s_log[0] = '\0';
    uint32_t next = s_work();
    CHECK_STR(s_log, want);
    return next;
}

int main(void)
{
    drv_touch_register();
    CHECK_INT(step(0, ""), RESET_LOW_MS);
    CHECK_INT(s_rst, 0);
    CHECK_INT(step(10, ""), START_MS);
    CHECK_INT(s_rst, 1);
    CHECK_INT(step(50, ""), START_MS);                          /* not ready yet */
    chip.addr = 0x58;
    CHECK(step(50, "") == INPUT_WORK_IDLE);
    CHECK_INT(chip.acknowledged, 1);

    chip.fingers = 1; chip.event = 1; chip.x = 10; chip.y = 20;     /* the test board's glass is half a turn off */
    CHECK_INT(step(100, "down x229 y219 "), GONE_MS);
    chip.event = 2; chip.x = 12;
    CHECK_INT(step(10, "x227 "), GONE_MS);
    chip.fingers = 0;                                            /* an empty report between two is no lift */
    CHECK_INT(step(10, ""), GONE_MS - 10);
    chip.fingers = 1; chip.x = 14;
    CHECK_INT(step(5, "x225 "), GONE_MS);
    chip.event = 0;                                              /* the finger leaves */
    CHECK_INT(step(10, ""), GONE_MS - 10);
    CHECK(step(30, "up ") == INPUT_WORK_IDLE);
    CHECK(step(10, "") == INPUT_WORK_IDLE);

    chip.event = 1;
    step(10, "down x225 y219 ");
    chip.addr = 0;                                               /* the chip stops answering under a finger */
    CHECK(step(GONE_MS, "up ") == INPUT_WORK_IDLE);
    return t_report("test_touch_cst3530");
}
