/*
 * test_btn_gpio_pullup.c — which GPIO v2 requests the btn_gpio daemon issues at
 * start-up, from the shipped apps/system/btn_gpio/btn_gpio.c against a fake
 * kernel. Built twice: with DUNEOS_BTN_GPIO_PULLUP { 0, 0, 0 } in the board
 * header (no pull-up request) and without it (one per button).
 */
#include "tassert.h"

#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>

#include "btn_gpio.c"

static jmp_buf s_out;
static int     s_requests, s_get_values;
static int     s_lines, s_inputs, s_pulled;
static int     s_pulled_lines[DUNEOS_BTN_GPIO_COUNT];

void duneos_exit(int code)
{
    (void)code;
    longjmp(s_out, 2);
}

int open(const char *path, int flags, ...)
{
    (void)flags;
    return path[1] == 'd' && path[5] == 'g' ? 3 : 4;
}

int close(int fd)
{
    (void)fd;
    return 0;
}

static uint64_t line_flags(const struct gpio_v2_line_request *rq, unsigned i)
{
    for (unsigned a = 0; a < rq->config.num_attrs; a++) {
        const struct gpio_v2_line_config_attribute *at = &rq->config.attrs[a];
        if (at->attr.id == GPIO_V2_LINE_ATTR_ID_FLAGS && (at->mask >> i & 1)) return at->attr.flags;
    }
    return rq->config.flags;
}

int ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (fd == 3 && req == GPIO_V2_GET_LINE_IOCTL) {
        struct gpio_v2_line_request *rq = arg;
        s_requests++;
        s_lines = (int)rq->num_lines;
        for (unsigned i = 0; i < rq->num_lines; i++) {
            uint64_t f = line_flags(rq, i);
            if (f & GPIO_V2_LINE_FLAG_INPUT) s_inputs++;
            if (f & GPIO_V2_LINE_FLAG_BIAS_PULL_UP) {
                if (s_pulled < DUNEOS_BTN_GPIO_COUNT) s_pulled_lines[s_pulled] = (int)rq->offsets[i];
                s_pulled++;
            }
        }
        rq->fd = 5;
        return 0;
    }
    if (fd == 5 && req == GPIO_V2_LINE_GET_VALUES_IOCTL) {
        struct gpio_v2_line_values *lv = arg;
        s_get_values++;
        lv->bits = ~0ULL;   /* every button released */
        return 0;
    }
    return 0;
}

int usleep(unsigned int us)
{
    (void)us;
    longjmp(s_out, 1);
}

static void test_startup_ioctls(void)
{
    if (setjmp(s_out) == 0) app_main();

    CHECK_INT(s_requests, 1);
    CHECK_INT(s_lines, DUNEOS_BTN_GPIO_COUNT);
    CHECK_INT(s_inputs, DUNEOS_BTN_GPIO_COUNT);
    CHECK_INT(s_get_values, 1);
#ifdef DUNEOS_BTN_GPIO_PULLUP
    CHECK_INT(s_pulled, 0);
#else
    CHECK_INT(s_pulled, DUNEOS_BTN_GPIO_COUNT);
    for (int i = 0; i < DUNEOS_BTN_GPIO_COUNT; i++) CHECK_INT(s_pulled_lines[i], s_pins[i]);
#endif
}

int main(void)
{
    test_startup_ioctls();
#ifdef DUNEOS_BTN_GPIO_PULLUP
    return t_report("test_btn_gpio_nopullup");
#else
    return t_report("test_btn_gpio_pullup");
#endif
}
