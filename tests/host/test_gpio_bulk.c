/*
 * INPUT-ISR-01: the bulk gpiochip ioctl (GPIOCHIP_SET_VALUES / GET_VALUES), the
 * validation and the per-line loop compiled from the SHIPPED
 * kernel/duneos_kernel/src/drivers/gpio/gpio_bulk.h over a model chip.
 */

#include "duneos/gpio_ioctl.h"
#include "gpio_bulk.h"
#include "tassert.h"

#include <string.h>

#define MODEL_LINES 64

typedef struct {
    uint8_t level[MODEL_LINES];
    int     bad_line;
    int     calls;
} chip_t;

static int chip_set(int line, int value, void *ctx)
{
    chip_t *c = ctx;
    c->calls++;
    if (line == c->bad_line) return -1;
    c->level[line] = (uint8_t)value;
    return 0;
}

static int chip_get(int line, void *ctx)
{
    chip_t *c = ctx;
    c->calls++;
    if (line == c->bad_line) return -1;
    return c->level[line];
}

static void chip_init(chip_t *c)
{
    memset(c, 0, sizeof(*c));
    c->bad_line = -1;
}

static void case_abi_values_are_appended(void)
{
    CHECK_INT(GPIOCHIP_SET_IRQ, 0x06);
    CHECK_INT(GPIOCHIP_SET_VALUES, 0x07);
    CHECK_INT(GPIOCHIP_GET_VALUES, 0x08);
    CHECK(GPIO_BULK_MAX >= 7);
}

static void case_set_applies_each_bit_to_its_line(void)
{
    chip_t c; chip_init(&c);
    gpio_bulk_t r = { .count = 3, .lines = { 8, 9, 11 }, .values = 0x5 };

    CHECK_INT(gpio_bulk_set(&r, chip_set, &c), 0);
    CHECK_INT(c.level[8], 1);
    CHECK_INT(c.level[9], 0);
    CHECK_INT(c.level[11], 1);
    CHECK_INT(c.calls, 3);
}

static void case_get_packs_levels_in_array_order(void)
{
    chip_t c; chip_init(&c);
    c.level[13] = 1; c.level[15] = 1; c.level[4] = 1;
    gpio_bulk_t r = { .count = 4, .lines = { 13, 15, 3, 4 }, .values = 0xffffffffu };

    CHECK_INT(gpio_bulk_get(&r, chip_get, &c), 0);
    CHECK_INT(r.values, 0xb);
}

static void case_get_reads_the_full_width(void)
{
    chip_t c; chip_init(&c);
    gpio_bulk_t r = { .count = GPIO_BULK_MAX };
    for (unsigned i = 0; i < GPIO_BULK_MAX; i++) {
        r.lines[i] = (uint8_t)i;
        c.level[i] = 1;
    }
    CHECK_INT(gpio_bulk_get(&r, chip_get, &c), 0);
    CHECK_INT(r.values, (1u << GPIO_BULK_MAX) - 1u);
}

static void case_refuses_an_empty_or_oversized_request(void)
{
    chip_t c; chip_init(&c);
    gpio_bulk_t empty = { .count = 0 };
    gpio_bulk_t big   = { .count = GPIO_BULK_MAX + 1 };

    CHECK_INT(gpio_bulk_set(&empty, chip_set, &c), -EINVAL);
    CHECK_INT(gpio_bulk_get(&empty, chip_get, &c), -EINVAL);
    CHECK_INT(gpio_bulk_set(&big, chip_set, &c), -EINVAL);
    CHECK_INT(gpio_bulk_get(&big, chip_get, &c), -EINVAL);
    CHECK_INT(gpio_bulk_set(NULL, chip_set, &c), -EINVAL);
    CHECK_INT(c.calls, 0);
}

static void case_a_failing_line_stops_the_run(void)
{
    chip_t c; chip_init(&c);
    c.bad_line = 9;
    gpio_bulk_t r = { .count = 3, .lines = { 8, 9, 11 }, .values = 0x7 };

    CHECK_INT(gpio_bulk_set(&r, chip_set, &c), -EIO);
    CHECK_INT(c.level[8], 1);
    CHECK_INT(c.level[11], 0);

    gpio_bulk_t g = { .count = 2, .lines = { 9, 8 }, .values = 0xaa };
    CHECK_INT(gpio_bulk_get(&g, chip_get, &c), -EIO);
    CHECK_INT(g.values, 0xaa);
}

int main(void)
{
    case_abi_values_are_appended();
    case_set_applies_each_bit_to_its_line();
    case_get_packs_levels_in_array_order();
    case_get_reads_the_full_width();
    case_refuses_an_empty_or_oversized_request();
    case_a_failing_line_stops_the_run();
    return t_report("test_gpio_bulk");
}
